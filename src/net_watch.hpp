#pragma once
// Decides when the daemon should re-open its listening sockets: after the console's network changed (another network,
// cable or Wi-Fi back) or when the daemon no longer answers on its own port. Pure logic, unit-tested on a PC
// (tests/cpp/test_net_watch.cpp); the socket work is in main.cpp.
#include <stdint.h>
#include <algorithm>
#include <string>
#include <vector>

namespace ps5mod {

// Sorted, de-duplicated list of the console's non-loopback IPv4 addresses ("" entries dropped).
inline std::vector<std::string> normalize_addresses(std::vector<std::string> a) {
    a.erase(std::remove_if(a.begin(), a.end(), [](const std::string& s) { return s.empty() || s.compare(0, 4, "127.") == 0 || s == "0.0.0.0"; }), a.end());
    std::sort(a.begin(), a.end());
    a.erase(std::unique(a.begin(), a.end()), a.end());
    return a;
}

class NetWatch {
public:
    static constexpr int kSettleTicks = 2;       // a changed address list must stay the same this many ticks
    static constexpr int kProbeFailTicks = 3;    // own-port probe failed this many ticks in a row (with an address up)
    static constexpr int64_t kMinGapMs = 10000;  // never refresh more often than this

    // Called once per tick (about every 2 s). Returns true when the servers should be re-opened now.
    bool tick(const std::vector<std::string>& raw_addrs, bool probe_ok, int64_t now_ms) {
        std::vector<std::string> cur = normalize_addresses(raw_addrs);
        if (!initialised_) {
            initialised_ = true;
            applied_ = cur;
            pending_ = cur;
            return false;
        }
        if (cur != pending_) {          // still moving: restart the settle count
            pending_ = cur;
            settled_ = 0;
        } else if (settled_ < 1000) {
            ++settled_;
        }
        if (cur.empty()) {              // no network at all: nothing to open on yet, remember to refresh when it returns
            probe_fail_ = 0;
            need_refresh_ = true;
            return false;
        }
        probe_fail_ = probe_ok ? 0 : probe_fail_ + 1;
        bool want = need_refresh_ || (settled_ >= kSettleTicks && cur != applied_) || probe_fail_ >= kProbeFailTicks;
        if (want && settled_ < kSettleTicks && cur != applied_) want = false;   // wait until the new address is stable
        if (!want) return false;
        if (last_refresh_ms_ != 0 && now_ms - last_refresh_ms_ < kMinGapMs) return false;
        last_refresh_ms_ = now_ms;
        applied_ = cur;
        need_refresh_ = false;
        probe_fail_ = 0;
        return true;
    }
    const std::vector<std::string>& applied() const { return applied_; }

private:
    bool initialised_ = false;
    bool need_refresh_ = false;
    int settled_ = 0;
    int probe_fail_ = 0;
    int64_t last_refresh_ms_ = 0;
    std::vector<std::string> applied_, pending_;
};

}  // namespace ps5mod
