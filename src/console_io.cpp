#include "console_io.hpp"
#include "mem_engine.hpp"
#include "log_hub.hpp"
#include "safety.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <ps5/kernel.h>

extern "C" {
long sceKernelGetCpuFrequency(void);
int  sceKernelGetCpuTemperature(int* temp);
int  sceKernelGetSocSensorTemperature(int sensor, int* temp);
int  sceKernelLoadStartModule(const char* path, size_t args, const void* argp, uint32_t flags, void* opt, int* res);
int  sceKernelDlsym(int handle, const char* symbol, void** addrp);
}

struct ps5_lnc_launch_param {
    uint32_t size;
    int32_t  user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint64_t check_flag;
};

static int load_sys_mod(const char* path) {
    int res = 0;
    return sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, &res);
}

template <typename Fn>
static Fn resolve_mod_fn(int& handle_cache, const char* mod_path, const char* sym) {
    if (handle_cache <= 0) handle_cache = load_sys_mod(mod_path);
    if (handle_cache <= 0) return nullptr;
    void* fn = nullptr;
    if (sceKernelDlsym(handle_cache, sym, &fn) != 0 || !fn) return nullptr;
    return reinterpret_cast<Fn>(fn);
}

namespace ps5mod {

ConsoleIO& ConsoleIO::instance() {
    static ConsoleIO inst;
    return inst;
}

static void klog_panic_trampoline(const std::string& line) {
    ConsoleIO::instance().on_fatal_klog_line(line);
}

void ConsoleIO::start() {
    if (running_.exchange(true)) return;
    mkdir("/data/ps5_mod_env", 0755);
    mkdir("/data/ps5_mod_env/crashes", 0755);
    LogHub::instance().set_klog_callback(klog_panic_trampoline);
    pthread_create(&watchdog_tid_, nullptr, watchdog_thread_fn, this);
}

void ConsoleIO::stop() {
    if (!running_.exchange(false)) return;
    LogHub::instance().set_klog_callback(nullptr);
    pthread_join(watchdog_tid_, nullptr);
}

bool ConsoleIO::crash_dir_ready() const {
    struct stat st{};
    return stat("/data/ps5_mod_env/crashes", &st) == 0 && S_ISDIR(st.st_mode);
}

static uint64_t extract_hex_field(const std::string& text, const char* key) {
    size_t pos = text.find(key);
    if (pos == std::string::npos) return 0;
    pos += strlen(key);
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '=' || text[pos] == ':')) ++pos;
    return strtoull(text.c_str() + pos, nullptr, 16);
}

