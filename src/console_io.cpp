#include "console_io.hpp"
#include "mem_engine.hpp"
#include "log_hub.hpp"
#include "safety.hpp"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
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

int32_t scePadInit(void);
int32_t scePadSetProcessPrivilege(int32_t privilege);
int32_t scePadVirtualDeviceAddDevice(void* param, int32_t device_type);
int32_t scePadVirtualDeviceInsertData(int32_t handle, const void* data);
int32_t scePadVirtualDeviceDeleteDevice(int32_t handle);
int     sceUserServiceInitialize(void* param);
int     sceUserServiceGetForegroundUser(int* user_id);
int     sceUserServiceGetInitialUser(int* user_id);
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
    close_virtual_pad();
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

// Real PS5 Virtual DualSense (libSceMbus + libScePad, 120-byte report @ 125Hz)
struct Ps5PadTouch {
    uint16_t x;
    uint16_t y;
    uint8_t  id;
    uint8_t  reserved[3];
};

struct Ps5PadData {
    uint32_t    buttons;
    uint8_t     lx, ly, rx, ry;
    uint8_t     l2, r2;
    uint8_t     reserved0[2];
    float       orientation[4];
    float       acceleration[3];
    float       angular_velocity[3];
    uint8_t     touch_count;
    uint8_t     reserved1[7];
    Ps5PadTouch touch[2];
    uint8_t     connected;
    uint8_t     reserved2[3];
    uint64_t    timestamp;
    uint8_t     extension[16];
    uint8_t     connected_count;
    uint8_t     reserved3[15];
};
static_assert(sizeof(Ps5PadData) == 120, "PS5 pad_data must be exactly 120 bytes");

struct Ps5AddDeviceParam {
    int32_t size;
    int32_t user_id;
    int32_t unknown[6];
};

static pthread_mutex_t g_vpad_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_vpad_libs_loaded = false;
static bool g_vpad_open = false;
static bool g_vpad_thread_started = false;
static pthread_t g_vpad_tid{};
static int32_t g_vpad_handle = -1;
static uint64_t g_vpad_device_id = 0;
static int32_t g_vpad_user_id = -1;
static int32_t g_vpad_last_rc = 0;
static std::string g_vpad_mode = "uninitialized";
static Ps5PadData g_vpad_state{};
static int32_t (*g_mbus_bind)(uint64_t, int32_t) = nullptr;
static int32_t (*g_mbus_disconnect)(uint64_t) = nullptr;
static int32_t (*g_content_delete_by_path)(const char*) = nullptr;

static uint64_t monotonic_us_now() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000ULL;
}

static void pad_set_neutral(Ps5PadData* d) {
    memset(d, 0, sizeof(*d));
    d->lx = d->ly = d->rx = d->ry = 128;
    d->orientation[3] = 1.0f;
    d->acceleration[1] = 1.0f;
    d->connected = 1;
    d->connected_count = 1;
}

static int32_t pad_insert_stamped(int32_t handle, const Ps5PadData* d) {
    Ps5PadData s = *d;
    s.timestamp = monotonic_us_now();
    return scePadVirtualDeviceInsertData(handle, &s);
}

static void* vpad_insert_loop(void*) {
    while (true) {
        pthread_mutex_lock(&g_vpad_mu);
        if (g_vpad_open && g_vpad_handle >= 0) {
            g_vpad_last_rc = pad_insert_stamped(g_vpad_handle, &g_vpad_state);
        }
        pthread_mutex_unlock(&g_vpad_mu);
        usleep(8000); // 125Hz report rate
    }
    return nullptr;
}

static uint64_t parse_klog_device_added(const char* line) {
    if (!strstr(line, "DEVICE_ADDED")) return 0;
    const char* st = strstr(line, "subType");
    if (!st) st = strstr(line, "deviceType");
    if (st) {
        st += strcspn(st, ":=");
        if (strtoul(st + (*st != '\0'), nullptr, 0) != 22) return 0;
    }
    const char* id = strstr(line, "DeviceId");
    if (!id) id = strstr(line, "deviceId");
    if (!id) return 0;
    id += strcspn(id, ":=");
    return strtoull(id + (*id != '\0'), nullptr, 16);
}

