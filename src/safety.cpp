#include "safety.hpp"
#include <stdlib.h>
#include "path_policy.hpp"
#include "log_hub.hpp"
#include "vfs_save.hpp"

#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>

namespace ps5mod {

static const char* kBaseDir    = "/data/ps5_mod_env";
static const char* kConfigPath = "/data/ps5_mod_env/config.json";
static const char* kPinLogPath = "/data/ps5_mod_env/pin.log";
static const char* kBackupRoot = "/data/ps5_mod_env/backups";
static const char* kCrashRoot  = "/data/ps5_mod_env/crashes";

// 6-digit PIN. Short enough to type, so guessing is throttled in check_api_key().
static std::string generate_api_key() {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return "";
    uint32_t v = 0;
    bool ok = false;
    for (int i = 0; i < 64 && !ok; ++i) {
        if (read(fd, &v, sizeof(v)) != static_cast<ssize_t>(sizeof(v))) break;
        ok = v < 4294000000u;  // rejection sampling: no modulo bias
    }
    close(fd);
    if (!ok) return "";
    v %= 1000000u;
    std::string out(6, '0');
    for (int i = 5; i >= 0; --i, v /= 10) out[i] = static_cast<char>('0' + v % 10);
    return out;
}

static bool is_pin(const std::string& s) {
    return s.size() == 6 && s.find_first_not_of("0123456789") == std::string::npos;
}

static time_t monotonic_seconds() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

// 5 wrong PINs from one client lock that client for 60 s; 30 wrong PINs from anyone within
// 10 minutes lock everybody for 60 s (see attempt_limiter.hpp).
bool SafetyGuard::check_api_key(const std::string& candidate, const std::string& client, bool ftp) const {
    MutexGuard g(&mu_);
    if (candidate.empty()) return false;  // no attempt, not a guess
    // Loopback is exempt: the next daemon instance asks this one to exit with the PIN (src/main.cpp), and nothing can sniff 127.0.0.1.
    if (cfg_.require_challenge && !ftp && client != "127.0.0.1") return false;
    if (cfg_.ftp_require_challenge && ftp) return false;   // FTP login by challenge only  // the clear PIN is switched off (config.json require_challenge)
    const int64_t now = static_cast<int64_t>(monotonic_seconds());
    if (!limiter_.allowed(client, now)) return false;
    const std::string& key = cfg_.api_key;
    if (key.empty()) return false;
    unsigned char diff = candidate.size() == key.size() ? 0 : 1;
    for (size_t i = 0; i < key.size() && i < candidate.size(); ++i) {
        diff |= static_cast<unsigned char>(key[i] ^ candidate[i]);
    }
    if (diff == 0) {
        limiter_.record_success(client);
        return true;
    }
    if (limiter_.record_failure(client, now)) {
        LogHub::instance().push("safety", "WARN",
            "Too many wrong PINs from " + (client.empty() ? std::string("unknown") : client) + ": access locked for 60 s");
    }
    return false;
}

std::string SafetyGuard::issue_challenge() const {
    unsigned char raw[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return "";
    ssize_t n = read(fd, raw, sizeof(raw));
    close(fd);
    if (n != static_cast<ssize_t>(sizeof(raw))) return "";
    std::string nonce = to_hex_lower(raw, sizeof(raw));
    MutexGuard g(&mu_);
    if (!challenges_.add(nonce, static_cast<int64_t>(monotonic_seconds()))) return "";
    return nonce;
}

bool SafetyGuard::check_challenge_response(const std::string& value, const std::string& method,
                                           const std::string& path, const std::string& client) const {
    std::string nonce, mac;
    if (!parse_auth_response(value, nonce, mac)) return false;
    MutexGuard g(&mu_);
    const int64_t now = static_cast<int64_t>(monotonic_seconds());
    if (!limiter_.allowed(client, now)) return false;
    if (cfg_.api_key.empty()) return false;
    const std::string& hmac_key = pick_challenge_key(cfg_.auth_secret, cfg_.api_key);
    // The nonce is used up whether or not the MAC is right: one try per challenge.
    bool fresh = challenges_.consume(nonce, now);
    bool ok = fresh && const_time_equal(mac, challenge_mac(hmac_key, nonce, method, path));
    if (ok) {
        limiter_.record_success(client);
        return true;
    }
    if (limiter_.record_failure(client, now)) {
        LogHub::instance().push("safety", "WARN",
            "Too many wrong logins from " + (client.empty() ? std::string("unknown") : client) + ": access locked for 60 s");
    }
    return false;
}

std::string peer_address(int fd) {
    struct sockaddr_in sa;
    socklen_t len = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    if (getpeername(fd, reinterpret_cast<struct sockaddr*>(&sa), &len) != 0 || sa.sin_family != AF_INET) return "";
    char buf[INET_ADDRSTRLEN] = {0};
    if (!inet_ntop(AF_INET, &sa.sin_addr, buf, sizeof(buf))) return "";
    return buf;
}

SafetyGuard& SafetyGuard::instance() {
    static SafetyGuard inst;
    return inst;
}

static void mkdir_p(const std::string& path) {
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' && cur.size() > 1) {
            mkdir(cur.c_str(), 0755);
        }
    }
    if (!cur.empty()) mkdir(cur.c_str(), 0755);
}