void ConsoleIO::on_fatal_klog_line(const std::string& trigger_line) {
    uint64_t now_mono = monotonic_ms();
    {
        MutexGuard g(&mu_);
        // 3-second debounce so multi-line register dumps don't create duplicate files
        if (last_panic_flush_ms_ != 0 && now_mono - last_panic_flush_ms_ < 3000) {
            return;
        }
        last_panic_flush_ms_ = now_mono;
    }

    // Grab last 50 klog lines immediately
    auto recent = LogHub::instance().query(0, "klog", "", 50);

    // Gather faulting process / Title ID / fault RVA / register lines
    pid_t pid = -1;
    std::string proc_name = "unknown";
    std::string title_id = "SYSTEM";
    uint64_t img_base = 0;
    {
        MutexGuard g(&mu_);
        if (watched_pid_ > 0) {
            pid = watched_pid_;
            proc_name = watched_proc_.empty() ? "eboot.bin" : watched_proc_;
            title_id = watched_title_.empty() ? "UNKNOWN" : watched_title_;
            img_base = watched_base_;
        }
    }
    if (trigger_line.find("SceShellCore") != std::string::npos) {
        proc_name = "SceShellCore";
        title_id = "NPXS40001";
    }

    uint64_t fault_rip = extract_hex_field(trigger_line, "rip=");
    if (!fault_rip) fault_rip = extract_hex_field(trigger_line, "RIP=");
    std::string regs_summary;
    for (const auto& e : recent) {
        if (!fault_rip) {
            fault_rip = extract_hex_field(e.message, "rip=");
            if (!fault_rip) fault_rip = extract_hex_field(e.message, "RIP=");
        }
        if (e.message.find("rax=") != std::string::npos || e.message.find("RAX=") != std::string::npos ||
            e.message.find("rsp=") != std::string::npos || e.message.find("RSP=") != std::string::npos ||
            e.message.find("cr2=") != std::string::npos || e.message.find("CR2=") != std::string::npos) {
            if (!regs_summary.empty()) regs_summary += " | ";
            regs_summary += e.message;
        }
    }
    uint64_t fault_rva = (img_base && fault_rip >= img_base) ? (fault_rip - img_base) : 0;

    uint64_t ts = unix_ms();
    char fname[256];
    snprintf(fname, sizeof(fname), "/data/ps5_mod_env/crashes/crash_%llu_%s.json",
             static_cast<unsigned long long>(ts), title_id.c_str());

    std::string klog_arr = "[";
    for (size_t i = 0; i < recent.size(); ++i) {
        if (i) klog_arr += ",";
        klog_arr += json_str(recent[i].message);
    }
    klog_arr += "]";

    std::string report_json = "{\n"
        "  \"ts_ms\": " + std::to_string(ts) + ",\n"
        "  \"pid\": " + std::to_string(pid) + ",\n"
        "  \"proc_name\": " + json_str(proc_name) + ",\n"
        "  \"title_id\": " + json_str(title_id) + ",\n"
        "  \"fault_rip\": " + json_str(hex_u64(fault_rip)) + ",\n"
        "  \"fault_rva\": " + json_str(hex_u64(fault_rva)) + ",\n"
        "  \"registers\": " + json_str(regs_summary) + ",\n"
        "  \"trigger_line\": " + json_str(trigger_line) + ",\n"
        "  \"klog_tail_50\": " + klog_arr + "\n"
        "}\n";

    // Flush & fsync immediately before any hang or reboot
    mkdir("/data/ps5_mod_env/crashes", 0755);
    int fd = open(fname, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, report_json.data(), report_json.size());
        fsync(fd);
        close(fd);
    }

    // Automatically disable pending auto-load patch/plugin flags in config.json
    SafetyGuard::instance().disable_autoload_flags();

    {
        MutexGuard g(&mu_);
        last_crash_.has_crash = true;
        last_crash_.ts_ms = ts;
        last_crash_.pid = pid;
        last_crash_.proc_name = proc_name;
        last_crash_.title_id = title_id;
        last_crash_.fault_rip = fault_rip;
        last_crash_.fault_rva = fault_rva;
        last_crash_.registers = regs_summary;
        last_crash_.klog_excerpt = trigger_line;
        last_crash_.report_path = fname;
    }

    LogHub::instance().push("watchdog", "ERROR",
        "PANIC-WATCH flushed " + std::string(fname) + " RVA=" + hex_u64(fault_rva) + " (autoload disabled)");
    notify_toast("ps5_mod_env FAULT [" + title_id + "] RVA=" + hex_u64(fault_rva) + " - autoload disabled");
}

void* ConsoleIO::watchdog_thread_fn(void* arg) {
    static_cast<ConsoleIO*>(arg)->watchdog_loop();
    return nullptr;
}

void ConsoleIO::watchdog_loop() {
    while (running_.load()) {
        ProcInfo game;
        bool has_game = MemEngine::instance().get_active_game(game);
        if (has_game) {
            MutexGuard g(&mu_);
            watched_pid_ = game.pid;
            watched_proc_ = game.comm;
            watched_title_ = game.title_id;
            watched_base_ = game.image_base;
        } else if (watched_pid_ > 0) {
            // Previously active game exited — scan klog for crash/fault RVA
            auto logs = LogHub::instance().query(last_klog_id_, "klog", "(SIGSEGV|SIGBUS|SIGILL|fault|panic|rip=)", 20);
            if (!logs.empty()) {
                on_fatal_klog_line(logs.back().message);
            }
            watched_pid_ = -1;
        }
        last_klog_id_ = LogHub::instance().latest_id();
        usleep(500000);
    }
}

