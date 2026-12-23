// Host-side tests for src/ftp_transfer.hpp: policy with fake ops, plus real files and loopback TCP
// sockets (works on Windows/MSYS2 and Linux). No PS5 SDK needed.
#include "ftp_transfer.hpp"

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define CLOSESOCK close
#define O_BINARY 0
#endif

using namespace ps5mod::ftpx;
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

// ---------- fake ops (no real files) ----------
struct Fake {
    bool create_ok = true, sync_ok = true, close_ok = true, rename_ok = true;
    int write_errno = 0;           // when set, write() fails with this errno after fail_after bytes
    long fail_after = -1;
    uint64_t free_bytes = ~0ULL;
    long written = 0;
    bool created = false, renamed = false, unlinked = false;
    FileOps ops() {
        FileOps o;
        o.create_excl = [this](const std::string&) { created = create_ok; return create_ok ? 3 : -1; };
        o.write = [this](int, const void*, size_t n) -> long {
            if (write_errno && fail_after >= 0 && written >= fail_after) { errno = write_errno; return -1; }
            written += static_cast<long>(n);
            return static_cast<long>(n);
        };
        o.sync = [this](int) { return sync_ok ? 0 : -1; };
        o.close = [this](int) { return close_ok ? 0 : -1; };
        o.rename = [this](const std::string&, const std::string&) { renamed = rename_ok; return rename_ok ? 0 : -1; };
        o.unlink = [this](const std::string&) { unlinked = true; return 0; };
        o.free_space = [this](const std::string&, uint64_t& f) { f = free_bytes; return true; };
        return o;
    }
};
static RecvFn recv_n(size_t total, size_t chunk = 1000) {
    auto left = std::make_shared<size_t>(total);
    return [left, chunk](void* b, size_t cap) -> long {
        size_t n = std::min({*left, chunk, cap});
        memset(b, 'x', n);
        *left -= n;
        return static_cast<long>(n);
    };
}

static void test_names() {
    CHECK(is_part_name("a.bin.part.0123abcd"));
    CHECK(is_part_name("/data/x/a.part.0123456789abcdef"));
    CHECK(!is_part_name("a.bin.part.0123ABCD"));   // uppercase is not ours
    CHECK(!is_part_name("a.bin.part.123"));         // too short
    CHECK(!is_part_name("a.bin"));
    CHECK(!is_part_name(".part.0123abcd"));         // no base name
    CHECK(part_name("/data/a", "0123abcd") == "/data/a.part.0123abcd");
    CHECK(is_part_name(part_name("/data/a", "0123abcd")));
}

