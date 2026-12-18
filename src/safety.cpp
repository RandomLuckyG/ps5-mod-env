#include "safety.hpp"
#include "log_hub.hpp"
#include "vfs_save.hpp"

#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>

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

// 5 wrong PINs lock all access for 60 s (at most ~7000 guesses a day)
bool SafetyGuard::check_api_key(const std::string& candidate) const {
    MutexGuard g(&mu_);
    if (candidate.empty()) return false;  // no attempt, not a guess
    const time_t now = monotonic_seconds();
    if (now < locked_until_) return false;
    const std::string& key = cfg_.api_key;
    if (key.empty()) return false;
    unsigned char diff = candidate.size() == key.size() ? 0 : 1;
    for (size_t i = 0; i < key.size() && i < candidate.size(); ++i) {
        diff |= static_cast<unsigned char>(key[i] ^ candidate[i]);
    }
    if (diff == 0) {
        failed_attempts_ = 0;
        return true;
    }
    if (++failed_attempts_ >= 5) {
        failed_attempts_ = 0;
        locked_until_ = now + 60;
        LogHub::instance().push("safety", "WARN", "5 wrong PINs: access locked for 60 s");
    }
    return false;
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
            cfg_.auto_load_patches = root.boolean("auto_load_patches", false);
            cfg_.auto_load_plugins = root.boolean("auto_load_plugins", false);
            cfg_.default_user_id = static_cast<int32_t>(root.i64("default_user_id", -1));
            cfg_.api_key = root.str("api_key");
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
        "  \"auto_load_patches\": " + std::string(cfg_.auto_load_patches ? "true" : "false") + ",\n"
        "  \"auto_load_plugins\": " + std::string(cfg_.auto_load_plugins ? "true" : "false") + ",\n"
        "  \"default_user_id\": " + std::to_string(cfg_.default_user_id) + ",\n"
        "  \"api_key\": \"" + cfg_.api_key + "\"\n"
        "}\n";
    int fd = open(kConfigPath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    ssize_t w = write(fd, body.data(), body.size());
    fsync(fd);
    close(fd);
    return w == static_cast<ssize_t>(body.size());
}

bool SafetyGuard::set_unsafe_mode(bool enabled) {
    MutexGuard g(&mu_);
    cfg_.unsafe_mode = enabled;
    return save_config();
}

bool SafetyGuard::disable_autoload_flags() {
    MutexGuard g(&mu_);
    cfg_.auto_load_patches = false;
    cfg_.auto_load_plugins = false;
    return save_config();
}

bool SafetyGuard::canonicalize_path(const std::string& raw, std::string& out) const {
    if (raw.empty() || raw[0] != '/') return false;
    // Reject embedded NUL or backslashes
    for (char c : raw) {
        if (c == '\0' || c == '\\') return false;
    }
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && raw[i] == '/') ++i;
        if (i >= raw.size()) break;
        size_t j = i;
        while (j < raw.size() && raw[j] != '/') ++j;
        std::string seg = raw.substr(i, j - i);
        if (seg == ".") {
            // skip
        } else if (seg == "..") {
            if (parts.empty()) return false; // traversal above root
            parts.pop_back();
        } else {
            parts.push_back(std::move(seg));
        }
        i = j;
    }
    out = "/";
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out.push_back('/');
        out += parts[k];
    }
    return true;
}

static bool has_prefix_dir(const std::string& canon, const char* dir) {
    size_t dlen = strlen(dir);
    if (canon.size() < dlen) return false;
    if (canon.compare(0, dlen, dir) != 0) return false;
    return canon.size() == dlen || canon[dlen] == '/';
}

bool SafetyGuard::is_write_path_allowed(const std::string& raw, std::string& canon_out,
                                        std::string& err_reason) const {
    if (!canonicalize_path(raw, canon_out)) {
        err_reason = "Invalid or non-absolute path";
        return false;
    }
    // Explicitly hard-block system partitions even if someone tries weird symlinks
    if (has_prefix_dir(canon_out, "/system") ||
        has_prefix_dir(canon_out, "/system_ex") ||
        has_prefix_dir(canon_out, "/preinst") ||
        has_prefix_dir(canon_out, "/preinst2") ||
        has_prefix_dir(canon_out, "/dev") ||
        has_prefix_dir(canon_out, "/update")) {
        err_reason = "System partition is hard-blocked against writes";
        return false;
    }
    // Strict whitelist: ONLY /data/ and /mnt/usb0/
    if (has_prefix_dir(canon_out, "/data") || has_prefix_dir(canon_out, "/mnt/usb0")) {
        return true;
    }
    err_reason = "Writes are strictly whitelisted to /data/ and /mnt/usb0/";
    return false;
}

bool SafetyGuard::is_read_path_allowed(const std::string& raw, std::string& canon_out,
                                       std::string& err_reason) const {
    if (!canonicalize_path(raw, canon_out)) {
        err_reason = "Invalid or non-absolute path";
        return false;
    }
    return true;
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
    return backed_up_titles_.find(title_id) != backed_up_titles_.end();
}

bool SafetyGuard::ensure_first_write_backup(const std::string& title_id, std::string& backup_path_out) {
    if (title_id.empty() || !is_game_process(title_id)) return true;
    {
        MutexGuard g(&mu_);
        if (!cfg_.auto_save_backup) return true;
        if (backed_up_titles_.find(title_id) != backed_up_titles_.end()) {
            backup_path_out = std::string(kBackupRoot) + "/" + title_id;
            return true;
        }
    }

    std::string out_dir;
    std::string err;
    bool ok = VfsSaveManager::instance().backup_save(title_id, out_dir, err);
    {
        MutexGuard g(&mu_);
        backed_up_titles_.insert(title_id);
    }
    backup_path_out = out_dir;
    if (ok) {
        LogHub::instance().push("safety", "INFO", "Auto first-write save backup created for " + title_id + " -> " + out_dir);
    } else {
        LogHub::instance().push("safety", "WARN", "Auto first-write save backup skipped/partial for " + title_id + ": " + err);
    }
    return true;
}

} // namespace ps5mod
