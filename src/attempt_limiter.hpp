#pragma once

// PIN guess throttling, free of any PS5/POSIX dependency so it can be unit-tested on a PC
// (tests/cpp/test_attempt_limiter.cpp). Not thread-safe: the caller holds a mutex.
//
//  * Per client (IP): kPerClientFails wrong PINs lock THAT client for kLockSeconds. Someone
//    hammering the console from another machine no longer locks the owner out.
//  * Global ceiling: kGlobalFails wrong PINs from any clients within kGlobalWindow seconds lock
//    everybody for kLockSeconds, so guessing from many addresses is still bounded.

#include <stdint.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace ps5mod {

class AttemptLimiter {
public:
    static constexpr int kPerClientFails = 5;
    static constexpr int kGlobalFails = 30;
    static constexpr int64_t kGlobalWindow = 600;
    static constexpr int64_t kLockSeconds = 60;
    static constexpr size_t kMaxTracked = 256;

    // May this client even try a PIN right now? (Does not count as an attempt.)
    bool allowed(const std::string& client, int64_t now) const {
        if (now < global_locked_until_) return false;
        auto it = clients_.find(client);
        return it == clients_.end() || now >= it->second.locked_until;
    }

    // Returns true when this failure started a lock (per-client or global).
    bool record_failure(const std::string& client, int64_t now) {
        bool locked = false;
        if (clients_.size() >= kMaxTracked && clients_.find(client) == clients_.end()) evict(now);
        Entry& e = clients_[client];
        if (++e.fails >= kPerClientFails) {
            e.fails = 0;
            e.locked_until = now + kLockSeconds;
            locked = true;
        }
        if (now - window_start_ > kGlobalWindow) {
            window_start_ = now;
            window_fails_ = 0;
        }
        if (++window_fails_ >= kGlobalFails) {
            window_fails_ = 0;
            window_start_ = now;
            global_locked_until_ = now + kLockSeconds;
            locked = true;
        }
        return locked;
    }

    void record_success(const std::string& client) { clients_.erase(client); }

private:
    struct Entry {
        int fails = 0;
        int64_t locked_until = 0;
    };

    // Table full (many distinct sources): drop expired entries, then everything that is not locked.
    void evict(int64_t now) {
        std::vector<std::string> drop;
        for (const auto& kv : clients_)
            if (now >= kv.second.locked_until) drop.push_back(kv.first);
        for (const auto& k : drop) clients_.erase(k);
    }

    std::unordered_map<std::string, Entry> clients_;
    int64_t global_locked_until_ = 0;
    int64_t window_start_ = 0;
    int window_fails_ = 0;
};

}  // namespace ps5mod