static void test_policy() {
    { Fake f; uint64_t n; Reply r = store_atomic("/d/a", "0123abcd", 5000, recv_n(5000), f.ops(), nullptr, &n);
      CHECK(r.code == 226 && f.renamed && !f.unlinked && n == 5000); }
    { Fake f; f.free_bytes = 100; Reply r = store_atomic("/d/a", "0123abcd", 5000, recv_n(5000), f.ops(), nullptr, nullptr);
      CHECK(r.code == 452 && !f.created && !f.renamed); }                       // refused before touching anything
    { Fake f; f.create_ok = false; Reply r = store_atomic("/d/a", "0123abcd", 0, recv_n(10), f.ops(), nullptr, nullptr);
      CHECK(r.code == 550 && !f.renamed); }
    { Fake f; f.write_errno = ENOSPC; f.fail_after = 2000;
      Reply r = store_atomic("/d/a", "0123abcd", 0, recv_n(5000), f.ops(), nullptr, nullptr);
      CHECK(r.code == 452 && f.unlinked && !f.renamed); }                       // disk full mid-write
    { Fake f; f.write_errno = EIO; f.fail_after = 0;
      Reply r = store_atomic("/d/a", "0123abcd", 0, recv_n(5000), f.ops(), nullptr, nullptr);
      CHECK(r.code == 451 && f.unlinked && !f.renamed); }
    { Fake f; f.sync_ok = false; Reply r = store_atomic("/d/a", "0123abcd", 0, recv_n(10), f.ops(), nullptr, nullptr);
      CHECK(r.code == 451 && f.unlinked && !f.renamed); }
    { Fake f; f.rename_ok = false; Reply r = store_atomic("/d/a", "0123abcd", 0, recv_n(10), f.ops(), nullptr, nullptr);
      CHECK(r.code == 451 && f.unlinked); }
    { Fake f; Reply r = store_atomic("/d/a", "0123abcd", 6000, recv_n(5000), f.ops(), nullptr, nullptr);
      CHECK(r.code == 426 && f.unlinked && !f.renamed); }                       // short upload vs ALLO
    { Fake f; Reply r = store_atomic("/d/a", "0123abcd", 4000, recv_n(5000), f.ops(), nullptr, nullptr);
      CHECK(r.code == 226 && f.renamed); }                                        // longer than ALLO is accepted (RFC 959 reservation)
    { Fake f; int calls = 0;
      RecvFn bad = [&](void* b, size_t) -> long { if (calls++ == 0) { memset(b, 1, 10); return 10; } return -1; };
      Reply r = store_atomic("/d/a", "0123abcd", 0, bad, f.ops(), nullptr, nullptr);
      CHECK(r.code == 426 && f.unlinked && !f.renamed); }                       // error, no ALLO needed to notice
    // RETR
    { uint64_t n; Reply r = send_stream(recv_n(100000), [](const void*, size_t k) { return static_cast<long>(k); }, nullptr, &n);
      CHECK(r.code == 226 && n == 100000); }
    { int c = 0; RecvFn rd = [&](void* b, size_t) -> long { if (c++ == 0) { memset(b, 1, 10); return 10; } return -1; };
      Reply r = send_stream(rd, [](const void*, size_t k) { return static_cast<long>(k); }, nullptr, nullptr);
      CHECK(r.code == 426); }                                                    // read error is not "complete"
    { Reply r = send_stream(recv_n(100), [](const void*, size_t) { return -1L; }, nullptr, nullptr);
      CHECK(r.code == 426); }
}

// ---------- real files + loopback TCP ----------
static FileOps real_ops() {
    FileOps o;
    o.create_excl = [](const std::string& p) { return ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0644); };
    o.write = [](int fd, const void* b, size_t n) -> long { return static_cast<long>(::write(fd, b, static_cast<unsigned>(n))); };
#ifdef _WIN32
    o.sync = [](int fd) { return _commit(fd); };
#else
    o.sync = [](int fd) { return ::fsync(fd); };
#endif
    o.close = [](int fd) { return ::close(fd); };
    o.rename = [](const std::string& a, const std::string& b) { std::error_code ec; fs::rename(a, b, ec); return ec ? -1 : 0; };
    o.unlink = [](const std::string& p) { std::error_code ec; fs::remove(p, ec); return ec ? -1 : 0; };
    return o;
}

static bool tcp_pair(sock_t& client, sock_t& server) {
    sock_t ls = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || listen(ls, 1) != 0) return false;
    socklen_t len = sizeof(a);
    getsockname(ls, reinterpret_cast<sockaddr*>(&a), &len);
    client = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(client, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) return false;
    server = accept(ls, nullptr, nullptr);
    CLOSESOCK(ls);
    return true;
}

enum class End { CleanClose, Reset };