CrashReport ConsoleIO::last_crash() const {
    MutexGuard g(&mu_);
    return last_crash_;
}

static int g_sys_svc_h = -1;
static int g_app_inst_h = -1;
static const char* kSysSvcSprx  = "/system/common/lib/libSceSystemService.sprx";
static const char* kAppInstSprx = "/system/common/lib/libSceAppInstUtil.sprx";

bool ConsoleIO::kill_game(pid_t pid, std::string& err) {
    uint32_t app_id = 0;
    if (pid <= 0) {
        ProcInfo g;
        if (!MemEngine::instance().get_active_game(g)) {
            err = "No active game process to kill";
            return false;
        }
        pid = g.pid;
        app_id = g.app_id;
    } else {
        ProcInfo pi;
        if (MemEngine::instance().get_process_info(pid, pi)) app_id = pi.app_id;
    }
    if (app_id != 0) {
        auto p_init = resolve_mod_fn<int (*)()>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilInitialize");
        auto p_kill = resolve_mod_fn<int (*)(uint32_t)>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilKillApp");
        if (p_init) p_init();
        if (p_kill && p_kill(app_id) == 0) {
            LogHub::instance().push("daemon", "WARN", "Killed app_id=" + std::to_string(app_id) + " via sceLncUtilKillApp");
            return true;
        }
    }
    if (kill(pid, SIGKILL) != 0) {
        err = "Failed to kill PID " + std::to_string(pid);
        return false;
    }
    LogHub::instance().push("daemon", "WARN", "Killed game PID " + std::to_string(pid));
    return true;
}

