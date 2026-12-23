#pragma once

// Save-backup de-duplication: a new backup whose files are byte-for-byte the same as the newest existing
// backup is not kept (the previous one is reported instead). Pure logic, unit-tested on a PC
// (tests/cpp/test_backup_dedup.cpp). The filesystem walk lives in vfs_save.cpp.
// Only the backup that was JUST created is ever removed; existing backups are never deleted.

#include <stdint.h>

#include <map>
#include <string>
#include <vector>

namespace ps5mod {

struct FileSig {
    uint64_t size = 0;
    uint64_t hash = 0;   // FNV-1a 64 over the content
    bool operator==(const FileSig& o) const { return size == o.size && hash == o.hash; }
};

// relative path -> signature
using TreeSig = std::map<std::string, FileSig>;

class Fnv1a64 {
public:
    void update(const void* data, size_t n) {
        const unsigned char* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < n; ++i) {
            h_ ^= p[i];
            h_ *= 1099511628211ULL;
        }
    }
    uint64_t value() const { return h_; }

private:
    uint64_t h_ = 14695981039346656037ULL;
};

// Two backups are the same when both have files and every path, size and hash matches.
inline bool trees_identical(const TreeSig& a, const TreeSig& b) { return !a.empty() && a == b; }

// Backup folders are named by a millisecond timestamp. Returns the newest numeric name that is smaller than
// `current` ("" when there is none). Non-numeric names are ignored.
inline std::string newest_before(const std::vector<std::string>& names, const std::string& current) {
    auto num = [](const std::string& s, uint64_t& v) {
        if (s.empty() || s.size() > 19) return false;
        v = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + static_cast<uint64_t>(c - '0');
        }
        return true;
    };
    uint64_t cur = 0;
    if (!num(current, cur)) return "";
    std::string best;
    uint64_t best_v = 0;
    for (const auto& n : names) {
        uint64_t v = 0;
        if (!num(n, v) || v >= cur) continue;
        if (best.empty() || v > best_v) {
            best = n;
            best_v = v;
        }
    }
    return best;
}

} // namespace ps5mod