// Uploads `send_bytes` of data through a real loopback socket and lets store_atomic receive it.
static Reply run_upload(const fs::path& dir, const std::string& name, size_t send_bytes, End end, uint64_t alloc) {
    sock_t c, s;
    if (!tcp_pair(c, s)) { CHECK(false); return {}; }
    std::thread sender([&] {
        std::vector<char> buf(send_bytes, 'D');
        size_t off = 0;
        while (off < buf.size()) {
            int n = send(c, buf.data() + off, static_cast<int>(std::min<size_t>(buf.size() - off, 8192)), 0);
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
        if (end == End::Reset) {
            linger l{1, 0};
            setsockopt(c, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof(l));
        }
        CLOSESOCK(c);
    });
    RecvFn rx = [&](void* b, size_t n) -> long { return recv(s, static_cast<char*>(b), static_cast<int>(n), 0); };
    Reply r = store_atomic((dir / name).string(), "0123abcd", alloc, rx, real_ops(), nullptr, nullptr);
    sender.join();
    CLOSESOCK(s);
    return r;
}

static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
static void put(const fs::path& p, const std::string& d) { std::ofstream f(p, std::ios::binary); f << d; }
static int count_parts(const fs::path& dir) {
    int n = 0;
    for (auto& e : fs::directory_iterator(dir)) if (is_part_name(e.path().filename().string())) ++n;
    return n;
}

static void test_real() {
    fs::path dir = fs::temp_directory_path() / "ps5mod_ftp_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const size_t N = 300000;

    put(dir / "a.bin", "OLD");
    Reply r = run_upload(dir, "a.bin", N, End::CleanClose, N);                 // with ALLO, complete
    CHECK(r.code == 226 && fs::file_size(dir / "a.bin") == N && count_parts(dir) == 0);

    put(dir / "b.bin", "OLD");
    r = run_upload(dir, "b.bin", N / 2, End::Reset, N);                        // with ALLO, connection reset
    CHECK(r.code == 426 && slurp(dir / "b.bin") == "OLD" && count_parts(dir) == 0);

    put(dir / "c.bin", "OLD");
    r = run_upload(dir, "c.bin", N / 2, End::CleanClose, N);                   // with ALLO, closed early
    CHECK(r.code == 426 && slurp(dir / "c.bin") == "OLD" && count_parts(dir) == 0);

    put(dir / "d.bin", "OLD");
    r = run_upload(dir, "d.bin", N / 2, End::Reset, 0);                        // no ALLO, reset: still detected
    CHECK(r.code == 426 && slurp(dir / "d.bin") == "OLD" && count_parts(dir) == 0);

    // DOCUMENTED LIMIT: no ALLO + clean close mid-transfer cannot be told from a finished upload.
    put(dir / "e.bin", "OLD");
    r = run_upload(dir, "e.bin", N / 2, End::CleanClose, 0);
    CHECK(r.code == 226 && fs::file_size(dir / "e.bin") == N / 2 && count_parts(dir) == 0);

    fs::remove_all(dir);
}

// The console's client threads have a small stack: the transfer loops must not put a 32 KB buffer on it.
// The callbacks run inside the loops, so the distance between the caller and a callback's local is the
// stack the loop uses (stack grows down on every platform we run on).
// AddressSanitizer moves locals to a heap "fake stack" (use-after-return detection), so stack distances mean nothing
// there; the plain (non-sanitized) build still runs this check.
#if defined(__SANITIZE_ADDRESS__)
#define PS5_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PS5_TEST_ASAN 1
#endif
#endif

static void test_stack_use() {
#ifdef PS5_TEST_ASAN
    return;
#endif
    char marker = 0;
    long used_store = 0, used_send = 0;
    FileOps ops;
    ops.create_excl = [](const std::string&) { return 5; };
    ops.write = [](int, const void*, size_t n) -> long { return static_cast<long>(n); };
    ops.sync = [](int) { return 0; };
    ops.close = [](int) { return 0; };
    ops.rename = [](const std::string&, const std::string&) { return 0; };
    ops.unlink = [](const std::string&) { return 0; };
    int calls = 0;
    store_atomic("/x/f", "t", 0, [&](void*, size_t) -> long {
        char here = 0;
        used_store = static_cast<long>(&marker - &here);
        return calls++ ? 0 : 10;
    }, ops, nullptr, nullptr);
    calls = 0;
    send_stream([&](void*, size_t) -> long {
        char here = 0;
        used_send = static_cast<long>(&marker - &here);
        return calls++ ? 0 : 10;
    }, [](const void*, size_t n) -> long { return static_cast<long>(n); }, nullptr, nullptr);
    CHECK(used_store < 8192 && used_store > -8192);
    CHECK(used_send < 8192 && used_send > -8192);
}

int main() {
#ifdef _WIN32
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
#endif
    test_names();
    test_policy();
    test_real();
    test_stack_use();
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
