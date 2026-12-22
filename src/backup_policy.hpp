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

// Where save backups go. Normally the fixed default. A config value ("backup_root") can point somewhere else INSIDE
// /data/ps5_mod_env/ so the failure path of the automatic backup can be tested on a console without touching real data
// or the disk (point it below a regular file). Anything else falls back to the default.
inline std::string effective_backup_root(const std::string& configured) {
    static const char* kDefault = "/data/ps5_mod_env/backups";
    static const std::string kPrefix = "/data/ps5_mod_env/";
    if (configured.size() <= kPrefix.size() || configured.compare(0, kPrefix.size(), kPrefix) != 0) return kDefault;
    if (configured.find("..") != std::string::npos || configured.find("//") != std::string::npos ||
        configured.back() == '/')
        return kDefault;
    return configured;
}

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
