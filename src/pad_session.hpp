#pragma once

// Who uses the virtual controller, and which real controllers the console has. Pure logic, unit-tested on a PC
// (tests/cpp/test_pad_session.cpp); ConsoleIO feeds it kernel log lines and acts on what it says.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <string>
#include <vector>

namespace ps5mod {

// Connected controllers, learned from the kernel log:
//   [Umm] processMbusEvent() event=DEVICE_ADDED deviceId=0x70300 deviceType=22 userId=0x0(0)      (also OWNER_CHANGED, REMOVED)
//   [CIM] [0] 0x000000000005030d 0x10af96e9   1   22  52494848    0x00000000    0                 (table of the pads in use)
//   [SceCdlgApp][Pss] Open Pad [0x0000000000030300, 0, 0]: ret=0x03040800                        (a pad from before the daemon)
class PadDevices {
public:
    void feed(const std::string& line) {
        uint64_t id = 0;
        size_t p = line.find("processMbusEvent() event=DEVICE_");
        if (p != std::string::npos) {
            if (!hex_after(line, "deviceId=", id) || !is_pad(line)) return;
            const std::string ev = line.substr(p + 32, 13);
            uint64_t user = 0;
            hex_after(line, "userId=", user);
            if (ev.compare(0, 7, "REMOVED") == 0) { pads_.erase(id); removed_.insert(id); }
            else if (ev.compare(0, 5, "ADDED") == 0) { pads_[id] = user; removed_.erase(id); arrivals_.push_back(id); }
            else if (ev.compare(0, 13, "OWNER_CHANGED") == 0) pads_[id] = user;
            return;
        }
        if ((p = line.find("[CIM] [")) != std::string::npos) {
            unsigned long long dev = 0, user = 0;
            long main_type = 0, sub_type = 0;
            const char* row = strstr(line.c_str() + p, "0x");
            if (!row || sscanf(row, "%llx %llx %ld %ld", &dev, &user, &main_type, &sub_type) != 4) return;
            if (main_type == 1 && dev != ~0ULL) pads_[dev] = user;
            return;
        }
        if ((p = line.find("Open Pad [0x")) != std::string::npos) {
            unsigned long long dev = 0;
            unsigned long type = 1, ret = 0;
            const char* r = strstr(line.c_str() + p, "ret=0x");
            if (!r || sscanf(line.c_str() + p, "Open Pad [%llx, %lu", &dev, &type) != 2) return;
            ret = strtoul(r + 4, nullptr, 16);
            if (type == 0 && ret < 0x80000000UL && dev && !pads_.count(dev)) pads_[dev] = 0;
        }
    }

    const std::map<uint64_t, uint64_t>& all() const { return pads_; }   // device -> user (0 = not known)
    size_t arrivals() const { return arrivals_.size(); }
    bool removed(uint64_t id) const { return removed_.count(id) != 0; }   // the console said so
    // A controller other than `ours` that connected after `since` (an earlier arrivals()); 0 = none.
    uint64_t arrived_since(size_t since, uint64_t ours) const {
        for (size_t i = since; i < arrivals_.size(); ++i)
            if (arrivals_[i] != ours) return arrivals_[i];
        return 0;
    }
    // Controllers to disconnect when `ours` takes over for `user`; another player's controller stays.
    std::vector<uint64_t> others(uint64_t ours, uint64_t user) const {
        std::vector<uint64_t> out;
        for (const auto& d : pads_)
            if (d.first != ours && (d.second == 0 || d.second == user)) out.push_back(d.first);
        return out;
    }

private:
    std::map<uint64_t, uint64_t> pads_;
    std::vector<uint64_t> arrivals_;
    std::set<uint64_t> removed_;

    static bool hex_after(const std::string& s, const char* key, uint64_t& out) {
        const size_t p = s.find(key);
        if (p == std::string::npos) return false;
        out = strtoull(s.c_str() + p + strlen(key), nullptr, 16);
        return true;
    }
    static bool is_pad(const std::string& s) {
        const size_t p = s.find("deviceType=");
        return p != std::string::npos && atoi(s.c_str() + p + 11) == 22;
    }
};

// The rules for using the virtual pad: an optional owner keeps other clients out, a takeover ends when the person picks up
// their own controller, and a pad that was opened for a client (owner, takeover or lease) is closed when nobody has used
// it for a while, so clients can leave it connected between two steps.
class PadSession {
public:
    static constexpr uint64_t kIdleMs = 10 * 60 * 1000;
    static constexpr uint64_t kUserHoldMs = 30 * 60 * 1000;

    // Empty = allowed, else the error code.
    std::string check_open(const std::string& who, bool again, uint64_t now) {
        if (user_has_it(now) && !again) return "E_USER_HAS_PAD";
        return owned_by_other(who) ? "E_BUSY" : "";
    }
    std::string check_use(const std::string& who, uint64_t now) {
        if (user_has_it(now)) return "E_USER_HAS_PAD";
        if (owned_by_other(who)) return "E_BUSY";
        last_use_ = now;
        return "";
    }
    bool owned_by_other(const std::string& who) const { return active_ && !owner_.empty() && owner_ != who; }

    void opened(const std::string& who, bool takeover, bool lease, uint64_t device, size_t arrivals, uint64_t now) {
        if (!active_ || !who.empty()) owner_ = who;
        takeover_ = takeover || (active_ && takeover_);
        // A pad that somebody opened by hand stays open when a screenshot or a macro uses it in between
        lease_ = active_ ? lease_ && lease : lease;
        if (!active_ || device != device_) { device_ = device; since_ = arrivals; }
        active_ = true;
        last_use_ = now;
        user_since_ = 0;
    }
    void closed() {
        active_ = takeover_ = lease_ = false;
        owner_.clear();
        device_ = 0;
    }
    // The person connected a controller while the agent had it.
    bool user_returned(const PadDevices& d) const { return active_ && takeover_ && d.arrived_since(since_, device_) != 0; }
    void give_to_user(uint64_t now) { closed(); user_since_ = now ? now : 1; }
    void forget_user() { user_since_ = 0; }     // a new game started: a new run
    bool user_has_it(uint64_t now) const { return user_since_ != 0 && now - user_since_ < kUserHoldMs; }
    bool idle(uint64_t now) const { return active_ && (takeover_ || lease_ || !owner_.empty()) && now - last_use_ >= kIdleMs; }
    void touch(uint64_t now) { last_use_ = now; }

    bool active() const { return active_; }
    bool takeover() const { return takeover_; }
    const std::string& owner() const { return owner_; }

private:
    bool active_ = false, takeover_ = false, lease_ = false;
    std::string owner_;
    uint64_t device_ = 0;
    size_t since_ = 0;
    uint64_t last_use_ = 0;
    uint64_t user_since_ = 0;
};

}  // namespace ps5mod
