#pragma once

#include "common.hpp"
#include <sys/types.h>
#include <unordered_set>

namespace ps5mod {

struct DaemonConfig {
    bool unsafe_mode = false;
    uint16_t http_port = 9500;
    uint16_t bin_port = 9501;
    bool auto_save_backup = true;
    bool auto_load_patches = false;
    bool auto_load_plugins = false;
    int32_t default_user_id = -1;
    std::string api_key;  // 6-digit PIN required by HTTP, binary stream and FTP
};

class SafetyGuard {
public:
    static SafetyGuard& instance();

    bool init();
    const DaemonConfig& config() const { return cfg_; }
    bool set_unsafe_mode(bool enabled);
    bool disable_autoload_flags();

    // Constant-time compare; an empty stored key rejects everything (fail closed)
    bool check_api_key(const std::string& candidate) const;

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

private:
    SafetyGuard() = default;
    bool load_or_create_config();
    bool save_config() const;
    void write_pin_log() const;

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    DaemonConfig cfg_;
    mutable int failed_attempts_ = 0;
    mutable time_t locked_until_ = 0;
    std::unordered_set<std::string> backed_up_titles_;
};

} // namespace ps5mod
