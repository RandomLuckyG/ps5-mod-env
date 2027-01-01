#pragma once

// Disk-backed snapshot for "unknown value" scans. The snapshot of all scannable memory lives in a temp
// file (bounded by a byte cap), a bitmap in RAM (1 bit per element) tracks which elements are still
// candidates, and every refinement compares the file against live memory chunk by chunk. RAM use is a few
// chunk buffers plus the bitmap (1/32 of the stored bytes for u32), independent of how many candidates
// survive. Pure logic (memory is read through a callable), unit-tested on a PC
// (tests/cpp/test_scan_snapshot.cpp, also under ASan/UBSan).

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace ps5mod {
namespace scansnap {

constexpr size_t kChunkBytes = 256 * 1024;

// Limits and progress of one long scan. It is polled BETWEEN chunks: a read that blocks inside the kernel is not
// interrupted by it (nothing in user space can interrupt such a call); it only guarantees that a scan that merely
// reads slowly stops on time, can be cancelled, and reports progress.
struct Control {
    std::atomic<bool>* cancel = nullptr;
    uint64_t deadline_ms = 0;                      // absolute time in now_ms() units, 0 = no limit
    std::function<uint64_t()> now_ms;
    std::function<void(const char* phase, uint64_t done, uint64_t total, uint64_t elapsed_ms)> progress;
    uint64_t progress_every_ms = 5000;
    uint64_t started_ms = 0, last_progress_ms = 0;

    void start() { if (now_ms) { started_ms = now_ms(); last_progress_ms = started_ms; } }
    // nullptr = go on, otherwise the reason to stop
    const char* poll(const char* phase, uint64_t done, uint64_t total) {
        if (cancel && cancel->load()) return "cancelled";
        if (!now_ms) return nullptr;
        const uint64_t t = now_ms();
        if (deadline_ms && t >= deadline_ms) return "time_limit";
        if (progress && t - last_progress_ms >= progress_every_ms) {
            last_progress_ms = t;
            progress(phase, done, total, t - started_ms);
        }
        return nullptr;
    }
};

inline size_t value_size(int vid) {
    switch (vid) {
        case 0: case 1: return 1;
        case 2: case 3: return 2;
        case 7: case 8: case 9: return 8;
        default: return 4;
    }
}

inline double decode_value(const uint8_t* p, int id) {
    switch (id) {
        case 0: return *p;
        case 1: return static_cast<double>(static_cast<int8_t>(*p));
        case 2: { uint16_t v; memcpy(&v, p, 2); return v; }
        case 3: { int16_t v;  memcpy(&v, p, 2); return v; }
        case 4: { uint32_t v; memcpy(&v, p, 4); return static_cast<double>(v); }
        case 5: { int32_t v;  memcpy(&v, p, 4); return static_cast<double>(v); }
        case 6: { float v;    memcpy(&v, p, 4); return static_cast<double>(v); }
        case 7: { uint64_t v; memcpy(&v, p, 8); return static_cast<double>(v); }
        case 8: { int64_t v;  memcpy(&v, p, 8); return static_cast<double>(v); }
        case 9: { double v;   memcpy(&v, p, 8); return v; }
        default: return 0.0;
    }
}

// Disk cap: what the caller asked for, limited by free space (minus a reserve) and a hard maximum.
// Returns 0 when there is not enough room for a useful snapshot.
inline uint64_t clamp_cap(uint64_t requested, uint64_t free_bytes, uint64_t reserve_bytes, uint64_t hard_max,
                          uint64_t min_useful = 16ULL << 20) {
    uint64_t avail = free_bytes > reserve_bytes ? free_bytes - reserve_bytes : 0;
    uint64_t cap = std::min(std::min(requested, hard_max), avail);
    return cap < min_useful ? 0 : cap;
}

inline bool is_snapshot_file_name(const std::string& n) {
    return n == "snapshot.bin" || (n.size() > 5 && n.compare(0, 9, "snapshot.") == 0 && n.compare(n.size() - 4, 4, ".tmp") == 0);
}

// Checked before a scan: a wrong word would be read as another scan, a wrong number as 0.
inline bool scan_args_ok(const std::string& mode, const std::string& type, const std::string& a, const std::string& b, bool has_previous, std::string& err) {
    auto any = [](const std::string& s, std::initializer_list<const char*> l) { for (const char* x : l) if (s == x) return true; return false; };
    auto number = [](const std::string& s) { char* end = nullptr; const double v = strtod(s.c_str(), &end); return !s.empty() && *end == '\0' && v == v; };
    if (!any(type, {"u8", "i8", "u16", "i16", "u32", "i32", "f32", "u64", "i64", "f64"})) {
        err = "type is u8, i8, u16, i16, u32, i32, f32, u64, i64 or f64";
        return false;
    }
    if (any(mode, {"changed", "unchanged", "increased", "decreased", "diff"})) {
        if (!has_previous) err = "nothing to compare with: start with mode unknown or exact, same type and process";
        return has_previous;
    }
    if (mode == "unknown") return true;
    if (!any(mode, {"exact", "new_exact", "range"})) {
        err = "mode is exact, new_exact, range, unknown, changed, unchanged, increased or decreased";
        return false;
    }
    if (!number(a)) { err = "value is not a number: " + a.substr(0, 40); return false; }
    if (mode == "range" && !number(b)) { err = "value_max is not a number: " + b.substr(0, 40); return false; }
    return true;
}

struct Stats {
    uint64_t scannable_bytes = 0;  // all bytes of the regions that were eligible
    uint64_t scanned_bytes = 0;    // bytes actually stored in the snapshot
    uint64_t cap_bytes = 0;
    bool truncated = false;        // the cap, the time limit or a cancel stopped the snapshot before all regions were stored
    std::string stop_reason;       // "cap", "time_limit", "cancelled" or empty
};

struct Hit {
    uint64_t addr = 0;
    std::vector<uint8_t> value;
};

using ReadMem = std::function<bool(uint64_t addr, void* buf, size_t len)>;

// The address ranges a refinement may still read. Built from the CURRENT memory map before every refinement, so an
// address remembered from an earlier scan that has since been unmapped or re-mapped as device (GPU/direct) memory is
// skipped instead of read (reading device memory can hang the console).
class RangeSet {
public:
    void add(uint64_t start, uint64_t len) { if (len) r_.push_back({start, start + len}); sorted_ = false; }
    bool contains(uint64_t addr, uint64_t len) const {
        if (!sorted_) { std::sort(r_.begin(), r_.end()); sorted_ = true; }
        if (len == 0 || addr + len < addr) return false;
        auto it = std::upper_bound(r_.begin(), r_.end(), std::make_pair(addr, ~static_cast<uint64_t>(0)));
        if (it == r_.begin()) return false;
        --it;
        return addr >= it->first && addr + len <= it->second;
    }
private:
    mutable std::vector<std::pair<uint64_t, uint64_t>> r_;
    mutable bool sorted_ = true;
};
using Region = std::pair<uint64_t, uint64_t>;  // start, length

class Snapshot {
public:
    Snapshot(std::string path, uint64_t cap_bytes, int vid) : path_(std::move(path)), vid_(vid), sz_(value_size(vid)) {
        stats_.cap_bytes = cap_bytes;
    }
    ~Snapshot() { discard(); }
    Snapshot(const Snapshot&) = delete;
    Snapshot& operator=(const Snapshot&) = delete;

    // Stores the regions (in the given order) until the cap is reached. Unreadable chunks are skipped.
    bool build(const std::vector<Region>& regions, const ReadMem& rd, std::string& err, Control* ctl = nullptr) {
        discard();
        f_ = fopen(path_.c_str(), "w+b");
        if (!f_) { err = "cannot create snapshot file " + path_; return false; }
        for (const Region& r : regions) stats_.scannable_bytes += r.second;
        std::vector<uint8_t> buf(kChunkBytes);
        created_ = true;
        uint64_t file_bytes = 0;
        bool stop = false;
        for (const Region& r : regions) {
            if (stop) break;
            for (uint64_t cur = 0; cur < r.second && !stop; cur += kChunkBytes) {
                size_t len = static_cast<size_t>(std::min<uint64_t>(kChunkBytes, r.second - cur));
                len -= len % sz_;
                if (len == 0) break;
                if (file_bytes + len > stats_.cap_bytes) { stats_.truncated = true; stats_.stop_reason = "cap"; stop = true; break; }
                if (ctl) {
                    const char* why = ctl->poll("snapshot", file_bytes, std::min<uint64_t>(stats_.cap_bytes, stats_.scannable_bytes));
                    if (why) { stats_.truncated = true; stats_.stop_reason = why; stop = true; break; }
                }
                if (!rd(r.first + cur, buf.data(), len)) continue;
                if (fwrite(buf.data(), 1, len, f_) != len) {
                    err = "write to snapshot file failed (disk full?)";
                    stats_.truncated = true;
                    stop = true;
                    break;
                }
                chunks_.push_back({r.first + cur, len, file_bytes});
                file_bytes += len;
            }
        }
        fflush(f_);
        stats_.scanned_bytes = file_bytes;
        total_elems_ = file_bytes / sz_;
        alive_bits_.assign(static_cast<size_t>((total_elems_ + 63) / 64), ~0ULL);
        if (total_elems_ % 64) alive_bits_.back() = (1ULL << (total_elems_ % 64)) - 1;
        alive_ = total_elems_;
        return true;
    }

    // mode: changed|diff|unchanged|increased|decreased|range|exact. Returns false on I/O error.
    bool refine(const std::string& mode, double a, double b, const ReadMem& rd, std::string& err, Control* ctl = nullptr) {
        if (!f_) { err = "snapshot is not open"; return false; }
        std::vector<uint8_t> oldb(kChunkBytes), newb(kChunkBytes);
        for (const Chunk& c : chunks_) {
            const uint64_t i0 = c.file_off / sz_, n = c.len / sz_;
            if (!any_alive(i0, n)) continue;
            if (ctl) {
                const char* why = ctl->poll("refine", c.file_off, stats_.scanned_bytes);
                if (why) { err = std::string("scan stopped: ") + why; return false; }
            }
            if (!seek64(c.file_off) || fread(oldb.data(), 1, c.len, f_) != c.len) { err = "snapshot read failed"; return false; }
            if (!rd(c.addr, newb.data(), c.len)) { clear_range(i0, n); continue; }   // memory vanished: drop them
            for (uint64_t k = 0; k < n; ++k) {
                if (!alive_at(i0 + k)) continue;
                const uint8_t* o = &oldb[k * sz_];
                const uint8_t* w = &newb[k * sz_];
                bool keep;
                if (mode == "changed" || mode == "diff") keep = memcmp(o, w, sz_) != 0;
                else if (mode == "unchanged") keep = memcmp(o, w, sz_) == 0;
                else if (mode == "increased") keep = decode_value(w, vid_) > decode_value(o, vid_);
                else if (mode == "decreased") keep = decode_value(w, vid_) < decode_value(o, vid_);
                else if (mode == "range") { double v = decode_value(w, vid_); keep = v >= a && v <= b; }
                else keep = decode_value(w, vid_) == a;
                if (!keep) clear_at(i0 + k);
            }
            if (!seek64(c.file_off) || fwrite(newb.data(), 1, c.len, f_) != c.len) { err = "snapshot write failed (disk full?)"; return false; }
        }
        fflush(f_);
        return true;
    }

    uint64_t alive() const { return alive_; }
    const Stats& stats() const { return stats_; }
    bool open() const { return f_ != nullptr; }

    // First `max` surviving elements in address order, with their stored values.
    bool collect(size_t max, std::vector<Hit>& out) {
        out.clear();
        if (!f_) return false;
        std::vector<uint8_t> buf(kChunkBytes);
        for (const Chunk& c : chunks_) {
            if (out.size() >= max) break;
            const uint64_t i0 = c.file_off / sz_, n = c.len / sz_;
            if (!any_alive(i0, n)) continue;
            if (!seek64(c.file_off) || fread(buf.data(), 1, c.len, f_) != c.len) return false;
            for (uint64_t k = 0; k < n && out.size() < max; ++k) {
                if (!alive_at(i0 + k)) continue;
                Hit h;
                h.addr = c.addr + k * sz_;
                h.value.assign(&buf[k * sz_], &buf[k * sz_] + sz_);
                out.push_back(std::move(h));
            }
        }
        return true;
    }

    // Closes and deletes the file; safe to call repeatedly.
    void discard() {
        if (f_) { fclose(f_); f_ = nullptr; }
        if (created_) { remove(path_.c_str()); created_ = false; }
        chunks_.clear();
        alive_bits_.clear();
        alive_ = 0;
        total_elems_ = 0;
    }

private:
    struct Chunk { uint64_t addr, len, file_off; };

    bool seek64(uint64_t off) {
#ifdef _WIN32
        return _fseeki64(f_, static_cast<__int64>(off), SEEK_SET) == 0;
#else
        return fseeko(f_, static_cast<off_t>(off), SEEK_SET) == 0;
#endif
    }
    bool alive_at(uint64_t i) const { return (alive_bits_[static_cast<size_t>(i >> 6)] >> (i & 63)) & 1; }
    void clear_at(uint64_t i) {
        uint64_t& w = alive_bits_[static_cast<size_t>(i >> 6)];
        if ((w >> (i & 63)) & 1) { w &= ~(1ULL << (i & 63)); --alive_; }
    }
    void clear_range(uint64_t i0, uint64_t n) { for (uint64_t k = 0; k < n; ++k) clear_at(i0 + k); }
    bool any_alive(uint64_t i0, uint64_t n) const {
        for (uint64_t k = 0; k < n; ++k) if (alive_at(i0 + k)) return true;
        return false;
    }

    std::string path_;
    int vid_;
    size_t sz_;
    FILE* f_ = nullptr;
    bool created_ = false;
    std::vector<Chunk> chunks_;
    std::vector<uint64_t> alive_bits_;
    uint64_t total_elems_ = 0;
    uint64_t alive_ = 0;
    Stats stats_;
};

}  // namespace scansnap
}  // namespace ps5mod