bool SafetyGuard::init() {
    MutexGuard g(&mu_);
    mkdir_p(kBaseDir);
    mkdir_p(kBackupRoot);
    mkdir_p(kCrashRoot);
    const bool ok = load_or_create_config();
    write_pin_log();
    return ok;
}

bool SafetyGuard::load_or_create_config() {
    int fd = open(kConfigPath, O_RDONLY);
    if (fd >= 0) {
        std::string content;
        char buf[1024];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            content.append(buf, static_cast<size_t>(n));
        }
        close(fd);

        JsonVal root;
        if (parse_json(content, root) && root.type == JsonVal::Object) {
            cfg_.unsafe_mode = root.boolean("unsafe_mode", false);
            cfg_.http_port = static_cast<uint16_t>(root.i64("http_port", 9500));
            cfg_.bin_port = static_cast<uint16_t>(root.i64("bin_port", 9501));
            cfg_.auto_save_backup = root.boolean("auto_save_backup", true);
            cfg_.backup_root = root.str("backup_root");
            VfsSaveManager::set_backup_root(cfg_.backup_root);
            cfg_.auto_load_patches = root.boolean("auto_load_patches", false);
            cfg_.auto_load_plugins = root.boolean("auto_load_plugins", false);
            cfg_.default_user_id = static_cast<int32_t>(root.i64("default_user_id", -1));
            cfg_.api_key = root.str("api_key");
            cfg_.auth_secret = root.str("auth_secret");
            if (!cfg_.auth_secret.empty() && !is_auth_secret(cfg_.auth_secret)) {
                LogHub::instance().push("safety", "WARN", "config.json auth_secret ignored: it must be 32..128 hex characters");
                cfg_.auth_secret.clear();
            }
            cfg_.require_challenge = root.boolean("require_challenge", false) && !cfg_.auth_secret.empty();
            cfg_.ftp_require_challenge = root.boolean("ftp_require_challenge", false) && !cfg_.auth_secret.empty();
            cfg_.vfs_apply = root.boolean("vfs_apply", PS5_MOD_ENV_OPTIN_DEFAULT);
            cfg_.plugin_hooks = root.boolean("plugin_hooks", PS5_MOD_ENV_OPTIN_DEFAULT);
            if (!is_pin(cfg_.api_key)) {
                cfg_.api_key = generate_api_key();
                save_config();
            }
            LogHub::instance().push("daemon", "INFO", "Loaded config from /data/ps5_mod_env/config.json");
            return true;
        }
    }

    cfg_.unsafe_mode = false;
    cfg_.http_port = 9500;
    cfg_.bin_port = 9501;
    cfg_.auto_save_backup = true;
    cfg_.api_key = generate_api_key();
    save_config();
    LogHub::instance().push("daemon", "INFO", "Created /data/ps5_mod_env/config.json (new PIN generated)");
    return true;
}

