#pragma once

// "Did you mean ..." for an unknown endpoint. Pure logic, unit-tested on a PC (tests/cpp/test_route_hint.cpp).
// The route list is route_list.inc, written by tests/gen_routes.py.

#include <algorithm>
#include <string>
#include <vector>

namespace ps5mod {
namespace routehint {

inline size_t edit_distance(const std::string& a, const std::string& b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diag = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t up = row[j];
            row[j] = std::min(std::min(row[j] + 1, row[j - 1] + 1), diag + (a[i - 1] == b[j - 1] ? 0 : 1));
            diag = up;
        }
    }
    return row[b.size()];
}

// Lower is nearer; 100 and more = not related.
inline int score(const std::string& want, const std::string& have) {
    if (want == have) return 0;                                                        // only the method was wrong
    const std::string wl = want.substr(want.rfind('/') + 1), hl = have.substr(have.rfind('/') + 1);
    if (have.size() > 1 && want.compare(0, have.size() + 1, have + "/") == 0) return 1;   // /fs/list -> /fs
    if (!wl.empty() && wl == hl) return 2;                                             // /status -> /console/status
    const int d = static_cast<int>(edit_distance(want, have));
    if (d <= 2 || d * 4 <= static_cast<int>(want.size())) return 10 + d;
    const size_t g = want.find('/', 1);
    if (g != std::string::npos && have.compare(0, g + 1, want.substr(0, g + 1)) == 0) return 40 + d;   // same group
    return 100;
}

// routes: "GET /console/status"; the answer holds at most three, the nearest first.
inline std::vector<std::string> nearest(const std::string& path, const char* const* routes, size_t count) {
    if (path.empty() || path[0] != '/' || path.size() > 128) return {};
    std::vector<std::pair<int, std::string>> found;
    for (size_t i = 0; i < count; ++i) {
        const std::string r = routes[i];
        const int s = score(path, r.substr(r.find(' ') + 1));
        if (s < 100) found.emplace_back(s, r);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> out;
    for (size_t i = 0; i < found.size() && i < 3; ++i) out.push_back(found[i].second);
    return out;
}

}  // namespace routehint
}  // namespace ps5mod
