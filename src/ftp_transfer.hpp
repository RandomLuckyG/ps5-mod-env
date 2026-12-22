#pragma once

// FTP transfer policy: atomic STOR (write to a unique .part file, verify, rename) and RETR error
// handling. Free of any PS5/POSIX dependency: all I/O goes through injected callables, so the logic is
// unit-tested on a PC (tests/cpp/test_ftp_transfer.cpp). The daemon wires POSIX calls into FileOps.

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace ps5mod {
namespace ftpx {

struct Reply {
    int code = 0;
    std::string text;
};

struct FileOps {
    std::function<int(const std::string&)> create_excl;        // new file, fails if it exists; fd or -1
    std::function<long(int, const void*, size_t)> write;        // bytes written or -1 (errno set)
    std::function<int(int)> sync;                               // 0 ok
    std::function<int(int)> close;                              // 0 ok
    std::function<int(const std::string&, const std::string&)> rename;  // replaces the target; 0 ok
    std::function<int(const std::string&)> unlink;
    std::function<bool(const std::string&, uint64_t&)> free_space;      // optional: free bytes for a path
};

using RecvFn = std::function<long(void*, size_t)>;      // >0 data, 0 clean EOF, <0 error/timeout
using SendFn = std::function<long(const void*, size_t)>;  // bytes sent or <=0 on error
using ProgressFn = std::function<void(uint64_t)>;

// "<final>.part.<token>", token = 8..32 hex digits chosen by the caller (unique per upload).
inline std::string part_name(const std::string& final_path, const std::string& token) {
    return final_path + ".part." + token;
}

inline bool is_part_name(const std::string& name) {
    size_t p = name.rfind(".part.");
    if (p == std::string::npos || p == 0) return false;
    size_t n = name.size() - (p + 6);
    if (n < 8 || n > 32) return false;
    for (size_t i = p + 6; i < name.size(); ++i) {
        char c = name[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

inline bool is_no_space_errno(int e) {
    if (e == ENOSPC) return true;
#ifdef EDQUOT
    if (e == EDQUOT) return true;
#endif
    return false;
}

// Receives into <final>.part.<token> and replaces <final> only after everything checked out.
//  alloc_hint: size announced by ALLO (0 = unknown). When known, the free space is checked up front and
//  the upload must not be shorter than announced. Without it a dropped connection that ends with a clean close is
//  indistinguishable from a finished upload (stream mode): that limit is documented and tested.
inline Reply store_atomic(const std::string& final_path, const std::string& token, uint64_t alloc_hint,
                          const RecvFn& recv, const FileOps& ops, const ProgressFn& progress,
                          uint64_t* bytes_out) {
    if (bytes_out) *bytes_out = 0;
    if (alloc_hint > 0 && ops.free_space) {
        uint64_t freeb = 0;
        if (ops.free_space(final_path, freeb) && freeb < alloc_hint) {
            return {452, "Not enough free space for this upload; existing file untouched"};
        }
    }
    const std::string part = part_name(final_path, token);
    int fd = ops.create_excl(part);
    if (fd < 0) return {550, "Cannot create temporary file for upload"};

    auto fail = [&](int code, const char* text) {
        ops.close(fd);
        ops.unlink(part);
        return Reply{code, text};
    };

    // Heap, not stack: the console's client threads have a small stack and a 32 KB array on top of the
    // caller's frame has to be assumed fatal there.
    std::vector<char> bufv(32768);
    char* const buf = bufv.data();
    uint64_t got = 0;
    for (;;) {
        long n = recv(buf, bufv.size());
        if (n < 0) return fail(426, "Connection closed; transfer aborted, existing file untouched");
        if (n == 0) break;
        size_t off = 0;
        while (off < static_cast<size_t>(n)) {
            errno = 0;
            long w = ops.write(fd, buf + off, static_cast<size_t>(n) - off);
            if (w <= 0) {
                if (is_no_space_errno(errno)) return fail(452, "Disk full; existing file untouched");
                return fail(451, "Write error; existing file untouched");
            }
            off += static_cast<size_t>(w);
        }
        got += static_cast<uint64_t>(n);
        if (bytes_out) *bytes_out = got;
        if (progress) progress(got);
    }
    if (alloc_hint > 0 && got < alloc_hint) {   // RFC 959: ALLO is a reservation; a longer upload is fine
        return fail(426, "Upload is shorter than the announced ALLO size; transfer aborted, existing file untouched");
    }
    if (ops.sync(fd) != 0) return fail(451, "Cannot flush file to disk; existing file untouched");
    if (ops.close(fd) != 0) {
        ops.unlink(part);
        return {451, "Cannot close file; existing file untouched"};
    }
    if (ops.rename(part, final_path) != 0) {
        ops.unlink(part);
        return {451, "Cannot move upload into place; existing file untouched"};
    }
    return {226, "Transfer complete"};
}

// Copies a source to the data connection. A read or send error is an aborted transfer (426), never 226.
inline Reply send_stream(const RecvFn& read, const SendFn& send, const ProgressFn& progress, uint64_t* bytes_out) {
    if (bytes_out) *bytes_out = 0;
    // Heap, not stack: the console's client threads have a small stack and a 32 KB array on top of the
    // caller's frame has to be assumed fatal there.
    std::vector<char> bufv(32768);
    char* const buf = bufv.data();
    uint64_t total = 0;
    for (;;) {
        long n = read(buf, bufv.size());
        if (n < 0) return {426, "Read error on the source file; transfer aborted"};
        if (n == 0) break;
        size_t off = 0;
        while (off < static_cast<size_t>(n)) {
            long w = send(buf + off, static_cast<size_t>(n) - off);
            if (w <= 0) return {426, "Connection closed; transfer aborted"};
            off += static_cast<size_t>(w);
        }
        total += static_cast<uint64_t>(n);
        if (bytes_out) *bytes_out = total;
        if (progress) progress(total);
    }
    return {226, "Transfer complete"};
}

}  // namespace ftpx
}  // namespace ps5mod
