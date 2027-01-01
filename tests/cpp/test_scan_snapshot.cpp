// Host tests for src/scan_snapshot.hpp using a fake process memory.
#include "scan_snapshot.hpp"

#include <stdio.h>

#include <filesystem>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

using namespace ps5mod::scansnap;
namespace fs = std::filesystem;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

struct FakeMem {
    std::map<uint64_t, std::vector<uint8_t>> regions;   // start -> bytes
    std::vector<uint64_t> unreadable;                    // start addresses that fail to read
    ReadMem reader() {
        return [this](uint64_t addr, void* buf, size_t len) {
            for (uint64_t u : unreadable) if (addr >= u && addr < u + 4096 * 1024) return false;
            for (auto& r : regions) {
                if (addr >= r.first && addr + len <= r.first + r.second.size()) {
                    memcpy(buf, &r.second[addr - r.first], len);
                    return true;
                }
            }
            return false;
        };
    }
    std::vector<Region> list() const {
        std::vector<Region> v;
        for (auto& r : regions) v.push_back({r.first, r.second.size()});
        return v;
    }
    void set_u32(uint64_t addr, uint32_t v) {
        for (auto& r : regions) if (addr >= r.first && addr + 4 <= r.first + r.second.size()) { memcpy(&r.second[addr - r.first], &v, 4); return; }
    }
};

static std::string tmp_path(const char* n) {
    fs::path d = fs::temp_directory_path() / "ps5mod_scan_test";
    fs::create_directories(d);
    return (d / n).string();
}

static void test_basic_flow() {
    FakeMem m;
    m.regions[0x10000] = std::vector<uint8_t>(1024 * 1024, 0);          // 1 MB of zeros
    m.regions[0x900000] = std::vector<uint8_t>(512 * 1024, 0);
    m.set_u32(0x10000 + 400, 100);
    m.set_u32(0x10000 + 800, 100);
    m.set_u32(0x900000 + 64, 100);
    std::string path = tmp_path("a.bin");
    {
        Snapshot s(path, 64ULL << 20, 5 /*i32*/);
        std::string err;
        CHECK(s.build(m.list(), m.reader(), err));
        CHECK(!s.stats().truncated && s.stats().scanned_bytes == 1536 * 1024 && s.stats().scannable_bytes == s.stats().scanned_bytes);
        CHECK(s.alive() == 1536 * 1024 / 4);
        CHECK(fs::exists(path));

        m.set_u32(0x10000 + 400, 101);   // increased
        m.set_u32(0x10000 + 800, 99);    // decreased
        m.set_u32(0x900000 + 64, 100);   // unchanged
        CHECK(s.refine("changed", 0, 0, m.reader(), err));
        CHECK(s.alive() == 2);
        std::vector<Hit> hits;
        CHECK(s.collect(10, hits) && hits.size() == 2);
        if (hits.size() == 2) {
            CHECK(hits[0].addr == 0x10000 + 400 && hits[1].addr == 0x10000 + 800);
            uint32_t v; memcpy(&v, hits[0].value.data(), 4);
            CHECK(v == 101);   // the snapshot now holds the values seen by the last scan
        }
        // next refinement compares against the values from the previous scan
        m.set_u32(0x10000 + 400, 150);   // up again
        m.set_u32(0x10000 + 800, 50);    // down again
        CHECK(s.refine("increased", 0, 0, m.reader(), err));
        CHECK(s.alive() == 1);
        CHECK(s.collect(10, hits) && hits.size() == 1 && hits[0].addr == 0x10000 + 400);
        CHECK(s.refine("exact", 150, 0, m.reader(), err) && s.alive() == 1);
        CHECK(s.refine("exact", 151, 0, m.reader(), err) && s.alive() == 0);
    }
    CHECK(!fs::exists(path));   // deleted with the object
}

static void test_modes() {
    FakeMem m;
    m.regions[0x1000] = std::vector<uint8_t>(32, 0);   // exactly 8 u32
    for (int i = 0; i < 8; ++i) m.set_u32(0x1000 + i * 4, 10 + i);
    std::string err;
    auto run = [&](const char* mode, double a, double b, std::vector<uint32_t> next) {
        Snapshot s(tmp_path("m.bin"), 1ULL << 30, 4 /*u32*/);
        CHECK(s.build(m.list(), m.reader(), err));
        for (size_t i = 0; i < next.size(); ++i) m.set_u32(0x1000 + i * 4, next[i]);
        CHECK(s.refine(mode, a, b, m.reader(), err));
        uint64_t n = s.alive();
        for (int i = 0; i < 8; ++i) m.set_u32(0x1000 + i * 4, 10 + i);   // restore
        return n;
    };
    CHECK(run("unchanged", 0, 0, {10, 99, 12, 99, 14, 99, 16, 99}) == 4);
    CHECK(run("decreased", 0, 0, {1, 99, 1, 99, 1, 99, 1, 99}) == 4);
    CHECK(run("range", 12, 14, {10, 11, 12, 13, 14, 15, 16, 17}) == 3);
    CHECK(run("exact", 13, 0, {10, 11, 12, 13, 14, 15, 16, 17}) == 1);
}

