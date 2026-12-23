#pragma once
// Pure parts of daemon-mediated plugin hooks (docs/SDK_DESIGN.md): request file names, request lines, answers, limits.
// The service that applies them is plugin_hooks.cpp. Nothing here touches the console.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ps5mod {
namespace plughook {

constexpr size_t kMaxRequestBytes = 128;      // a request line is ~45 bytes
constexpr size_t kMaxHooksPerPlugin = 64;
constexpr size_t kMaxRequestsPerTick = 10;    // the watchdog ticks every 500 ms: at most 20 requests/s
constexpr uint64_t kMaxRva = 0x40000000ULL;   // 1 GiB: far above any title image; the real bound is the image size

struct Request {
    enum Op { RetInt, Remove } op = RetInt;
    uint64_t rva = 0;
    int64_t value = 0;
    uint64_t id = 0;   // Remove
};

// "<pid>-<seq>.req" -> pid, seq. Anything else (other suffix, extra characters, leading zeros, overflow) is rejected.
inline bool parse_request_name(const std::string& name, int32_t& pid, uint32_t& seq) {
    if (name.size() < 7 || name.size() > 32 || name.compare(name.size() - 4, 4, ".req") != 0) return false;
    const std::string stem = name.substr(0, name.size() - 4);
    const size_t dash = stem.find('-');
    if (dash == std::string::npos || dash == 0 || dash + 1 >= stem.size()) return false;
    auto num = [](const std::string& s, uint64_t& out) {
        if (s.empty() || s.size() > 10 || (s.size() > 1 && s[0] == '0')) return false;
        uint64_t v = 0;
        for (char c : s) { if (c < '0' || c > '9') return false; v = v * 10 + static_cast<uint64_t>(c - '0'); }
        out = v;
        return true;
    };
    uint64_t p = 0, q = 0;
    if (!num(stem.substr(0, dash), p) || !num(stem.substr(dash + 1), q)) return false;
    if (p == 0 || p > 0x7FFFFFFFULL || q > 0xFFFFFFFFULL) return false;
    pid = static_cast<int32_t>(p);
    seq = static_cast<uint32_t>(q);
    return true;
}

inline std::string result_name(int32_t pid, uint32_t seq) { return std::to_string(pid) + "-" + std::to_string(seq) + ".res"; }

inline bool parse_hex16(const std::string& s, uint64_t& out) {
    if (s.size() != 16) return false;
    uint64_t v = 0;
    for (char c : s) {
        int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (d < 0) return false;
        v = (v << 4) | static_cast<uint64_t>(d);
    }
    out = v;
    return true;
}

// "ret_int <16 hex> <16 hex>\n" or "remove <decimal id>\n". A request that does not end with a newline is not complete
// yet and is NOT parsed (the caller waits for the next tick).
inline bool request_complete(const std::string& text) { return !text.empty() && text.back() == '\n'; }

inline bool parse_request(const std::string& text, Request& out, std::string& err) {
    if (text.size() > kMaxRequestBytes) { err = "invalid"; return false; }
    if (!request_complete(text)) { err = "incomplete"; return false; }
    std::string line = text.substr(0, text.size() - 1);
    if (line.find('\n') != std::string::npos || line.find('\r') != std::string::npos) { err = "invalid"; return false; }
    std::vector<std::string> w;
    size_t pos = 0;
    while (true) {
        size_t sp = line.find(' ', pos);
        w.push_back(line.substr(pos, sp == std::string::npos ? std::string::npos : sp - pos));
        if (sp == std::string::npos) break;
        pos = sp + 1;
    }
    if (w.size() == 3 && w[0] == "ret_int") {
        uint64_t rva = 0, val = 0;
        if (!parse_hex16(w[1], rva) || !parse_hex16(w[2], val) || rva == 0 || rva >= kMaxRva) { err = "invalid"; return false; }
        out.op = Request::RetInt;
        out.rva = rva;
        out.value = static_cast<int64_t>(val);
        return true;
    }
    if (w.size() == 2 && w[0] == "remove") {
        if (w[1].empty() || w[1].size() > 10) { err = "invalid"; return false; }
        uint64_t id = 0;
        for (char c : w[1]) { if (c < '0' || c > '9') { err = "invalid"; return false; } id = id * 10 + static_cast<uint64_t>(c - '0'); }
        if (id == 0) { err = "invalid"; return false; }
        out.op = Request::Remove;
        out.id = id;
        return true;
    }
    err = "invalid";
    return false;
}

inline std::string answer_ok(uint64_t id) { return "OK " + std::to_string(id) + "\n"; }
inline std::string answer_err(const std::string& word) { return "ERR " + word + "\n"; }

// Which hook ids each plugin process owns. A plugin can only remove its own hooks, and has a limit.
class Owners {
public:
    bool can_add(int32_t pid) const {
        auto it = m_.find(pid);
        return it == m_.end() || it->second.size() < kMaxHooksPerPlugin;
    }
    void add(int32_t pid, uint64_t id) { m_[pid].push_back(id); }
    bool owns(int32_t pid, uint64_t id) const {
        auto it = m_.find(pid);
        if (it == m_.end()) return false;
        for (uint64_t x : it->second) if (x == id) return true;
        return false;
    }
    void forget(int32_t pid, uint64_t id) {
        auto it = m_.find(pid);
        if (it == m_.end()) return;
        for (size_t i = 0; i < it->second.size(); ++i) if (it->second[i] == id) { it->second.erase(it->second.begin() + static_cast<long>(i)); break; }
        if (it->second.empty()) m_.erase(it);
    }
    std::vector<uint64_t> take_all(int32_t pid) {
        auto it = m_.find(pid);
        if (it == m_.end()) return {};
        std::vector<uint64_t> v = std::move(it->second);
        m_.erase(it);
        return v;
    }
    std::vector<int32_t> pids() const {
        std::vector<int32_t> v;
        for (const auto& kv : m_) v.push_back(kv.first);
        return v;
    }
    std::vector<uint64_t> ids(int32_t pid) const { auto it = m_.find(pid); return it == m_.end() ? std::vector<uint64_t>() : it->second; }
    size_t count(int32_t pid) const { auto it = m_.find(pid); return it == m_.end() ? 0 : it->second.size(); }

private:
    std::map<int32_t, std::vector<uint64_t>> m_;
};

}  // namespace plughook
}  // namespace ps5mod