bool ConsoleIO::launch_game(const std::string& title_id, std::string& err) {
    if (title_id.empty()) {
        err = "title_id required";
        return false;
    }
    auto p_init = resolve_mod_fn<int (*)()>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilInitialize");
    auto p_launch = resolve_mod_fn<int (*)(const char*, const char*[], ps5_lnc_launch_param*)>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilLaunchApp");
    if (!p_launch) {
        err = "libSceSystemService.sprx / sceLncUtilLaunchApp unavailable";
        return false;
    }
    if (p_init) p_init();
    ps5_lnc_launch_param param{};
    param.size = sizeof(param);
    param.user_id = SafetyGuard::instance().config().default_user_id;
    int rc = p_launch(title_id.c_str(), nullptr, &param);
    if (rc < 0) {
        err = "sceLncUtilLaunchApp failed rc=" + hex_u64(static_cast<uint32_t>(rc));
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Launched " + title_id + " (app_id=" + std::to_string(rc) + ")");
    notify_toast("ps5_mod_env: Launched " + title_id);
    return true;
}

bool ConsoleIO::suspend_game(pid_t pid, std::string& err) {
    ProcInfo pi;
    bool ok = (pid > 0) ? MemEngine::instance().get_process_info(pid, pi)
                        : MemEngine::instance().get_active_game(pi);
    if (!ok || pi.app_id == 0) { err = "No active app_id to suspend"; return false; }
    auto p_init = resolve_mod_fn<int (*)()>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilInitialize");
    auto p_susp = resolve_mod_fn<int (*)(uint32_t, uint32_t)>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilSuspendApp");
    if (!p_susp) { err = "sceLncUtilSuspendApp unavailable"; return false; }
    if (p_init) p_init();
    int rc = p_susp(pi.app_id, 0);
    if (rc != 0) { err = "sceLncUtilSuspendApp failed rc=" + hex_u64(static_cast<uint32_t>(rc)); return false; }
    return true;
}

bool ConsoleIO::resume_game(pid_t pid, std::string& err) {
    ProcInfo pi;
    bool ok = (pid > 0) ? MemEngine::instance().get_process_info(pid, pi)
                        : MemEngine::instance().get_active_game(pi);
    if (!ok || pi.app_id == 0) { err = "No active app_id to resume"; return false; }
    auto p_init = resolve_mod_fn<int (*)()>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilInitialize");
    auto p_res = resolve_mod_fn<int (*)(uint32_t, uint32_t)>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilResumeApp");
    if (!p_res) { err = "sceLncUtilResumeApp unavailable"; return false; }
    if (p_init) p_init();
    int rc = p_res(pi.app_id, 0);
    if (rc != 0) { err = "sceLncUtilResumeApp failed rc=" + hex_u64(static_cast<uint32_t>(rc)); return false; }
    return true;
}

bool ConsoleIO::restart_game(std::string& err) {
    ProcInfo g;
    if (!MemEngine::instance().get_active_game(g)) {
        err = "No active game to restart";
        return false;
    }
    std::string tid = g.title_id;
    if (!kill_game(g.pid, err)) return false;
    usleep(800000);
    return launch_game(tid, err);
}

bool ConsoleIO::reboot_console(std::string& err) {
    LogHub::instance().push("daemon", "WARN", "Console reboot requested via API");
    notify_toast("ps5_mod_env: Rebooting console...");
    usleep(300000);
    if (reboot(RB_AUTOBOOT) != 0) {
        err = "reboot() syscall failed";
        return false;
    }
    return true;
}

bool ConsoleIO::shutdown_console(std::string& err) {
    LogHub::instance().push("daemon", "WARN", "Console shutdown requested via API");
    notify_toast("ps5_mod_env: Powering off console...");
    usleep(300000);
    if (reboot(RB_POWEROFF) != 0) {
        err = "reboot(RB_POWEROFF) syscall failed";
        return false;
    }
    return true;
}

std::string ConsoleIO::list_installed_apps_json() const {
    DIR* d = opendir("/user/appmeta");
    if (!d) return "[]";
    std::string arr = "[";
    bool first = true;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string tid = ent->d_name;
        if (tid == "." || tid == "..") continue;
        if (tid.compare(0, 4, "PPSA") != 0 && tid.compare(0, 4, "CUSA") != 0 && tid.compare(0, 4, "FAKE") != 0) {
            continue;
        }
        std::string title_name = tid;
        std::string ver;
        std::string ppath = "/user/appmeta/" + tid + "/param.json";
        int fd = open(ppath.c_str(), O_RDONLY);
        if (fd >= 0) {
            std::string content;
            char buf[2048];
            ssize_t n;
            while ((n = read(fd, buf, sizeof(buf))) > 0 && content.size() < 65536) {
                content.append(buf, static_cast<size_t>(n));
            }
            close(fd);
            JsonVal root;
            if (parse_json(content, root) && root.type == JsonVal::Object) {
                ver = root.str("contentVersion", root.str("masterVersion", ""));
                if (const JsonVal* lp = root.get("localizedParameters"); lp && lp->type == JsonVal::Object) {
                    if (const JsonVal* en = lp->get("en-US"); en && en->type == JsonVal::Object) {
                        std::string tn = en->str("titleName", "");
                        if (!tn.empty()) title_name = tn;
                    }
                }
            }
        }
        if (!first) arr += ",";
        first = false;
        arr += "{\"title_id\":" + json_str(tid) +
               ",\"name\":" + json_str(title_name) +
               ",\"ver\":" + json_str(ver) + "}";
    }
    closedir(d);
    arr += "]";
    return arr;
}