static int open_klog_stream() {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s >= 0) {
        struct sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(3232);
        if (connect(s, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) == 0) return s;
        close(s);
    }
    return open("/dev/klog", O_RDONLY | O_NONBLOCK);
}

static ssize_t read_klog_chunk(int fd, char* buf, size_t sz, int wait_ms) {
    struct pollfd pfd{fd, POLLIN, 0};
    if (poll(&pfd, 1, wait_ms) <= 0) return 0;
    ssize_t n = read(fd, buf, sz);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    return n <= 0 ? -1 : n;
}

bool ConsoleIO::init_virtual_pad(std::string& detail_out) {
    if (g_vpad_open && g_vpad_handle >= 0) {
        detail_out = "already_open handle=" + std::to_string(g_vpad_handle);
        return true;
    }

    // Elevate credentials for libScePad / libSceMbus
    pid_t mypid = getpid();
    static const uint8_t kPrivCaps[16] = {
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
    };
    kernel_set_ucred_authid(mypid, 0x4800000000010003ULL);
    kernel_set_ucred_caps(mypid, kPrivCaps);

    if (!g_vpad_libs_loaded) {
        void* mbus = dlopen("/system/common/lib/libSceMbus.sprx", RTLD_NOW | RTLD_GLOBAL);
        if (!mbus) mbus = dlopen("libSceMbus.sprx", RTLD_NOW | RTLD_GLOBAL);
        if (mbus) {
            g_mbus_bind = reinterpret_cast<int32_t (*)(uint64_t, int32_t)>(dlsym(mbus, "sceMbusBindDeviceWithUserId"));
            g_mbus_disconnect = reinterpret_cast<int32_t (*)(uint64_t)>(dlsym(mbus, "sceMbusDisconnectDevice"));
        }
        sceUserServiceInitialize(nullptr);
        int32_t init_rc = scePadInit();
        int32_t priv_rc = scePadSetProcessPrivilege(1);
        g_vpad_last_rc = init_rc;
        if (init_rc != 0) {
            g_vpad_mode = "ipc_fallback";
            detail_out = "scePadInit failed rc=" + hex_u64(static_cast<uint32_t>(init_rc));
            return false;
        }
        (void)priv_rc;
        g_vpad_libs_loaded = true;
    }

    int uid = SafetyGuard::instance().config().default_user_id;
    if (uid <= 1) {
        if (sceUserServiceGetForegroundUser(&uid) != 0 || uid <= 1) {
            if (sceUserServiceGetInitialUser(&uid) != 0) uid = -1;
        }
    }

    // Preflight: ensure we have an active klog stream BEFORE calling AddDevice
    // so we NEVER leave an unbound controller stuck on the PS5 user-picker screen.
    uint64_t klog_before = LogHub::instance().latest_id();
    int kfd = -1;
    if (!LogHub::instance().klog_active()) {
        kfd = open_klog_stream();
        if (kfd < 0) {
            g_vpad_mode = "ipc_fallback";
            detail_out = "klog unavailable (/dev/klog busy and klogsrv:3232 closed) - skipped AddDevice to avoid user-picker hang";
            LogHub::instance().push("daemon", "WARN", "Virtual DualSense: " + detail_out);
            return false;
        }
        char drain[1024];
        while (read_klog_chunk(kfd, drain, sizeof(drain), 150) > 0) {}
    }

    Ps5AddDeviceParam param{};
    param.size = static_cast<int32_t>(sizeof(param));
    param.user_id = 1; // unassigned -> bind to foreground user via MBus
    int32_t added = scePadVirtualDeviceAddDevice(&param, 3);
    g_vpad_last_rc = added;

    uint64_t dev_id = 0;
    uint64_t deadline = monotonic_ms() + 2500;
    while (dev_id == 0 && monotonic_ms() < deadline) {
        // Check LogHub ring buffer first
        auto kentries = LogHub::instance().query(klog_before, "klog", "DEVICE_ADDED", 16);
        for (const auto& e : kentries) {
            dev_id = parse_klog_device_added(e.message.c_str());
            if (dev_id != 0) break;
        }
        if (dev_id != 0) break;
        if (kfd >= 0) {
            char line[1024];
            size_t used = 0;
            char chunk[512];
            ssize_t n = read_klog_chunk(kfd, chunk, sizeof(chunk), 100);
            for (ssize_t i = 0; i < n && dev_id == 0; ++i) {
                if (chunk[i] != '\n' && used + 1 < sizeof(line)) { line[used++] = chunk[i]; continue; }
                line[used] = '\0'; used = 0;
                dev_id = parse_klog_device_added(line);
            }
        } else {
            usleep(50000);
        }
    }
    if (kfd >= 0) close(kfd);

    if (dev_id != 0 && uid > 1 && g_mbus_bind) {
        g_mbus_bind(dev_id, uid);
    }

    // Probe candidate insert handles (added, param.unknown, device_id low/high, and small fallback indices)
    int32_t cands[42];
    int ncand = 0;
    if (added > 0) cands[ncand++] = added;
    for (int i = 0; i < 6; ++i) if (param.unknown[i] > 0) cands[ncand++] = param.unknown[i];
    if (dev_id != 0) {
        cands[ncand++] = static_cast<int32_t>(dev_id & 0xFFFFFFFFULL);
        if (dev_id >> 32) cands[ncand++] = static_cast<int32_t>(dev_id >> 32);
    } else {
        for (int32_t k = 1; k <= 32 && ncand < 42; ++k) cands[ncand++] = k;
    }

    Ps5PadData neutral;
    pad_set_neutral(&neutral);
    int32_t handle = -1;
    for (int i = 0; i < ncand; ++i) {
        int32_t r = pad_insert_stamped(cands[i], &neutral);
        if (r == 0) { handle = cands[i]; break; }
    }

    if (handle < 0) {
        g_vpad_mode = "ipc_fallback";
        char dbg[256];
        snprintf(dbg, sizeof(dbg),
                 "add=0x%08x uid=0x%08x klog_active=%d klog_n=%zu dev=0x%llx u=[%x,%x,%x,%x]",
                 static_cast<uint32_t>(added), static_cast<uint32_t>(uid),
                 LogHub::instance().klog_active() ? 1 : 0,
                 LogHub::instance().query(0, "klog", "", 50).size(),
                 static_cast<unsigned long long>(dev_id),
                 static_cast<uint32_t>(param.unknown[0]),
                 static_cast<uint32_t>(param.unknown[1]),
                 static_cast<uint32_t>(param.unknown[2]),
                 static_cast<uint32_t>(param.unknown[3]));
        detail_out = dbg;
        LogHub::instance().push("daemon", "WARN", "Virtual DualSense: " + detail_out);
        return false;
    }

    pthread_mutex_lock(&g_vpad_mu);
    pad_set_neutral(&g_vpad_state);
    g_vpad_handle = handle;
    g_vpad_device_id = dev_id;
    g_vpad_user_id = uid;
    g_vpad_open = true;
    g_vpad_mode = "os_virtual_pad";
    if (!g_vpad_thread_started) {
        g_vpad_thread_started = true;
        pthread_create(&g_vpad_tid, nullptr, vpad_insert_loop, nullptr);
        pthread_detach(g_vpad_tid);
    }
    pthread_mutex_unlock(&g_vpad_mu);

    detail_out = "os_virtual_pad handle=" + hex_u64(static_cast<uint32_t>(handle)) +
                 " dev=" + hex_u64(dev_id) + " user=" + hex_u64(static_cast<uint32_t>(uid));
    LogHub::instance().push("daemon", "INFO", "Virtual DualSense ACTIVE: " + detail_out);
    return true;
}

