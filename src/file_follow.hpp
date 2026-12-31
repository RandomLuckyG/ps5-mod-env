#pragma once

// Reads new lines of a regular file (LogTail does the bookkeeping). Devices, pipes and directories are refused: reading
// /dev/klog, for example, would take lines away from the daemon's own log reader or block.

#include "log_tail.hpp"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ps5mod {

inline bool is_regular_file(const std::string& path, struct stat& st) {
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

inline bool read_at(const std::string& path, uint64_t offset, size_t len, std::string& out) {
    out.clear();
    struct stat st{};
    if (!is_regular_file(path, st)) return false;
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) return false;
    if (lseek(fd, static_cast<off_t>(offset), SEEK_SET) < 0) { close(fd); return false; }
    out.resize(len);
    size_t got = 0;
    bool ok = true;
    while (got < len) {
        const ssize_t n = read(fd, &out[got], len - got);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) ok = false;
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    close(fd);
    out.resize(got);
    return ok;
}

class FileFollower {
public:
    // from: -1 = the current end, else a position from an earlier answer. False: the path exists but is no regular file.
    bool begin(const std::string& path, int64_t from = -1) {
        path_ = path;
        struct stat st{};
        if (stat(path.c_str(), &st) == 0 && !S_ISREG(st.st_mode)) return false;
        const FileState fs = state();
        if (from < 0) tail_.begin(fs);
        else tail_.begin_at(fs, static_cast<uint64_t>(from));
        const uint64_t off = tail_.offset();
        const size_t k = off < LogTail::kAnchorBytes ? static_cast<size_t>(off) : LogTail::kAnchorBytes;
        std::string a;
        if (k && read_at(path_, off - k, k, a) && a.size() == k) tail_.set_anchor(a);
        return true;
    }

    // New lines since the last call (none when the file is missing or cannot be read right now).
    std::vector<std::string> poll() {
        std::vector<std::string> lines;
        for (int tries = 0; tries < 2; ++tries) {
            const LogTail::Plan p = tail_.plan(state());
            std::string data;
            if (p.len == 0 || !read_at(path_, p.offset, p.len, data)) break;
            if (tail_.absorb(p, data.data(), data.size(), lines)) break;
        }
        return lines;
    }
    uint64_t offset() const { return tail_.offset(); }

private:
    FileState state() const {
        FileState fs;
        struct stat st{};
        if (!is_regular_file(path_, st)) return fs;
        fs.exists = true;
        fs.size = static_cast<uint64_t>(st.st_size);
        // File numbers are only trusted on the console's own disk; on a USB drive they may change between two calls
        fs.inode = path_.compare(0, 5, "/mnt/") == 0 ? 0 : static_cast<uint64_t>(st.st_ino);
        return fs;
    }

    std::string path_;
    LogTail tail_;
};

}  // namespace ps5mod