static void test_cap_and_truncation() {
    FakeMem m;
    m.regions[0x100000] = std::vector<uint8_t>(3 * 1024 * 1024, 7);
    m.regions[0x800000] = std::vector<uint8_t>(1024 * 1024, 7);
    Snapshot s(tmp_path("c.bin"), 2 * 1024 * 1024, 4);       // cap: 2 MB of 4 MB
    std::string err;
    CHECK(s.build(m.list(), m.reader(), err));
    CHECK(s.stats().truncated);
    CHECK(s.stats().scanned_bytes <= 2 * 1024 * 1024 && s.stats().scanned_bytes > 0);
    CHECK(s.stats().scannable_bytes == 4 * 1024 * 1024);
    CHECK(s.stats().cap_bytes == 2 * 1024 * 1024);
    std::vector<Hit> hits;
    CHECK(s.collect(3, hits) && hits.size() == 3 && hits[0].addr == 0x100000);   // first regions first
}

static void test_unreadable_and_vanishing() {
    FakeMem m;
    m.regions[0x100000] = std::vector<uint8_t>(512 * 1024, 1);
    m.regions[0x8000000] = std::vector<uint8_t>(512 * 1024, 1);
    m.unreadable.push_back(0x8000000);                          // never readable: skipped, not an error
    Snapshot s(tmp_path("u.bin"), 1ULL << 30, 4);
    std::string err;
    CHECK(s.build(m.list(), m.reader(), err));
    CHECK(s.stats().scanned_bytes == 512 * 1024 && !s.stats().truncated);
    m.regions.erase(0x100000);                                   // region disappears before the next scan
    CHECK(s.refine("unchanged", 0, 0, m.reader(), err));
    CHECK(s.alive() == 0);
}

static void test_clamp_and_names() {
    CHECK(clamp_cap(512ULL << 20, 10ULL << 30, 256ULL << 20, 2ULL << 30) == (512ULL << 20));
    CHECK(clamp_cap(4ULL << 30, 10ULL << 30, 256ULL << 20, 2ULL << 30) == (2ULL << 30));          // hard maximum
    CHECK(clamp_cap(512ULL << 20, 600ULL << 20, 256ULL << 20, 2ULL << 30) == (344ULL << 20));       // free space minus reserve
    CHECK(clamp_cap(512ULL << 20, 100ULL << 20, 256ULL << 20, 2ULL << 30) == 0);                    // no room
    CHECK(clamp_cap(1ULL << 20, 10ULL << 30, 0, 2ULL << 30) == 0);                                  // too small to be useful
    CHECK(is_snapshot_file_name("snapshot.bin") && is_snapshot_file_name("snapshot.123.tmp"));
    CHECK(!is_snapshot_file_name("config.json") && !is_snapshot_file_name("snapshot.bin.bak"));
}

static void test_unwritable_path() {
    Snapshot s("/definitely/not/a/dir/x.bin", 1ULL << 20, 4);
    std::string err;
    CHECK(!s.build({{0x1000, 4096}}, [](uint64_t, void*, size_t) { return true; }, err) && !err.empty());
}

static void test_range_set() {
    ps5mod::scansnap::RangeSet r;
    CHECK(!r.contains(0x1000, 4));                 // empty set allows nothing
    r.add(0x2000, 0x100);
    r.add(0x1000, 0x100);
    r.add(0x3000, 0);                              // empty range ignored
    CHECK(r.contains(0x1000, 4) && r.contains(0x10fc, 4) && r.contains(0x2000, 0x100));
    CHECK(!r.contains(0x10fd, 4));                 // straddles the end
    CHECK(!r.contains(0x0fff, 2) && !r.contains(0x1100, 1) && !r.contains(0x3000, 1));
    CHECK(!r.contains(0x1000, 0) && !r.contains(~0ULL - 1, 8));  // zero length and wrap-around
    CHECK(!r.contains(0x10ff, 0x1001));            // spanning a gap
}