void ConsoleIO::close_virtual_pad() {
    pthread_mutex_lock(&g_vpad_mu);
    bool was = g_vpad_open;
    int32_t h = g_vpad_handle;
    g_vpad_open = false;
    g_vpad_handle = -1;
    g_vpad_mode = "closed";
    pthread_mutex_unlock(&g_vpad_mu);
    if (was && h >= 0) {
        Ps5PadData neutral;
        pad_set_neutral(&neutral);
        pad_insert_stamped(h, &neutral);
        scePadVirtualDeviceDeleteDevice(h);
    }
}

bool ConsoleIO::bind_virtual_pad(uint64_t device_id, int32_t user_id, std::string& detail_out) {
    if (!g_vpad_libs_loaded) {
        std::string tmp;
        init_virtual_pad(tmp);
    }
    if (user_id <= 1) {
        if (sceUserServiceGetForegroundUser(&user_id) != 0 || user_id <= 1) {
            sceUserServiceGetInitialUser(&user_id);
        }
    }
    if (!g_mbus_bind || device_id == 0) {
        detail_out = "mbus_bind unavailable or device_id=0";
        return false;
    }
    int32_t rc = g_mbus_bind(device_id, user_id);
    g_vpad_device_id = device_id;
    g_vpad_user_id = user_id;
    int32_t h = static_cast<int32_t>(device_id & 0xFFFFFFFFULL);
    Ps5PadData neutral;
    pad_set_neutral(&neutral);
    if (pad_insert_stamped(h, &neutral) == 0) {
        pthread_mutex_lock(&g_vpad_mu);
        pad_set_neutral(&g_vpad_state);
        g_vpad_handle = h;
        g_vpad_open = true;
        g_vpad_mode = "os_virtual_pad";
        if (!g_vpad_thread_started) {
            g_vpad_thread_started = true;
            pthread_create(&g_vpad_tid, nullptr, vpad_insert_loop, nullptr);
            pthread_detach(g_vpad_tid);
        }
        pthread_mutex_unlock(&g_vpad_mu);
    }
    detail_out = "bind_rc=" + hex_u64(static_cast<uint32_t>(rc)) + " handle=" + hex_u64(static_cast<uint32_t>(h));
    return rc == 0;
}

