#pragma once

// Following a text file that another process writes (GET /watch, the macro step wait_log, GET /fs?tail=).
// Pure bookkeeping: the caller does the stat() and read(), so it is unit-tested on a PC (tests/cpp/test_log_tail.cpp).
//
// "New" means written after begin(). The file may be missing at first, truncated, or deleted and created again (a game
// that starts often does this): then everything in the new file is new. A file that was rewritten and is already longer
// than before is recognised by the bytes just before the old position (the anchor).

#include <stdint.h>
#include <stddef.h>

#include <string>
#include <vector>

namespace ps5mod {

struct FileState {
    bool exists = false;
    uint64_t size = 0;
    uint64_t inode = 0;
};

class LogTail {
public:
    static constexpr size_t kAnchorBytes = 64;
    static constexpr size_t kMaxChunk = 256 * 1024;      // read per poll
    static constexpr size_t kMaxLine = 16 * 1024;        // longer lines are cut into pieces

    struct Plan {
        uint64_t offset = 0;
        size_t len = 0;       // 0: nothing to read now
    };

    // Everything already in the file is old.
    void begin(const FileState& st) { begin_at(st, st.exists ? st.size : 0); }

    // Start at a position the client remembers from an earlier answer. Past the end: the file was truncated since.
    void begin_at(const FileState& st, uint64_t offset) {
        offset_ = (st.exists && offset <= st.size) ? offset : 0;
        inode_ = st.exists ? st.inode : 0;
        anchor_.clear();
        partial_.clear();
        partial_seen_ = false;
    }

    // Bytes just before the start position (optional, up to kAnchorBytes): a file that is rewritten before it grows is
    // then recognised too.
    void set_anchor(const std::string& bytes) {
        if (bytes.size() <= offset_ && bytes.size() <= kAnchorBytes) anchor_ = bytes;
    }

    // What to read for this poll. The read includes the anchor bytes in front of the position.
    Plan plan(const FileState& st) {
        Plan p;
        if (!st.exists) return p;
        if ((inode_ != 0 && st.inode != 0 && st.inode != inode_) || st.size < offset_) restart();
        inode_ = st.inode;
        if (st.size == offset_ && anchor_.empty()) return p;
        p.offset = offset_ - anchor_.size();
        const uint64_t fresh = st.size - offset_;
        p.len = anchor_.size() + static_cast<size_t>(fresh < kMaxChunk ? fresh : kMaxChunk);
        return p;
    }

    // The bytes read for `p`. Appends complete new lines (without the line end) to `lines`. A last line without a line
    // end is reported once it did not grow for one poll. Returns false when the file turned out to be rewritten: the
    // position was reset, call plan() again.
    bool absorb(const Plan& p, const char* data, size_t n, std::vector<std::string>& lines) {
        if (p.len == 0) return true;
        const size_t a = anchor_.size();
        if (n < a || anchor_.compare(0, a, data, a) != 0) {
            restart();
            return false;
        }
        const size_t fresh = n - a;
        if (fresh == 0) {
            if (!partial_.empty() && !partial_seen_) {
                partial_seen_ = true;
                lines.push_back(strip_cr(partial_));
            }
            return true;
        }
        offset_ += fresh;
        remember(data, n);
        for (size_t i = a; i < n; ++i) {
            const char c = data[i];
            if (c == '\n') {
                lines.push_back(strip_cr(partial_));
                partial_.clear();
                partial_seen_ = false;
                continue;
            }
            partial_.push_back(c);
            partial_seen_ = false;
            if (partial_.size() >= kMaxLine) {
                lines.push_back(partial_);
                partial_.clear();
            }
        }
        return true;
    }

    // Position after everything that was read: give it to the next call to miss nothing in between.
    uint64_t offset() const { return offset_; }

private:
    void restart() {
        offset_ = 0;
        anchor_.clear();
        partial_.clear();
        partial_seen_ = false;
    }
    void remember(const char* data, size_t n) {
        const size_t k = n < kAnchorBytes ? n : kAnchorBytes;
        anchor_.assign(data + (n - k), k);
    }
    static std::string strip_cr(const std::string& s) {
        return (!s.empty() && s.back() == '\r') ? s.substr(0, s.size() - 1) : s;
    }

    uint64_t offset_ = 0;
    uint64_t inode_ = 0;
    std::string anchor_;
    std::string partial_;
    bool partial_seen_ = false;
};

// Where the last `lines` lines start inside `buf` (the end of a file). A line end at the very end does not count as an
// extra empty line.
inline size_t tail_start(const std::string& buf, size_t lines) {
    if (lines == 0) return buf.size();
    size_t i = buf.size();
    if (i > 0 && buf[i - 1] == '\n') --i;
    while (i > 0) {
        if (buf[i - 1] == '\n' && --lines == 0) return i;
        --i;
    }
    return 0;
}

// Decimal number from a query string; false for anything else (sign, hex, text, too long).
inline bool parse_dec(const std::string& s, uint64_t& out) {
    if (s.empty() || s.size() > 18) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<uint64_t>(c - '0');
    }
    out = v;
    return true;
}

// Regular expressions come from the client and run against every new line. Keep them small and refuse more than one
// {n,m} repetition: nested ones can make regcomp() use gigabytes.
inline bool pattern_ok(const std::string& p) {
    if (p.empty() || p.size() > 256) return false;
    size_t braces = 0;
    for (char c : p) {
        if (c == '\0') return false;
        if (c == '{') ++braces;
    }
    return braces <= 1;
}

}  // namespace ps5mod
