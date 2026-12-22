#pragma once

#include "common.hpp"
#include "attempt_limiter.hpp"
#include "backup_policy.hpp"
#include <sys/types.h>
#include <unordered_set>

namespace ps5mod {

struct DaemonConfig {
    bool unsafe_mode = false;
    uint16_t http_port = 9500;
    uint16_t bin_port = 9501;
    bool auto_save_backup = true;
    std::string backup_root;   // empty = default; see effective_backup_root()
    bool auto_load_patches = false;
    bool auto_load_plugins = false;
    int32_t default_user_id = -1;
    std::string api_key;  // 6-digit PIN required by HTTP, binary stream and FTP
};

// realpath() of the deepest existing ancestor + the rest (used by the write whitelist and the mod installer)
bool resolve_real_path(const std::string& p, std::string& out);

class SafetyGuard {
public:
    static SafetyGuard& instance();

    bool init();
    const DaemonConfig& config() const { return cfg_; }
    bool set_unsafe_mode(bool enabled);
    bool disable_autoload_flags();

    // Constant-time compare; an empty stored key rejects everything (fail closed).
    // `client` (peer IP, see peer_address()) keys the lockout, so one noisy host cannot lock out the owner.
    bool check_api_key(const std::string& candidate, const std::string& client = "") const;

    // Filesystem write/delete/rename whitelist (/data/ and /mnt/usb0/ only)
    bool canonicalize_path(const std::string& raw, std::string& out) const;
    bool is_write_path_allowed(const std::string& raw, std::string& canon_out, std::string& err_reason) const;
    bool is_read_path_allowed(const std::string& raw, std::string& canon_out, std::string& err_reason) const;

    // Process lock: PPSA* / CUSA* only unless unsafe_mode == true
    bool is_system_process(const std::string& comm, const std::string& title_id) const;
    bool is_game_process(const std::string& title_id) const;
    bool check_process_write_allowed(pid_t pid, const std::string& comm,
                                     const std::string& title_id, std::string& err_code,
                                     std::string& err_hint) const;

    // Automatic first-write save backup per Title ID per session
    bool ensure_first_write_backup(const std::string& title_id, std::string& backup_path_out);
    bool has_session_backup(const std::string& title_id) const;
    // Warning produced by the last ensure_first_write_backup() on THIS thread (cleared by the call).
    // The HTTP layer adds it to the response as "backup_warning".
    static std::string take_backup_warning();

private:
    SafetyGuard() = default;
    bool load_or_create_config();
    bool save_config() const;
    void write_pin_log() const;

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    DaemonConfig cfg_;
    mutable AttemptLimiter limiter_;
    BackupTracker backups_;
};

// Dotted-quad address of the peer of a connected socket ("" if unknown / not IPv4).
std::string peer_address(int fd);

} // namespace ps5mod
