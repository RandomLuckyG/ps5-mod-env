#pragma once

// Which screenshot files the daemon may delete after it has handed them to the host.
// Only a file that THIS capture call created (never the user's own older screenshots) and only inside the
// console's capture folders. Pure logic, tested on a PC (tests/cpp/test_capture_policy.cpp).

#include <string>
#include <vector>

namespace ps5mod {
namespace capture_policy {

inline bool ends_with(const std::string& s, const char* suf) {
    size_t n = std::char_traits<char>::length(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

inline bool deletable(const std::string& path, bool created_by_this_call) {
    if (!created_by_this_call) return false;
    static const char* kRoots[] = {"/user/av_contents/photo/", "/user/av_contents/sdr/"};
    bool under = false;
    for (const char* r : kRoots) {
        std::string root = r;
        if (path.size() > root.size() && path.compare(0, root.size(), root) == 0) under = true;
    }
    if (!under) return false;
    if (path.find("..") != std::string::npos || path.find('\0') != std::string::npos || path.find("//") != std::string::npos) return false;
    return ends_with(path, ".jxr") || ends_with(path, ".png") || ends_with(path, ".jpg") || ends_with(path, ".jpeg");
}

// The console keeps "<stem>.meta" and "<stem>.dat" next to every screenshot. They belong to the screenshot we
// created, so they go with it (same folder, same stem, only these two extensions; empty if the image is not deletable).
inline std::vector<std::string> sidecars(const std::string& path, bool created_by_this_call) {
    std::vector<std::string> out;
    if (!deletable(path, created_by_this_call)) return out;
    size_t dot = path.find_last_of('.');
    std::string stem = path.substr(0, dot);
    out.push_back(stem + ".meta");
    out.push_back(stem + ".dat");
    return out;
}

}  // namespace capture_policy
}  // namespace ps5mod