bool ConsoleIO::evict_pad_device(uint64_t device_id, std::string& detail_out) {
    if (!g_mbus_disconnect || device_id == 0) {
        detail_out = "mbus_disconnect unavailable or device_id=0";
        return false;
    }
    int32_t rc = g_mbus_disconnect(device_id);
    detail_out = "disconnect_rc=" + hex_u64(static_cast<uint32_t>(rc));
    return rc == 0;
}

bool ConsoleIO::send_local_payload(const std::string& payload_path, uint16_t port,
                                   uint16_t& used_port_out, std::string& err) {
    std::string canon, reason;
    if (!SafetyGuard::instance().is_read_path_allowed(payload_path, canon, reason)) {
        err = reason;
        return false;
    }
    int ffd = open(canon.c_str(), O_RDONLY);
    if (ffd < 0) { err = "Payload file not found: " + canon; return false; }
    struct stat st{};
    if (fstat(ffd, &st) != 0 || st.st_size <= 0 || st.st_size > 32 * 1024 * 1024) {
        close(ffd);
        err = "Invalid payload size";
        return false;
    }
    std::vector<uint8_t> data(static_cast<size_t>(st.st_size));
    size_t total = 0;
    while (total < data.size()) {
        ssize_t n = read(ffd, data.data() + total, data.size() - total);
        if (n <= 0) break;
        total += static_cast<size_t>(n);
    }
    close(ffd);
    data.resize(total);

    std::vector<uint16_t> ports;
    if (port > 0) ports.push_back(port);
    else ports = {9021, 9020, 9022, 9023};

    for (uint16_t p : ports) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) continue;
        struct timeval tv{3, 0};
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(p);
        if (connect(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
            size_t sent = 0;
            bool ok = true;
            while (sent < data.size()) {
                ssize_t w = send(s, data.data() + sent, data.size() - sent, 0);
                if (w <= 0) { ok = false; break; }
                sent += static_cast<size_t>(w);
            }
            close(s);
            if (ok) {
                used_port_out = p;
                LogHub::instance().push("daemon", "INFO", "Sent payload " + canon + " (" +
                                        std::to_string(data.size()) + "B) to 127.0.0.1:" + std::to_string(p));
                return true;
            }
        } else {
            close(s);
        }
    }
    err = "No payload loader listening on target port(s)";
    return false;
}