bool ConsoleIO::install_pkg(const std::string& pkg_path, std::string& err) {
    std::string canon, reason;
    if (!SafetyGuard::instance().is_read_path_allowed(pkg_path, canon, reason)) {
        err = reason;
        return false;
    }
    struct stat st{};
    if (stat(canon.c_str(), &st) != 0) {
        err = "PKG file not found: " + canon;
        return false;
    }
    auto p_init = resolve_mod_fn<int (*)()>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilInitialize");
    auto p_pkg  = resolve_mod_fn<int (*)(const char*, void*)>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilAppInstallPkg");
    if (!p_pkg) { err = "libSceAppInstUtil.sprx / sceAppInstUtilAppInstallPkg unavailable"; return false; }
    if (p_init) {
        int init_rc = p_init();
        if (init_rc != 0 && init_rc != static_cast<int>(0x80940001)) {
            err = "sceAppInstUtilInitialize failed rc=" + hex_u64(static_cast<uint32_t>(init_rc));
            return false;
        }
    }
    int rc = p_pkg(canon.c_str(), nullptr);
    if (rc != 0) {
        err = "sceAppInstUtilAppInstallPkg failed rc=" + hex_u64(static_cast<uint32_t>(rc));
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Installed PKG: " + canon);
    notify_toast("ps5_mod_env: PKG install started");
    return true;
}

bool ConsoleIO::install_title_dir(const std::string& title_id, const std::string& base_dir, std::string& err) {
    if (title_id.empty()) { err = "title_id required"; return false; }
    std::string dir = base_dir.empty() ? "/user/app/" : base_dir;
    auto p_init = resolve_mod_fn<int (*)()>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilInitialize");
    auto p_dir  = resolve_mod_fn<int (*)(const char*, const char*, void*)>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilAppInstallTitleDir");
    if (!p_dir) { err = "libSceAppInstUtil.sprx / sceAppInstUtilAppInstallTitleDir unavailable"; return false; }
    if (p_init) p_init();
    int rc = p_dir(title_id.c_str(), dir.c_str(), nullptr);
    if (rc != 0) {
        err = "sceAppInstUtilAppInstallTitleDir failed rc=" + hex_u64(static_cast<uint32_t>(rc));
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Installed TitleDir: " + title_id + " from " + dir);
    return true;
}

bool ConsoleIO::inject_pad(const PadState& st, int32_t user_id, std::string& err) {
    {
        MutexGuard g(&mu_);
        pad_state_ = st;
        if (recording_) {
            uint64_t now = monotonic_ms();
            PadMacroEvent ev;
            ev.delay_ms = (record_last_ms_ > 0) ? (now - record_last_ms_) : 0;
            ev.state = st;
            record_last_ms_ = now;
            recorded_macro_.push_back(ev);
        }
    }
    // Persist virtual pad state to shared IPC file for hooked SPRX pad injector
    char buf[128];
    snprintf(buf, sizeof(buf), "%d %u %u %u %u %u %u %u %u\n",
             user_id, st.buttons, st.lx, st.ly, st.rx, st.ry, st.l2, st.r2, st.hold_ms);
    int fd = open("/data/ps5_mod_env/vpad_state.ipc", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, buf, strlen(buf));
        close(fd);
    }
    return true;
}

bool ConsoleIO::start_pad_record() {
    MutexGuard g(&mu_);
    recording_ = true;
    record_last_ms_ = monotonic_ms();
    recorded_macro_.clear();
    return true;
}

std::vector<PadMacroEvent> ConsoleIO::stop_pad_record() {
    MutexGuard g(&mu_);
    recording_ = false;
    return recorded_macro_;
}

bool ConsoleIO::replay_pad_macro(const std::vector<PadMacroEvent>& events, int32_t user_id, std::string& err) {
    for (const auto& ev : events) {
        if (ev.delay_ms > 0) {
            usleep(static_cast<useconds_t>(std::min<uint64_t>(ev.delay_ms, 10000) * 1000));
        }
        if (!inject_pad(ev.state, user_id, err)) return false;
    }
    return true;
}

PadState ConsoleIO::current_pad_state() const {
    MutexGuard g(&mu_);
    return pad_state_;
}

static void scan_capture_dir_recursive(const std::string& dir, int depth,
                                       time_t& best_mtime, std::string& best_path) {
    if (depth > 4) return;
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = dir + "/" + name;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_capture_dir_recursive(full, depth + 1, best_mtime, best_path);
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            if (name.find(".jxr") != std::string::npos ||
                name.find(".png") != std::string::npos ||
                name.find(".jpg") != std::string::npos ||
                name.find(".jpeg") != std::string::npos) {
                if (st.st_mtime >= best_mtime) {
                    best_mtime = st.st_mtime;
                    best_path = full;
                }
            }
        }
    }
    closedir(d);
}