// ---- limits, cancellation and progress (v1.1.2) ----
// Reads that are slow, that start blocking, and a scan that is cancelled: the scan must stop at the next chunk
// boundary with a reason, and observing/cancelling must never wait for a read.
static void test_time_limit_cancel_progress() {
    FakeMem m;
    m.regions[0x10000] = std::vector<uint8_t>(8 * 1024 * 1024, 0);   // 32 chunks of 256 KB
    // 1) slow reads with a fake clock: every read costs 100 ms, the limit is 1 s -> about 10 chunks are stored
    {
        uint64_t clock = 1000;
        int progress_calls = 0;
        Control c;
        c.now_ms = [&] { return clock; };
        c.deadline_ms = 1000 + 1000;
        c.progress_every_ms = 300;
        c.progress = [&](const char*, uint64_t, uint64_t, uint64_t) { ++progress_calls; };
        c.start();
        ReadMem slow = [&](uint64_t addr, void* buf, size_t len) { clock += 100; return m.reader()(addr, buf, len); };
        Snapshot sn(tmp_path("t1.bin"), 64ULL << 20, 4);
        std::string err;
        CHECK(sn.build(m.list(), slow, err, &c));
        CHECK(sn.stats().truncated && sn.stats().stop_reason == "time_limit");
        CHECK(sn.stats().scanned_bytes > 0 && sn.stats().scanned_bytes < 8ULL * 1024 * 1024);
        CHECK(progress_calls >= 2);
    }
    // 2) cancel flag set from inside a read (as /scan/reset would from another thread)
    {
        std::atomic<bool> cancel{false};
        int reads = 0;
        Control c;
        c.cancel = &cancel;
        c.now_ms = [] { return uint64_t{1}; };
        c.start();
        ReadMem rd = [&](uint64_t addr, void* buf, size_t len) { if (++reads == 3) cancel.store(true); return m.reader()(addr, buf, len); };
        Snapshot sn(tmp_path("t2.bin"), 64ULL << 20, 4);
        std::string err;
        CHECK(sn.build(m.list(), rd, err, &c));
        CHECK(sn.stats().stop_reason == "cancelled" && reads == 3);
    }
    // 3) a refinement that runs out of time reports it and says so (the caller drops the snapshot)
    {
        Snapshot sn(tmp_path("t3.bin"), 64ULL << 20, 4);
        std::string err;
        CHECK(sn.build(m.list(), m.reader(), err));
        uint64_t clock = 0;
        Control c;
        c.now_ms = [&] { return clock; };
        c.deadline_ms = 500;
        c.start();
        ReadMem slow = [&](uint64_t addr, void* buf, size_t len) { clock += 100; return m.reader()(addr, buf, len); };
        CHECK(!sn.refine("unchanged", 0, 0, slow, err, &c));
        CHECK(err.compare(0, 14, "scan stopped: ") == 0 && err.find("time_limit") != std::string::npos);
    }
    // 4) a read that BLOCKS: nothing in user space can interrupt it, but cancelling and looking at the control
    //    from another thread never waits for it, and the scan stops at the first chunk after the read returns.
    {
        std::mutex mu;
        std::condition_variable cv;
        bool entered = false, release = false;
        std::atomic<bool> cancel{false};
        Control c;
        c.cancel = &cancel;
        c.now_ms = [] { return uint64_t{1}; };
        c.start();
        ReadMem blocking = [&](uint64_t addr, void* buf, size_t len) {
            std::unique_lock<std::mutex> lk(mu);
            entered = true;
            cv.notify_all();
            cv.wait(lk, [&] { return release; });
            return m.reader()(addr, buf, len);
        };
        Snapshot sn(tmp_path("t4.bin"), 64ULL << 20, 4);
        std::string err;
        bool built = false;
        std::thread t([&] { built = sn.build(m.list(), blocking, err, &c); });
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [&] { return entered; });
        }
        auto t0 = std::chrono::steady_clock::now();
        cancel.store(true);                                   // what /scan/reset does first
        const char* why = c.poll("x", 0, 0);                   // what a status reader does
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(why && std::string(why) == "cancelled" && ms < 200);
        { std::lock_guard<std::mutex> lk(mu); release = true; }
        cv.notify_all();
        t.join();
        CHECK(built && sn.stats().stop_reason == "cancelled" && sn.stats().scanned_bytes <= 256 * 1024);
    }
}

int main() {
    {
        std::string err;
        CHECK(scan_args_ok("exact", "u32", "100", "0", false, err) && scan_args_ok("exact", "u64", "0x1F", "", false, err));
        CHECK(scan_args_ok("range", "f32", "1.5", "2e3", false, err) && !scan_args_ok("range", "f32", "1.5", "", false, err));
        CHECK(!scan_args_ok("exact", "u32", "abc", "0", false, err) && !scan_args_ok("exact", "u32", "1,5", "0", false, err));
        CHECK(!scan_args_ok("exact", "u32", "", "0", false, err) && !scan_args_ok("exact", "f32", "nan", "0", false, err));
        CHECK(!scan_args_ok("exact", "int", "1", "0", true, err) && !scan_args_ok("exakt", "u32", "1", "0", true, err));
        CHECK(!scan_args_ok("changed", "u32", "0", "0", false, err) && scan_args_ok("changed", "u32", "", "", true, err));
        CHECK(scan_args_ok("unknown", "u8", "", "", false, err));
    }
    test_range_set();
    test_time_limit_cancel_progress();
    test_basic_flow();
    test_modes();
    test_cap_and_truncation();
    test_unreadable_and_vanishing();
    test_clamp_and_names();
    test_unwritable_path();
    fs::remove_all(fs::temp_directory_path() / "ps5mod_scan_test");
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