std::string ConsoleIO::get_storage_json() const {
    const char* mounts[] = {"/data", "/user", "/mnt/usb0"};
    std::string arr = "[";
    bool first = true;
    for (const char* m : mounts) {
        struct statvfs sv{};
        if (statvfs(m, &sv) != 0) continue;
        uint64_t total_mb = (static_cast<uint64_t>(sv.f_blocks) * sv.f_frsize) / (1024ULL * 1024ULL);
        uint64_t free_mb  = (static_cast<uint64_t>(sv.f_bavail) * sv.f_frsize) / (1024ULL * 1024ULL);
        if (!first) arr += ",";
        first = false;
        arr += "{\"mount\":" + json_str(m) +
               ",\"total_mb\":" + std::to_string(total_mb) +
               ",\"free_mb\":" + std::to_string(free_mb) + "}";
    }
    arr += "]";
    return "{\"storage\":" + arr + "}";
}

std::string ConsoleIO::vpad_status_json() const {
    return "{\"mode\":" + json_str(g_vpad_mode) +
           ",\"handle\":" + std::to_string(g_vpad_handle) +
           ",\"device_id\":" + json_str(hex_u64(g_vpad_device_id)) +
           ",\"user_id\":" + json_str(hex_u64(static_cast<uint32_t>(g_vpad_user_id))) +
           ",\"last_rc\":" + json_str(hex_u64(static_cast<uint32_t>(g_vpad_last_rc))) + "}";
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

    // Use OS-level Virtual DualSense ONLY if already opened & bound (never surprise-pop user picker)
    if (g_vpad_open && g_vpad_handle >= 0) {
        pthread_mutex_lock(&g_vpad_mu);
        pad_set_neutral(&g_vpad_state);
        g_vpad_state.buttons = st.buttons;
        g_vpad_state.lx = st.lx; g_vpad_state.ly = st.ly;
        g_vpad_state.rx = st.rx; g_vpad_state.ry = st.ry;
        g_vpad_state.l2 = ((st.buttons & 0x100u) && st.l2 == 0) ? 255 : st.l2;
        g_vpad_state.r2 = ((st.buttons & 0x200u) && st.r2 == 0) ? 255 : st.r2;
        pthread_mutex_unlock(&g_vpad_mu);

        if (st.buttons != 0 && st.hold_ms > 0) {
            usleep(static_cast<useconds_t>(std::min<uint32_t>(st.hold_ms, 3000) * 1000));
            pthread_mutex_lock(&g_vpad_mu);
            pad_set_neutral(&g_vpad_state);
            pthread_mutex_unlock(&g_vpad_mu);
        }
    }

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
    // Only hold Create button if OS Virtual DualSense is already open & bound (no surprise popups)
    if (g_vpad_open && g_vpad_handle >= 0) {
        PadState ps{};
        ps.buttons = 0x00000001u; // Create button
        ps.hold_ms = 1200;
        std::string perr;
        inject_pad(ps, g_vpad_user_id, perr);
        detail_out = "triggered via virtual Create button (1200ms)";
        return true;
    }
    detail_out = "returning latest capture (connect virtual pad first for live Create trigger)";
    return false;
}

static void delete_gallery_capture_cleanly(const std::string& path) {
    if (!g_content_delete_by_path) {
        void* cd = dlopen("/system/common/lib/libSceContentDelete.sprx", RTLD_NOW);
        if (cd) {
            auto init_fn = reinterpret_cast<int32_t (*)(void*)>(dlsym(cd, "sceContentDeleteInitialize"));
            if (init_fn) {
                uint64_t param[8]{};
                param[1] = 0x4000;
                init_fn(param);
            }
            g_content_delete_by_path = reinterpret_cast<int32_t (*)(const char*)>(dlsym(cd, "sceContentDeleteByPath"));
        }
    }
    if (g_content_delete_by_path) {
        g_content_delete_by_path(path.c_str());
    }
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
            // Wait up to 6000ms for new capture file to appear & stabilize on disk
            uint64_t deadline = monotonic_ms() + 6000;
            while (monotonic_ms() < deadline) {
                std::string cur_path;
                time_t cur_mtime = 0;
                if (find_latest_capture_file(cur_path, &cur_mtime) &&
                    (cur_path != prev_path || cur_mtime > prev_mtime)) {
                    usleep(120000);
                    break;
                }
                usleep(80000);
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
    // If we triggered a fresh capture, cleanly delete it from the PS5 gallery so it leaves zero clutter!
    if (trigger_new && path != prev_path) {
        delete_gallery_capture_cleanly(path);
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