// Plain copy of the PIN on the console, for when the startup notification was missed
void SafetyGuard::write_pin_log() const {
    const std::string body = "PIN=" + cfg_.api_key + "\n";
    int fd = open(kPinLogPath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    if (write(fd, body.data(), body.size()) == static_cast<ssize_t>(body.size())) fsync(fd);
    close(fd);
}

bool SafetyGuard::save_config() const {
    std::string body = "{\n"
        "  \"unsafe_mode\": " + std::string(cfg_.unsafe_mode ? "true" : "false") + ",\n"
        "  \"http_port\": " + std::to_string(cfg_.http_port) + ",\n"
        "  \"bin_port\": " + std::to_string(cfg_.bin_port) + ",\n"
        "  \"auto_save_backup\": " + std::string(cfg_.auto_save_backup ? "true" : "false") + ",\n"
        + (cfg_.backup_root.empty() ? std::string() : "  \"backup_root\": \"" + cfg_.backup_root + "\",\n") +
        "  \"auto_load_patches\": " + std::string(cfg_.auto_load_patches ? "true" : "false") + ",\n"
        "  \"auto_load_plugins\": " + std::string(cfg_.auto_load_plugins ? "true" : "false") + ",\n"
        "  \"default_user_id\": " + std::to_string(cfg_.default_user_id) + ",\n"
        + (cfg_.auth_secret.empty() ? std::string() : "  \"auth_secret\": \"" + cfg_.auth_secret + "\",\n") +
        "  \"require_challenge\": " + std::string(cfg_.require_challenge ? "true" : "false") + ",\n"
        "  \"ftp_require_challenge\": " + std::string(cfg_.ftp_require_challenge ? "true" : "false") + ",\n"
        "  \"vfs_apply\": " + std::string(cfg_.vfs_apply ? "true" : "false") + ",\n"
        "  \"plugin_hooks\": " + std::string(cfg_.plugin_hooks ? "true" : "false") + ",\n"
        "  \"api_key\": \"" + cfg_.api_key + "\"\n"
        "}\n";
    // A new file, then rename: this also runs while a game is crashing. A console that goes down in the middle of a write
    // in place would leave half a file, and the next start would make a new PIN and forget every setting.
    const std::string tmp = std::string(kConfigPath) + ".new";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    const bool written = write(fd, body.data(), body.size()) == static_cast<ssize_t>(body.size()) && fsync(fd) == 0;
    const bool closed = close(fd) == 0;
    if (written && closed && rename(tmp.c_str(), kConfigPath) == 0) return true;
    unlink(tmp.c_str());
    return false;
}

bool SafetyGuard::set_unsafe_mode(bool enabled) {
    MutexGuard g(&mu_);
    cfg_.unsafe_mode = enabled;
    return save_config();
}

bool SafetyGuard::disable_autoload_flags() {
    MutexGuard g(&mu_);
    if (!cfg_.auto_load_patches && !cfg_.auto_load_plugins) return true;   // nothing to write
    cfg_.auto_load_patches = false;
    cfg_.auto_load_plugins = false;
    return save_config();
}

bool SafetyGuard::canonicalize_path(const std::string& raw, std::string& out) const {
    return path_policy::canonicalize(raw, out);
}

// realpath() of the deepest existing ancestor plus the not-yet-existing remainder.
bool resolve_real_path(const std::string& p, std::string& out) {
    std::string head = p, tail;
    for (int guard = 0; guard < 64; ++guard) {
        char buf[4096];
        if (realpath(head.c_str(), buf)) { out = std::string(buf) + tail; return true; }
        size_t s = head.rfind('/');
        if (s == std::string::npos || head.size() <= 1) return false;
        tail = head.substr(s) + tail;
        head = s == 0 ? "/" : head.substr(0, s);
    }
    return false;
}

bool SafetyGuard::is_write_path_allowed(const std::string& raw, std::string& canon_out,
                                        std::string& err_reason) const {
    return path_policy::write_allowed_real(raw, resolve_real_path, canon_out, err_reason);
}

bool SafetyGuard::is_read_path_allowed(const std::string& raw, std::string& canon_out,
                                       std::string& err_reason) const {
    return path_policy::read_allowed(raw, canon_out, err_reason);
}

bool SafetyGuard::is_game_process(const std::string& title_id) const {
    if (title_id.size() < 9) return false;
    return title_id.compare(0, 4, "PPSA") == 0 || title_id.compare(0, 4, "CUSA") == 0;
}

bool SafetyGuard::is_system_process(const std::string& comm, const std::string& title_id) const {
    static const char* kSysProcs[] = {
        "SceShellCore", "SceShellUI", "SceSysCore", "SceSysCore.elf",
        "SceRedisServer", "SceVdecProxy", "SceVencProxy", "SceGameLiveStreaming",
        "SceRemotePlay", "ScePartyDaemon", "SceCdlgApp", "SceLncService",
        "SceAvCapture", "SceBgft", "SceDownload", "SceSpZeroConf", "mini-syscore.elf"
    };
    for (const char* p : kSysProcs) {
        if (comm == p) return true;
    }
    if (title_id.compare(0, 4, "NPXS") == 0) return true;
    return false;
}

bool SafetyGuard::check_process_write_allowed(pid_t pid, const std::string& comm,
                                              const std::string& title_id,
                                              std::string& err_code,
                                              std::string& err_hint) const {
    MutexGuard g(&mu_);
    if (pid <= 1 || pid == getpid()) {
        err_code = "E_SYS_PROC_LOCKED";
        err_hint = "Cannot target kernel/init or self daemon PID";
        return false;
    }
    if (cfg_.unsafe_mode) {
        return true;
    }
    if (is_system_process(comm, title_id)) {
        err_code = "E_SYS_PROC_LOCKED";
        err_hint = "System daemon (" + comm + ") is locked; set unsafe_mode:true in /data/ps5_mod_env/config.json to override";
        return false;
    }
    if (!is_game_process(title_id)) {
        err_code = "E_SYS_PROC_LOCKED";
        err_hint = "Target process (comm=" + comm + ", title_id=" + title_id +
                   ") is not a PPSA*/CUSA* game process; set unsafe_mode:true to override";
        return false;
    }
    return true;
}

bool SafetyGuard::has_session_backup(const std::string& title_id) const {
    MutexGuard g(&mu_);
    return backups_.is_done(title_id);
}

static thread_local std::string tl_backup_warning;

std::string SafetyGuard::take_backup_warning() {
    std::string w;
    w.swap(tl_backup_warning);
    return w;
}

// Returns true when the title is covered by a backup (made now, earlier, or there is no save data).
// Returns false when it is NOT covered: the caller still proceeds (the backup is a safety net, not a gate),
// but a warning is stored for the API response and in the log.
bool SafetyGuard::ensure_first_write_backup(const std::string& title_id, std::string& backup_path_out) {
    tl_backup_warning.clear();
    if (title_id.empty() || !is_game_process(title_id)) return true;
    const int64_t now = static_cast<int64_t>(monotonic_seconds());
    {
        MutexGuard g(&mu_);
        if (!cfg_.auto_save_backup) return true;
        switch (backups_.next(title_id, now)) {
            case BackupAction::AlreadyDone:
                backup_path_out = std::string(kBackupRoot) + "/" + title_id;
                return true;
            case BackupAction::WaitRetry:
                tl_backup_warning = "The automatic save backup for " + title_id + " failed earlier (" +
                                    backups_.last_error(title_id) + "); retrying in " +
                                    std::to_string(backups_.retry_in(title_id, now)) +
                                    " s. This change is NOT covered by a fresh backup.";
                return false;
            case BackupAction::Attempt:
                break;
        }
    }

    std::string out_dir;
    std::string err;
    bool ok = VfsSaveManager::instance().backup_save(title_id, out_dir, err);
    BackupOutcome outcome = ok ? BackupOutcome::Ok
                               : (err.compare(0, strlen(kNoSaveFilesMsg), kNoSaveFilesMsg) == 0 ? BackupOutcome::NothingToBackup
                                                                                                 : BackupOutcome::Failed);
    {
        MutexGuard g(&mu_);
        backups_.record(title_id, outcome, now, err);
    }
    backup_path_out = out_dir;
    if (outcome == BackupOutcome::Ok) {
        LogHub::instance().push("safety", "INFO", "Auto first-write save backup created for " + title_id + " -> " + out_dir);
        return true;
    }
    if (outcome == BackupOutcome::NothingToBackup) {
        LogHub::instance().push("safety", "INFO", "No save data to back up for " + title_id);
        return true;
    }
    LogHub::instance().push("safety", "WARN", "Auto first-write save backup FAILED for " + title_id + ": " + err);
    tl_backup_warning = "The automatic save backup for " + title_id + " FAILED (" + err +
                        "). The change went ahead without a backup; back up your saves manually.";
    return false;
}

} // namespace ps5mod