bool ConsoleIO::find_latest_capture_file(std::string& path_out, time_t* mtime_out) {
    time_t best_mtime = 0;
    std::string best_path;
    // Scan SDR (fast PNG/JPG) and Photo (4K HDR JXR/PNG/JPG) recursively up to 4 levels
    scan_capture_dir_recursive("/user/av_contents/sdr", 0, best_mtime, best_path);
    scan_capture_dir_recursive("/user/av_contents/photo", 0, best_mtime, best_path);
    if (best_path.empty()) return false;
    path_out = best_path;
    if (mtime_out) *mtime_out = best_mtime;
    return true;
}

bool ConsoleIO::trigger_live_screenshot(std::string& detail_out) {
    // Dynamically load libSceScreenShot.sprx and invoke sceScreenShotCapture (zero user interaction)
    static int ss_handle = -1;
    static int (*p_capture)(void) = nullptr;
    static int (*p_capture_ex)(int) = nullptr;

    if (ss_handle < 0) {
        int res = 0;
        ss_handle = sceKernelLoadStartModule("/system/common/lib/libSceScreenShot.sprx", 0, nullptr, 0, nullptr, &res);
        if (ss_handle > 0) {
            void* fn = nullptr;
            if (sceKernelDlsym(ss_handle, "sceScreenShotCapture", &fn) == 0 && fn) {
                p_capture = reinterpret_cast<int (*)()>(fn);
            }
            void* fn2 = nullptr;
            if (sceKernelDlsym(ss_handle, "sceScreenShotEnable", &fn2) == 0 && fn2) {
                reinterpret_cast<int (*)()>(fn2)();
            }
            void* fn3 = nullptr;
            if (sceKernelDlsym(ss_handle, "sceScreenShotCaptureEx", &fn3) == 0 && fn3) {
                p_capture_ex = reinterpret_cast<int (*)(int)>(fn3);
            }
        }
    }

    if (p_capture) {
        int rc = p_capture();
        detail_out = "sceScreenShotCapture rc=" + std::to_string(rc);
        return rc == 0;
    }
    if (p_capture_ex) {
        int rc = p_capture_ex(0);
        detail_out = "sceScreenShotCaptureEx rc=" + std::to_string(rc);
        return rc == 0;
    }
    detail_out = "libSceScreenShot.sprx unavailable (falling back to latest av_contents capture)";
    return false;
}

bool ConsoleIO::capture_screen(bool hash_only, int crop_x, int crop_y, int crop_w, int crop_h,
                               CaptureResult& out, std::string& err, bool trigger_new) {
    std::string prev_path;
    time_t prev_mtime = 0;
    find_latest_capture_file(prev_path, &prev_mtime);

    if (trigger_new) {
        std::string trig_detail;
        bool triggered = trigger_live_screenshot(trig_detail);
        if (triggered) {
            // Wait up to 2500ms for new file to appear & stabilize on disk
            uint64_t deadline = monotonic_ms() + 2500;
            while (monotonic_ms() < deadline) {
                std::string cur_path;
                time_t cur_mtime = 0;
                if (find_latest_capture_file(cur_path, &cur_mtime) &&
                    (cur_path != prev_path || cur_mtime > prev_mtime)) {
                    // Brief stability wait so writer finishes flushing
                    usleep(80000);
                    break;
                }
                usleep(50000);
            }
        }
    }

    std::string path;
    if (!find_latest_capture_file(path)) {
        std::string marker = "NO_CAPTURE";
        out.format = "none";
        out.path = "";
        out.frame_hash = fnv1a_64(reinterpret_cast<const uint8_t*>(marker.data()), marker.size());
        {
            MutexGuard g(&mu_);
            last_frame_hash_ = out.frame_hash;
        }
        err = "No screenshot found under /user/av_contents/photo or /user/av_contents/sdr";
        return false;
    }

    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        err = "Failed to open capture file: " + path;
        return false;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 32 * 1024 * 1024) {
        close(fd);
        err = "Invalid capture file size";
        return false;
    }

    std::vector<uint8_t> data(static_cast<size_t>(st.st_size));
    size_t total = 0;
    while (total < data.size()) {
        ssize_t n = read(fd, data.data() + total, data.size() - total);
        if (n <= 0) break;
        total += static_cast<size_t>(n);
    }
    close(fd);
    data.resize(total);

    out.path = path;
    if (path.find(".jxr") != std::string::npos) out.format = "jxr";
    else if (path.find(".png") != std::string::npos) out.format = "png";
    else out.format = "jpg";

    out.frame_hash = fnv1a_64(data.data(), data.size());
    {
        MutexGuard g(&mu_);
        last_frame_hash_ = out.frame_hash;
    }
    if (!hash_only) {
        out.bytes = std::move(data);
    }
    return true;
}

