#pragma once

// Pure path policy for the filesystem write whitelist. Kept free of any PS5/POSIX
// dependency so it can be unit-tested on a development machine
// (tests/cpp/test_path_policy.cpp).

#include <functional>
#include <string>
#include <vector>
#include <string.h>

namespace ps5mod {
namespace path_policy {

// Collapses "//", "." and ".." segments. Rejects relative paths, NUL, backslashes
// and any ".." that would climb above the root.
inline bool canonicalize(const std::string& raw, std::string& out) {
    if (raw.empty() || raw[0] != '/') return false;
    for (char c : raw) {
        if (c == '\0' || c == '\\') return false;
    }
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && raw[i] == '/') ++i;
        if (i >= raw.size()) break;
        size_t j = i;
        while (j < raw.size() && raw[j] != '/') ++j;
        std::string seg = raw.substr(i, j - i);
        if (seg == ".") {
            // skip
        } else if (seg == "..") {
            if (parts.empty()) return false;  // traversal above root
            parts.pop_back();
        } else {
            parts.push_back(std::move(seg));
        }
        i = j;
    }
    out = "/";
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out.push_back('/');
        out += parts[k];
    }
    return true;
}

// True when canon is `dir` itself or lives below it (so "/data2" is NOT under "/data").
inline bool has_prefix_dir(const std::string& canon, const char* dir) {
    size_t dlen = strlen(dir);
    if (canon.size() < dlen) return false;
    if (canon.compare(0, dlen, dir) != 0) return false;
    return canon.size() == dlen || canon[dlen] == '/';
}

inline bool write_allowed(const std::string& raw, std::string& canon_out, std::string& err_reason) {
    if (!canonicalize(raw, canon_out)) {
        err_reason = "Invalid or non-absolute path";
        return false;
    }
    // Explicitly hard-block system partitions even if someone tries weird symlinks
    if (has_prefix_dir(canon_out, "/system") ||
        has_prefix_dir(canon_out, "/system_ex") ||
        has_prefix_dir(canon_out, "/preinst") ||
        has_prefix_dir(canon_out, "/preinst2") ||
        has_prefix_dir(canon_out, "/dev") ||
        has_prefix_dir(canon_out, "/update")) {
        err_reason = "System partition is hard-blocked against writes";
        return false;
    }
    // Strict whitelist: ONLY /data/ and /mnt/usb0/
    if (has_prefix_dir(canon_out, "/data") || has_prefix_dir(canon_out, "/mnt/usb0")) {
        return true;
    }
    err_reason = "Writes are strictly whitelisted to /data/ and /mnt/usb0/";
    return false;
}

inline bool read_allowed(const std::string& raw, std::string& canon_out, std::string& err_reason) {
    if (!canonicalize(raw, canon_out)) {
        err_reason = "Invalid or non-absolute path";
        return false;
    }
    return true;
}

// Symlink-aware variant. The lexical check above cannot see that /data/x may be a symlink into /system, so the path is
// also resolved (deepest existing ancestor, via `resolve`) and the result must still lie under a whitelisted root. The
// roots are resolved the same way, so a console where /data itself is a link to another mount keeps working.
using Resolver = std::function<bool(const std::string&, std::string&)>;

inline bool write_allowed_real(const std::string& raw, const Resolver& resolve, std::string& canon_out, std::string& err_reason) {
    if (!write_allowed(raw, canon_out, err_reason)) return false;
    if (!resolve) return true;
    std::string real;
    if (!resolve(canon_out, real)) {
        err_reason = "Cannot resolve the path (symlink check failed)";
        return false;
    }
    std::string rc, why;
    if (has_prefix_dir(real, "/system") || has_prefix_dir(real, "/system_ex") || has_prefix_dir(real, "/preinst") ||
        has_prefix_dir(real, "/preinst2") || has_prefix_dir(real, "/dev") || has_prefix_dir(real, "/update")) {
        err_reason = "Path resolves through a symlink into a system partition: " + real;
        return false;
    }
    static const char* kRoots[] = {"/data", "/mnt/usb0"};
    for (const char* root : kRoots) {
        if (!has_prefix_dir(canon_out, root)) continue;   // the root this path was admitted under
        std::string rr;
        if (!resolve(root, rr)) rr = root;
        if (has_prefix_dir(real, rr.c_str())) return true;
    }
    err_reason = "Path resolves through a symlink outside the whitelist: " + real;
    return false;
}

}  // namespace path_policy
}  // namespace ps5mod
