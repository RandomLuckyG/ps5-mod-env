#pragma once

// Decides when the automatic first-write save backup must run (again). Pure logic with injected time,
// unit-tested on a PC (tests/cpp/test_backup_policy.cpp). Not thread-safe: the caller holds a mutex.
//
//  * A successful backup (or "nothing to back up") is final for the session.
//  * A FAILED backup is never marked as done: the next write retries after kRetrySeconds, and until a
//    backup succeeds every write reports a warning (so the caller can surface it in the API response).

#include <stdint.h>

#include <string>
#include <unordered_map>

namespace ps5mod {

enum class BackupOutcome { Ok, NothingToBackup, Failed };
enum class BackupAction { AlreadyDone, Attempt, WaitRetry };

class BackupTracker {
public:
    static constexpr int64_t kRetrySeconds = 60;

    BackupAction next(const std::string& title, int64_t now) const {
        auto it = state_.find(title);
        if (it == state_.end()) return BackupAction::Attempt;
        if (it->second.done) return BackupAction::AlreadyDone;
        return now - it->second.last_fail >= kRetrySeconds ? BackupAction::Attempt : BackupAction::WaitRetry;
    }

    void record(const std::string& title, BackupOutcome o, int64_t now, const std::string& err = "") {
        Entry& e = state_[title];
        if (o == BackupOutcome::Failed) {
            e.done = false;
            e.last_fail = now;
            e.last_error = err;
        } else {
            e.done = true;
            e.last_error.clear();
        }
    }

    bool is_done(const std::string& title) const {
        auto it = state_.find(title);
        return it != state_.end() && it->second.done;
    }
    int64_t retry_in(const std::string& title, int64_t now) const {
        auto it = state_.find(title);
        if (it == state_.end() || it->second.done) return 0;
        int64_t left = kRetrySeconds - (now - it->second.last_fail);
        return left > 0 ? left : 0;
    }
    std::string last_error(const std::string& title) const {
        auto it = state_.find(title);
        return it == state_.end() ? std::string() : it->second.last_error;
    }

private:
    struct Entry {
        bool done = false;
        int64_t last_fail = 0;
        std::string last_error;
    };
    std::unordered_map<std::string, Entry> state_;
};

}  // namespace ps5mod