uint64_t ConsoleIO::last_frame_hash() const {
    MutexGuard g(&mu_);
    return last_frame_hash_;
}

TelemetrySnapshot ConsoleIO::get_telemetry() const {
    TelemetrySnapshot t;
    t.fw_version = kernel_get_fw_version();
    sceKernelGetSocSensorTemperature(0, &t.soc_temp_c);
    sceKernelGetCpuTemperature(&t.cpu_temp_c);
    long freq = sceKernelGetCpuFrequency();
    t.cpu_freq_mhz = (freq > 0) ? static_cast<uint64_t>(freq / 1000000L) : 0;

    ProcInfo g;
    if (MemEngine::instance().get_active_game(g)) {
        t.game_rss_bytes = g.rss_bytes;
        t.game_vsize_bytes = g.vsize_bytes;
        t.est_fps = 60.0;
        t.frame_time_ms = 16.67;
    }
    return t;
}

bool ConsoleIO::set_overlay(bool enabled, const std::string& text, int x, int y) {
    {
        MutexGuard g(&mu_);
        overlay_enabled_ = enabled;
        overlay_text_ = text;
        overlay_x_ = x;
        overlay_y_ = y;
    }
    // Persist overlay config to /data/ps5_mod_env/overlay.json for companion HUD SPRX
    std::string j = get_overlay_json();
    int fd = open("/data/ps5_mod_env/overlay.json", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, j.data(), j.size());
        close(fd);
    }
    if (enabled && !text.empty()) {
        notify_toast(text);
    }
    return true;
}

std::string ConsoleIO::get_overlay_json() const {
    MutexGuard g(&mu_);
    return "{\"enabled\":" + std::string(overlay_enabled_ ? "true" : "false") +
           ",\"text\":" + json_str(overlay_text_) +
           ",\"x\":" + std::to_string(overlay_x_) +
           ",\"y\":" + std::to_string(overlay_y_) + "}";
}

static bool tcp_port_open(uint16_t port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    struct timeval tv{0, 100000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool open = (connect(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    close(s);
    return open;
}

std::string ConsoleIO::detect_services_json() const {
    bool klogsrv = tcp_port_open(3232);
    bool ps5dbg  = tcp_port_open(744);
    bool ftpsrv  = tcp_port_open(1337) || tcp_port_open(2121);
    bool patchsys = tcp_port_open(23900);
    bool elfldr  = tcp_port_open(9021);
    return "{"
           "\"elfldr_9021\":" + std::string(elfldr ? "true" : "false") + ","
           "\"klogsrv_3232\":" + std::string(klogsrv ? "true" : "false") + ","
           "\"ps5debug_744\":" + std::string(ps5dbg ? "true" : "false") + ","
           "\"ftpsrv_1337_2121\":" + std::string(ftpsrv ? "true" : "false") + ","
           "\"ps_patch_system_23900\":" + std::string(patchsys ? "true" : "false") +
           "}";
}

} // namespace ps5mod
