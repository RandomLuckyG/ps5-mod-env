#include "kmem_lock.hpp"
#include "console_io.hpp"
#include "crash_dump.hpp"
#include "crash_logs.hpp"
#include "pad_macro.hpp"
#include "vfs_apply.hpp"
#include "plugin_service.hpp"
#include "capture_policy.hpp"
#include "net_server.hpp"
#include "injector.hpp"
#include "mem_engine.hpp"
#include "param_sfo.hpp"
#include "firmware_check.hpp"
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

// System modules are loaded through the SDK's dlopen(): calling
// sceKernelLoadStartModule() from a payload fails for these libraries.
template <typename Fn>
static Fn resolve_mod_fn(void*& handle_cache, const char* mod_name, const char* sym) {
    if (!handle_cache) handle_cache = dlopen(mod_name, RTLD_LAZY);
    if (!handle_cache) return nullptr;
    return reinterpret_cast<Fn>(dlsym(handle_cache, sym));
}

namespace ps5mod {

ConsoleIO& ConsoleIO::instance() {
    static ConsoleIO inst;
    return inst;
}

static void klog_panic_trampoline(const std::string& line) {
    // "# signal: 4 (SIGILL)" / "# exception: 0x... (...)" are the first lines of a multi-line kernel crash dump:
    // the report must wait until the dump is complete (the watchdog does that); everything else is built at once.
    if (line.compare(0, 9, "# signal:") == 0 || line.compare(0, 12, "# exception:") == 0) {
        ConsoleIO::instance().note_kernel_dump(line);
        return;
    }
    ConsoleIO::instance().on_fatal_klog_line(line);
}

static void klog_pad_trampoline(const std::string& line) { ConsoleIO::instance().note_pad_line(line); }

void ConsoleIO::note_kernel_dump(const std::string& first_line) {
    MutexGuard g(&mu_);
    if (pending_dump_ms_ != 0) return;   // already waiting for this dump
    pending_dump_line_ = first_line;
    pending_dump_ms_ = monotonic_ms();
    pending_dump_last_id_ = 0;
    pending_dump_quiet_since_ms_ = 0;
}

void ConsoleIO::start() {
    if (running_.exchange(true)) return;
    mkdir("/data/ps5_mod_env", 0755);
    mkdir("/data/ps5_mod_env/crashes", 0755);
    LogHub::instance().set_klog_callback(klog_panic_trampoline);
    LogHub::instance().set_klog_line_callback(klog_pad_trampoline);
    create_thread(&watchdog_tid_, watchdog_thread_fn, this, kBackgroundStackBytes);
}

void ConsoleIO::stop() {
    if (!running_.exchange(false)) return;
    LogHub::instance().set_klog_callback(nullptr);
    LogHub::instance().set_klog_line_callback(nullptr);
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

    // The last 50 useful klog lines (without the memory statistics that fill the log)
    std::vector<std::string> recent;
    {
        for (const auto& e : LogHub::instance().query(0, "klog", "", 600))
            if (!crashdump::is_noise(e.message)) recent.push_back(e.message);
        if (recent.size() > 50) recent.erase(recent.begin(), recent.end() - 50);
    }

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
            fault_rip = extract_hex_field(e, "rip=");
            if (!fault_rip) fault_rip = extract_hex_field(e, "RIP=");
        }
        if (e.find("rax=") != std::string::npos || e.find("RAX=") != std::string::npos ||
            e.find("rsp=") != std::string::npos || e.find("RSP=") != std::string::npos ||
            e.find("cr2=") != std::string::npos || e.find("CR2=") != std::string::npos) {
            if (!regs_summary.empty()) regs_summary += " | ";
            regs_summary += e;
        }
    }
    // The kernel writes a full crash dump ("# A user thread receives a fatal signal ..." with rip, registers, backtrace
    // and the module list). The "rip=" search above never matched that format, so reports had no address.
    std::string signal_text, fault_module, dump_json;
    std::vector<std::string> before;
    uint64_t fault_addr = 0;
    {
        auto tail = LogHub::instance().query(0, "klog", "", 2500);
        std::vector<std::string> lines;
        lines.reserve(tail.size());
        for (const auto& e : tail) lines.push_back(e.message);
        crashdump::Dump d = crashdump::parse_last_dump(lines, pid > 0 ? static_cast<long>(pid) : 0);
        before = crashdump::lines_before(lines, trigger_line, d.found, 150);
        if (d.found) {
            if (d.rip()) fault_rip = d.rip();
            if (d.has_fault_addr) fault_addr = d.fault_addr;
            signal_text = d.signo ? ("signal " + std::to_string(d.signo) + " (" + d.signal_name + ")")
                                  : ("exception " + hex_u64(d.exception_code) + " (" + d.exception_name + ")");
            const uint64_t where = d.has_fault_addr ? d.fault_addr : d.rip();
            const crashdump::Module* mod = d.module_of(where);
            if (mod) {
                fault_module = mod->path;
                if (!img_base && mod->path.find("eboot.bin") != std::string::npos) img_base = mod->start;
            }
            regs_summary.clear();
            for (const auto& r : d.regs) {
                if (!regs_summary.empty()) regs_summary += " ";
                regs_summary += r.first + "=" + hex_u64(r.second);
            }
            std::string regs_obj = "{", bt = "[", mods = "[";
            for (size_t i = 0; i < d.regs.size(); ++i)
                regs_obj += (i ? "," : "") + json_str(d.regs[i].first) + ":" + json_str(hex_u64(d.regs[i].second));
            regs_obj += "}";
            for (size_t i = 0; i < d.backtrace.size(); ++i) bt += (i ? "," : "") + json_str(hex_u64(d.backtrace[i]));
            bt += "]";
            for (size_t i = 0; i < d.modules.size(); ++i)
                mods += (i ? "," : "") + std::string("{\"path\":") + json_str(d.modules[i].path) + ",\"start\":" +
                        json_str(hex_u64(d.modules[i].start)) + ",\"end\":" + json_str(hex_u64(d.modules[i].end)) +
                        ",\"execute_only\":" + (d.modules[i].execute_only ? "true" : "false") + "}";
            mods += "]";
            dump_json = ",\n  \"source\": \"kernel crash dump\",\n"
                        "  \"signal\": " + json_str(signal_text) + ",\n"
                        "  \"signo\": " + std::to_string(d.signo) + ",\n"
                        "  \"exception\": " + json_str(d.exception_name) + ",\n"
                        "  \"reason\": " + json_str(d.reason) + ",\n"
                        "  \"thread_name\": " + json_str(d.thread_name) + ",\n"
                        "  \"fault_addr\": " + json_str(hex_u64(fault_addr)) + ",\n"
                        "  \"fault_where\": " + json_str(d.fault_where) + ",\n"
                        "  \"fault_module\": " + json_str(fault_module) + ",\n"
                        "  \"registers_map\": " + regs_obj + ",\n"
                        "  \"backtrace\": " + bt + ",\n"
                        "  \"modules\": " + mods;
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
        klog_arr += json_str(recent[i]);
    }
    klog_arr += "]";
    std::string before_arr = "[";
    for (size_t i = 0; i < before.size(); ++i) before_arr += (i ? "," : "") + json_str(before[i]);
    before_arr += "]";
    const std::string saved_logs = pid > 0 ? CrashLogs::instance().save(title_id, pid, "crash") : "";

    std::string report_json = "{\n"
        "  \"ts_ms\": " + std::to_string(ts) + ",\n"
        "  \"pid\": " + std::to_string(pid) + ",\n"
        "  \"proc_name\": " + json_str(proc_name) + ",\n"
        "  \"title_id\": " + json_str(title_id) + ",\n"
        "  \"fault_rip\": " + json_str(hex_u64(fault_rip)) + ",\n"
        "  \"fault_rva\": " + json_str(hex_u64(fault_rva)) + ",\n"
        "  \"registers\": " + json_str(regs_summary) + ",\n"
        "  \"trigger_line\": " + json_str(trigger_line) + ",\n"
        "  \"saved_logs\": " + json_str(saved_logs) + ",\n"
        "  \"klog_before\": " + before_arr + ",\n"
        "  \"klog_tail_50\": " + klog_arr + dump_json + "\n"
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
        last_crash_.signal_text = signal_text;
        last_crash_.fault_addr = fault_addr;
        last_crash_.fault_module = fault_module;
        last_crash_.report_path = fname;
        last_crash_.saved_logs = saved_logs;
        if (!signal_text.empty() && pid > 0) run_.on_crash(pid);   // only a real kernel dump, not any line that says "fault"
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
        // Finish a pending kernel crash dump: build the report once the log has been quiet for 600 ms (at least 1 s
        // after the first line, at most 15 s).
        std::string dump_line;
        {
            MutexGuard g(&mu_);
            if (pending_dump_ms_ != 0) {
                const uint64_t now = monotonic_ms();
                const uint64_t latest = LogHub::instance().latest_id();
                if (latest != pending_dump_last_id_) {
                    pending_dump_last_id_ = latest;
                    pending_dump_quiet_since_ms_ = now;
                }
                const bool quiet = pending_dump_quiet_since_ms_ != 0 && now - pending_dump_quiet_since_ms_ >= 600;
                if ((quiet && now - pending_dump_ms_ >= 1000) || now - pending_dump_ms_ >= 15000) {
                    dump_line = pending_dump_line_;
                    pending_dump_ms_ = 0;
                    pending_dump_line_.clear();
                }
            }
        }
        if (!dump_line.empty()) on_fatal_klog_line(dump_line);
        pad_tick();
        PluginHooks::instance().poll();   // hook requests of injected plugins (off unless config plugin_hooks)
        if (KMemLock::check_now())
            LogHub::instance().push("daemon", "WARN", "The daemon had lost its capabilities; they were put back");
        ProcInfo game;
        bool has_game = MemEngine::instance().get_active_game(game);
        FirmwareCheck::instance().tick(has_game, has_game ? game.pid : -1);   // tester build only
        if (has_game) {
            // Auto-apply XML patches a few seconds after a new game process appears (if enabled in config.json)
            static pid_t auto_pid = -1;
            static uint64_t auto_seen_ms = 0;
            // VFS redirects must be in place BEFORE the game opens its files: try on every tick from the first sight of the
            // process until it works (the loader may not be ready in the first seconds), at most 60 tries.
            static pid_t vfs_done_pid = -1;
            static int vfs_tries = 0;
            if (game.pid != vfs_done_pid && game.pid != auto_pid) vfs_tries = 0;
            if (game.pid != vfs_done_pid && vfs_tries < 60) {
                ++vfs_tries;
                if (VfsApply::instance().on_game_started(game.pid)) vfs_done_pid = game.pid;
            }
            if (game.pid != auto_pid) {
                auto_pid = game.pid;
                auto_seen_ms = monotonic_ms();
            } else if (auto_seen_ms != 0 && monotonic_ms() - auto_seen_ms > 8000) {
                auto_seen_ms = 0;
                if (SafetyGuard::instance().config().auto_load_patches) {
                    size_t n = 0;
                    std::string ec, eh, rep;
                    if (Injector::instance().load_xml_prospero(game.pid, game.title_id, nullptr, n, rep, ec, eh))
                        LogHub::instance().push("daemon", "INFO", "auto_load_patches: " + std::to_string(n) + " patch lines applied for " + game.title_id);
                }
            }
            game_misses_ = 0;
            MutexGuard g(&mu_);
            run_.on_running(game.pid, game.title_id, monotonic_ms());
            watched_pid_ = game.pid;
            watched_proc_ = game.comm;
            watched_title_ = game.title_id;
            watched_base_ = game.image_base;
        } else if (watched_pid_ > 0) {
            // One failed lookup is not an exit: look again before the hooks and redirects of a live game are dropped
            if (++game_misses_ <= 3 && MemEngine::instance().is_process_alive(watched_pid_)) { usleep(200000); continue; }
            VfsApply::instance().on_game_exited();
            PluginHooks::instance().on_game_exited();
            if (!MemEngine::instance().is_process_alive(watched_pid_)) {
                MemEngine::instance().on_game_exited(watched_pid_);
                Injector::instance().on_game_exited(watched_pid_);
            }
            bool dump_pending;
            { MutexGuard g(&mu_); dump_pending = pending_dump_ms_ != 0; }
            if (dump_pending) { usleep(500000); continue; }   // the report is built when the dump is complete
            // Previously active game exited — scan klog for crash/fault RVA
            bool closed_by_us;
            std::string title;
            { MutexGuard g(&mu_); closed_by_us = run_.close_requested(watched_pid_); title = watched_title_; }
            std::string fault_line;
            for (const auto& e : LogHub::instance().query(last_klog_id_, "klog", "(SIGSEGV|SIGBUS|SIGILL|fault|panic|rip=)", 20))
                if (crashdump::speaks_of_fault(e.message)) fault_line = e.message;
            // The dump is logged before the game disappears, so it can be older than last_klog_id_: look for it
            auto tail = LogHub::instance().query(0, "klog", "", 2500);
            std::vector<std::string> lines;
            lines.reserve(tail.size());
            for (const auto& e : tail) lines.push_back(e.message);
            if (crashdump::parse_last_dump(lines, static_cast<long>(watched_pid_)).found)
                on_fatal_klog_line(fault_line.empty() ? "kernel crash dump found for pid " + std::to_string(watched_pid_) : fault_line);
            else if (!fault_line.empty() && !closed_by_us)   // a game that the daemon closed did not crash
                on_fatal_klog_line(fault_line);
            CrashLogs::instance().save(title, watched_pid_, closed_by_us ? "closed" : "exit");   // after a crash: the same folder again
            game_misses_ = 0;
            MutexGuard g(&mu_);
            watched_pid_ = -1;
            run_.on_gone(monotonic_ms());
        }
        last_klog_id_ = LogHub::instance().latest_id();
        usleep(500000);
    }
}

CrashReport ConsoleIO::last_crash() const {
    MutexGuard g(&mu_);
    return last_crash_;
}

GameRun ConsoleIO::game_run() const {
    MutexGuard g(&mu_);
    return run_;
}

static void* g_sys_svc_h = nullptr;
static void* g_app_inst_h = nullptr;
static const char* kSysSvcSprx  = "libSceSystemService.sprx";
static const char* kAppInstSprx = "libSceAppInstUtil.sprx";

// Same lookup the daemon uses for launch/kill/install; used by the firmware check. group: 0 = system service, 1 = app install.
bool ConsoleIO::sony_function_present(int group, const char* sym) {
    return group == 0 ? resolve_mod_fn<void*>(g_sys_svc_h, kSysSvcSprx, sym) != nullptr
                      : resolve_mod_fn<void*>(g_app_inst_h, kAppInstSprx, sym) != nullptr;
}

// Wait until the process has really left (a zombie counts as gone). Returns true when it is gone.
static bool wait_process_gone(pid_t pid, int timeout_ms) {
    for (int waited = 0;; waited += 100) {
        if (!MemEngine::instance().is_process_alive(pid)) return true;
        if (waited >= timeout_ms) return false;
        usleep(100000);
    }
}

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
    { MutexGuard g(&mu_); run_.on_close_requested(pid); }
    bool asked = false;
    if (app_id != 0) {
        auto p_init = resolve_mod_fn<int (*)()>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilInitialize");
        auto p_kill = resolve_mod_fn<int (*)(uint32_t)>(g_sys_svc_h, kSysSvcSprx, "sceLncUtilKillApp");
        if (p_init) p_init();
        if (p_kill && p_kill(app_id) == 0) {
            LogHub::instance().push("daemon", "WARN", "Killed app_id=" + std::to_string(app_id) + " via sceLncUtilKillApp");
            asked = true;
        }
    }
    // The call above only ASKS the system to close the app. Check that the process really left; if not, escalate to
    // SIGKILL, and if it is still there, report it instead of claiming success (a stuck eboot.bin was seen once).
    if (asked && wait_process_gone(pid, 8000)) return true;
    if (asked) {
        LogHub::instance().push("daemon", "WARN", "PID " + std::to_string(pid) + " still present 8 s after sceLncUtilKillApp (state " +
                                MemEngine::instance().process_state(pid) + "): sending SIGKILL");
    }
    if (MemEngine::instance().is_process_alive(pid) && kill(pid, SIGKILL) != 0 && errno != ESRCH) {
        err = "Failed to kill PID " + std::to_string(pid);
        return false;
    }
    if (!wait_process_gone(pid, 8000)) {
        err = "PID " + std::to_string(pid) + " is still present after SIGKILL (state " + MemEngine::instance().process_state(pid) +
              "); do not launch another game until it has gone";
        LogHub::instance().push("daemon", "ERROR", err);
        return false;
    }
    LogHub::instance().push("daemon", "WARN", "Killed game PID " + std::to_string(pid));
    return true;
}

bool ConsoleIO::launch_game(const std::string& title_id, std::string& err, std::string* state_out) {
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
    if (param.user_id < 0) {
        int uid = -1;
        sceUserServiceInitialize(nullptr);
        if (sceUserServiceGetForegroundUser(&uid) == 0) param.user_id = uid;
    }
    CrashLogs::instance().save(title_id, -1, "before_launch");   // the new start overwrites most logs
    int rc = p_launch(title_id.c_str(), nullptr, &param);
    if (rc < 0) {
        err = "sceLncUtilLaunchApp failed rc=" + hex_u64(static_cast<uint32_t>(rc));
        const uint32_t code = static_cast<uint32_t>(rc);
        if (state_out && (code == 0x80940010u || code == 0x8094000cu)) {   // seen while a title runs or comes up
            const GameRun r = game_run();
            *state_out = !r.running ? "already_launching" : r.title_id == title_id ? "already_running" : "another_title_running";
            err += " (" + *state_out + "): do not launch again, look at GET /console/status for a few seconds";
            if (r.running && r.title_id != title_id) err += ". The console may still start " + title_id + " by itself once the other title is closed";
        }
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
    if (!kill_game(g.pid, err)) return false;  // returns only once the old process has really left
    usleep(300000);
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

static pid_t shell_ui_pid() {
    for (const auto& p : MemEngine::instance().list_processes())
        if (p.comm == "SceShellUI") return p.pid;
    return -1;
}

bool ConsoleIO::refresh_home(pid_t& new_pid, std::string& err) {
    new_pid = -1;
    ProcInfo game;
    if (game_run().running || MemEngine::instance().get_active_game(game)) {
        err = "A game is running: close it first";
        return false;
    }
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    if (pthread_mutex_trylock(&one) != 0) {
        err = "The home screen is already being refreshed";
        return false;
    }
    const pid_t old = shell_ui_pid();
    if (old <= 0) {
        err = "SceShellUI not found";
    } else {
        LogHub::instance().push("daemon", "WARN", "Restarting SceShellUI (pid " + std::to_string(old) + ") to refresh the home screen");
        if (kill(old, SIGKILL) != 0 && errno != ESRCH) {
            err = "Could not stop SceShellUI, errno " + std::to_string(errno);
        } else {
            const uint64_t until = monotonic_ms() + 30000;
            while (monotonic_ms() < until) {
                usleep(300000);
                const pid_t now = shell_ui_pid();
                if (now > 0 && now != old) { new_pid = now; break; }
            }
            if (new_pid <= 0) err = "SceShellUI did not come back within 30 s: restart the console";
        }
    }
    pthread_mutex_unlock(&one);
    return new_pid > 0;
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
                    const JsonVal* en = lp->get("en-US");
                    if (!en) en = lp->get(lp->str("defaultLanguage", "en-US").c_str());
                    if (en && en->type == JsonVal::Object) {
                        std::string tn = en->str("titleName", "");
                        if (!tn.empty()) title_name = tn;
                    }
                }
            }
        }
        // PS4 titles have their name and version in param.sfo
        if (title_name == tid) {
            for (const char* dir : {"/system_data/priv/appmeta/", "/user/appmeta/"}) {
                std::string sfo;
                int sfd = open((dir + tid + "/param.sfo").c_str(), O_RDONLY);
                if (sfd < 0) continue;
                char buf[2048];
                ssize_t n;
                while (sfo.size() < 65536 && (n = read(sfd, buf, sizeof(buf))) > 0) sfo.append(buf, static_cast<size_t>(n));
                close(sfd);
                const std::string tn = sfo_string(sfo, "TITLE");
                if (ver.empty()) ver = sfo_string(sfo, "APP_VER");
                if (!tn.empty()) { title_name = tn; break; }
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

bool ConsoleIO::install_pkg(const std::string& pkg_path, std::string& err, const std::string& ex_uri, const std::string& content_id) {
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
    // ABI as used by working installers (etaHEN / DirectPackageInstaller): sceAppInstUtilInstallByPackage
    // needs libSceIpmi loaded first, zero-padded structs, and a path without special characters.
    struct InstPkgInfo { char content_id[0x30]; int content_type; int content_platform; unsigned char reserved[256]; };
    struct InstMeta { const char* uri; const char* ex_uri; const char* playgo_scenario_id; const char* content_id;
                      const char* content_name; const char* icon_url; unsigned char reserved[512]; };
    struct InstPlayGo { char languages[30][8]; char scenario_ids[64][3]; char content_ids[64][0x30]; unsigned char unknown[16384]; };

    static bool s_libs = false;
    if (!s_libs) {
        s_libs = true;
        dlopen("libSceUserService.sprx", RTLD_LAZY | RTLD_GLOBAL);
        dlopen("libSceIpmi.sprx", RTLD_LAZY | RTLD_GLOBAL);
    }
    auto p_init = resolve_mod_fn<int (*)()>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilInitialize");
    auto p_term = resolve_mod_fn<int (*)()>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilTerminate");
    auto p_pkg  = resolve_mod_fn<int (*)(InstMeta*, InstPkgInfo*, InstPlayGo*)>(g_app_inst_h, kAppInstSprx, "sceAppInstUtilInstallByPackage");
    if (!p_pkg) { err = "libSceAppInstUtil.sprx / sceAppInstUtilInstallByPackage unavailable"; return false; }
    if (p_init) {
        int init_rc = p_init();
        if (init_rc != 0 && init_rc != static_cast<int>(0x80940001)) {
            err = "sceAppInstUtilInitialize failed rc=" + hex_u64(static_cast<uint32_t>(init_rc));
            return false;
        }
    }

    // BGFT rejects paths with spaces, brackets, etc. (0x80b2150f): use a temporary clean name via rename.
    std::string eff = canon, renamed_from;
    bool bad = false;
    for (unsigned char ch : canon) if (!(isalnum(ch) || ch == '/' || ch == '.' || ch == '_' || ch == '-')) { bad = true; break; }
    if (bad && ex_uri == "direct") {
        size_t sl = canon.rfind('/');
        std::string clean;
        for (unsigned char ch : canon.substr(sl + 1)) {
            if (isalnum(ch) || ch == '.' || ch == '_' || ch == '-') clean.push_back(static_cast<char>(ch));
            else if (clean.empty() || clean.back() != '_') clean.push_back('_');
        }
        std::string cp = canon.substr(0, sl + 1) + clean;
        if (cp != canon && rename(canon.c_str(), cp.c_str()) == 0) { renamed_from = canon; eff = cp; }
    }

    auto meta = std::make_unique<InstMeta>();
    auto info = std::make_unique<InstPkgInfo>();
    auto pgo  = std::make_unique<InstPlayGo>();
    memset(meta.get(), 0, sizeof(InstMeta));
    memset(info.get(), 0, sizeof(InstPkgInfo));
    memset(pgo.get(), 0, sizeof(InstPlayGo));
    std::string http_uri;
    if (ex_uri != "direct") {
        http_uri = NetServer::instance().register_local_pkg(eff);
        if (http_uri.empty()) {
            if (!renamed_from.empty()) rename(eff.c_str(), renamed_from.c_str());
            err = "no random source for the local PKG URL (/dev/urandom)";
            return false;
        }
        meta->uri = http_uri.c_str();
    } else {
        meta->uri = eff.c_str();
    }
    meta->ex_uri = ex_uri == "same" ? meta->uri : (ex_uri == "direct" ? "" : ex_uri.c_str());
    meta->playgo_scenario_id = "";
    meta->content_id = content_id.c_str();
    meta->content_name = "ps5_mod_env";
    meta->icon_url = "";
    int rc = p_pkg(meta.get(), info.get(), pgo.get());
    if (p_term) p_term();
    if (rc != 0 && !renamed_from.empty()) rename(eff.c_str(), renamed_from.c_str());
    if (rc != 0) {
        const char* hint = "";
        if (static_cast<uint32_t>(rc) == 0x80b2150fu) hint = " (invalid PKG, DLC/update without its base game, or unsupported package)";
        else if (static_cast<uint32_t>(rc) == 0x80990025u) hint = " (already installed or incompatible version)";
        err = "sceAppInstUtilInstallByPackage failed rc=" + hex_u64(static_cast<uint32_t>(rc)) + hint;
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "PKG install queued: " + eff + " content_id=" + std::string(info->content_id));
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
static int64_t g_vpad_late_since = -1;   // arrivals() before an open that found no device (pad_open_mu_)
static uint64_t g_vpad_late_klog = 0;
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

static bool load_pad_libs(std::string& detail_out) {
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
    return true;
}

bool ConsoleIO::init_virtual_pad(std::string& detail_out) {
    if (g_vpad_open && g_vpad_handle >= 0) {
        detail_out = "already_open handle=" + std::to_string(g_vpad_handle);
        return true;
    }
    if (!load_pad_libs(detail_out)) return false;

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

    // Sequence verified on hardware (FW 13.60): AddDevice with sentinel-filled params (its return code is an
    // error value even though the device is created), the device id comes from the klog DEVICE_ADDED event and
    // its low 32 bits are the insert handle. The console then opens its "who is using this controller" screen;
    // a Cross press inserted through the new device picks the highlighted user (DEVICE_OWNER_CHANGED). No MBus bind.
    // A device that an earlier open created and the console reported too late is used now, instead of adding a second one.
    Ps5PadData probe;
    pad_set_neutral(&probe);
    uint64_t dev_id = 0;
    size_t arrivals_before = 0;
    {
        MutexGuard g(&pad_mu_);
        arrivals_before = pad_devices_.arrivals();
        if (g_vpad_late_since >= 0) {
            dev_id = pad_devices_.arrived_since(static_cast<size_t>(g_vpad_late_since), 0);
            if (dev_id && (!pad_devices_.all().count(dev_id) || pad_insert_stamped(static_cast<int32_t>(dev_id & 0xFFFFFFFFULL), &probe) != 0)) dev_id = 0;
            klog_before = g_vpad_late_klog;
            g_vpad_late_since = -1;
        }
    }
    int32_t added = 0;
    if (dev_id == 0) {
        klog_before = LogHub::instance().latest_id();
        Ps5AddDeviceParam param{};
        param.size = static_cast<int32_t>(sizeof(param));
        param.user_id = 1;
        for (auto& u : param.unknown) u = static_cast<int32_t>(0xDEADBEEF);
        added = scePadVirtualDeviceAddDevice(&param, 3);
        g_vpad_last_rc = added;
    }

    auto find_klog = [&](const char* needle, uint64_t dev, uint64_t* user_out) -> bool {
        auto es = LogHub::instance().query(klog_before, "klog", needle, 64);
        for (const auto& e : es) {
            if (dev) {
                char want[32];
                snprintf(want, sizeof(want), "0x%llx", static_cast<unsigned long long>(dev));
                if (e.message.find(want) == std::string::npos) continue;
            }
            if (user_out) {
                const char* u = strstr(e.message.c_str(), "serId");  // "userId=0x.." or "[UserId:0x.."
                if (u) {
                    const char* hx = strstr(u, "0x");
                    if (hx) *user_out = strtoull(hx, nullptr, 16);
                }
            }
            return true;
        }
        return false;
    };

    uint64_t deadline = monotonic_ms() + 6000;
    while (dev_id == 0 && monotonic_ms() < deadline) {
        auto kentries = LogHub::instance().query(klog_before, "klog", "DEVICE_ADDED", 16);
        for (const auto& e : kentries) {
            const uint64_t id = parse_klog_device_added(e.message.c_str());
            if (id == 0) continue;
            dev_id = id;
            // A real controller can connect in the same moment: the virtual one is the device that takes our data
            if (pad_insert_stamped(static_cast<int32_t>(id & 0xFFFFFFFFULL), &probe) == 0) break;
        }
        if (dev_id != 0) break;
        if (kfd >= 0) {
            char chunk[512];
            read_klog_chunk(kfd, chunk, sizeof(chunk), 100);
        } else {
            usleep(50000);
        }
    }
    if (kfd >= 0) close(kfd);

    if (dev_id == 0) {
        g_vpad_mode = "ipc_fallback";
        g_vpad_late_since = static_cast<int64_t>(arrivals_before);
        g_vpad_late_klog = klog_before;
        detail_out = "AddDevice rc=" + hex_u64(static_cast<uint32_t>(added)) + ": no DEVICE_ADDED event in the klog";
        LogHub::instance().push("daemon", "WARN", "Virtual DualSense: " + detail_out);
        return false;
    }
    const int32_t handle = static_cast<int32_t>(dev_id & 0xFFFFFFFFULL);

    Ps5PadData neutral;
    pad_set_neutral(&neutral);
    Ps5PadData cross = neutral;
    cross.buttons = 0x4000;  // Cross
    uint64_t owner_user = 0;
    bool owned = false, picker_seen = false;
    int presses = 0;
    uint64_t t_end = monotonic_ms() + 20000;
    uint64_t next_press = 0;
    while (monotonic_ms() < t_end && !owned) {
        pad_insert_stamped(handle, &neutral);
        if (find_klog("DEVICE_OWNER_CHANGED", dev_id, &owner_user)) { owned = true; break; }
        if (!picker_seen && find_klog("UserSelectionScreen", 0, nullptr)) {
            picker_seen = true;
            next_press = monotonic_ms() + 800;  // let the screen finish drawing
        }
        // Cross only while the picker is open: never press buttons into a game or the home screen
        if (picker_seen && presses < 12 && monotonic_ms() >= next_press) {
            uint64_t until = monotonic_ms() + 150;
            while (monotonic_ms() < until) { pad_insert_stamped(handle, &cross); usleep(8000); }
            pad_insert_stamped(handle, &neutral);
            ++presses;
            next_press = monotonic_ms() + 1500;
        }
        usleep(50000);
    }

    if (!owned) {
        scePadVirtualDeviceDeleteDevice(handle);  // never leave an unassigned controller on the user picker
        g_vpad_mode = "ipc_fallback";
        char dbg[200];
        snprintf(dbg, sizeof(dbg), "device 0x%llx added but never assigned to a user (picker_seen=%d, cross_presses=%d); device deleted",
                 static_cast<unsigned long long>(dev_id), picker_seen ? 1 : 0, presses);
        detail_out = dbg;
        LogHub::instance().push("daemon", "WARN", "Virtual DualSense: " + detail_out);
        return false;
    }

    pthread_mutex_lock(&g_vpad_mu);
    pad_set_neutral(&g_vpad_state);
    g_vpad_handle = handle;
    g_vpad_device_id = dev_id;
    g_vpad_user_id = static_cast<int32_t>(owner_user);
    g_vpad_open = true;
    g_vpad_mode = "os_virtual_pad";
    if (!g_vpad_thread_started) {
        g_vpad_thread_started = true;
        create_thread(&g_vpad_tid, vpad_insert_loop, nullptr, kBackgroundStackBytes);
        pthread_detach(g_vpad_tid);
    }
    pthread_mutex_unlock(&g_vpad_mu);

    detail_out = "os_virtual_pad handle=" + hex_u64(static_cast<uint32_t>(handle)) +
                 " dev=" + hex_u64(dev_id) + " user=" + hex_u64(static_cast<uint32_t>(owner_user)) +
                 " cross_presses=" + std::to_string(presses);
    LogHub::instance().push("daemon", "INFO", "Virtual DualSense ACTIVE: " + detail_out);
    return true;
}

// Diagnostic: create the virtual device exactly like Ghostcontrol does (sentinel-filled params, no MBus bind)
// and return every pad/mbus related klog line seen while the console assigns it to a user.
std::string ConsoleIO::pad_diag_json(int seconds, bool add_device, int32_t insert_handle, uint32_t buttons, int hold_ms) {
    MutexGuard og(&pad_open_mu_);
    std::string lib_err;
    if (!load_pad_libs(lib_err)) return "{\"error\":" + json_str(lib_err) + "}";
    if (add_device && g_vpad_open) return "{\"error\":\"the virtual pad is open: close it first, or send add: false\"}";
    size_t arrivals_before = 0;
    { MutexGuard g(&pad_mu_); arrivals_before = pad_devices_.arrivals(); }
    if (seconds < 1) seconds = 1;
    if (seconds > 60) seconds = 60;
    uint64_t before = LogHub::instance().latest_id();
    int32_t added = 0;
    Ps5AddDeviceParam param{};
    if (add_device) {
        param.size = static_cast<int32_t>(sizeof(param));
        param.user_id = 1;
        for (auto& u : param.unknown) u = static_cast<int32_t>(0xDEADBEEF);
        added = scePadVirtualDeviceAddDevice(&param, 3);
    }
    std::string ins = "[";
    uint64_t found_dev = 0;
    if (add_device && insert_handle == 0 && buttons) {
        // auto-select: learn the new device id from the klog, then insert pad data into it
        uint64_t until = monotonic_ms() + 4000;
        while (!found_dev && monotonic_ms() < until) {
            for (const auto& e : LogHub::instance().query(before, "klog", "DEVICE_ADDED", 16)) {
                found_dev = parse_klog_device_added(e.message.c_str());
                if (found_dev) break;
            }
            if (!found_dev) usleep(100000);
        }
        if (found_dev) {
            insert_handle = static_cast<int32_t>(found_dev & 0xFFFFFFFFULL);
            Ps5PadData neutral0;
            pad_set_neutral(&neutral0);
            for (int i = 0; i < 40; ++i) { pad_insert_stamped(insert_handle, &neutral0); usleep(50000); }  // ~2 s: let the popup open
        }
        ins += "{\"found_device\":" + json_str(hex_u64(found_dev)) + "},";
    }
    if (insert_handle > 0) {
        Ps5PadData neutral;
        pad_set_neutral(&neutral);
        int32_t r = pad_insert_stamped(insert_handle, &neutral);
        ins += "{\"handle\":" + std::to_string(insert_handle) + ",\"rc\":" + json_str(hex_u64(static_cast<uint32_t>(r))) + "}";
        if (buttons) {
            // Hold the buttons for hold_ms at the pad report rate, then release.
            Ps5PadData pressed = neutral;
            pressed.buttons = buttons;
            int32_t pr = 0;
            uint64_t until = monotonic_ms() + static_cast<uint64_t>(std::min(std::max(hold_ms, 20), 3000));
            while (monotonic_ms() < until) { pr = pad_insert_stamped(insert_handle, &pressed); usleep(8000); }
            pad_insert_stamped(insert_handle, &neutral);
            ins += ",{\"pressed\":" + std::to_string(buttons) + ",\"rc\":" + json_str(hex_u64(static_cast<uint32_t>(pr))) + "}";
        }
    }
    ins += "]";
    std::string lines = "[";
    size_t shown = 0;
    uint64_t cursor = before;
    uint64_t end = monotonic_ms() + static_cast<uint64_t>(seconds) * 1000;
    while (monotonic_ms() < end && shown < 80) {
        auto es = LogHub::instance().query(cursor, "klog", "(?i)(SCE_MBUS_EVENT_DEVICE|processMbusEvent|OWNER|onDeviceBasicEvent|UserSelection|SetControllerFocus|ChangeUser|userId=0x[1-9a-f])", 40);
        for (const auto& e : es) {
            if (shown >= 80) break;
            if (shown) lines += ",";
            lines += json_str(e.message.substr(0, 300));
            ++shown;
            if (e.id > cursor) cursor = e.id;
        }
        usleep(200000);
    }
    lines += "]";
    if (add_device && !found_dev) { MutexGuard g(&pad_mu_); found_dev = pad_devices_.arrived_since(arrivals_before, 0); }
    if (add_device && found_dev) scePadVirtualDeviceDeleteDevice(static_cast<int32_t>(found_dev & 0xFFFFFFFFULL));   // it used to stay connected
    char hb[96];
    snprintf(hb, sizeof(hb), "[%x,%x,%x,%x,%x,%x]", static_cast<uint32_t>(param.unknown[0]), static_cast<uint32_t>(param.unknown[1]),
             static_cast<uint32_t>(param.unknown[2]), static_cast<uint32_t>(param.unknown[3]),
             static_cast<uint32_t>(param.unknown[4]), static_cast<uint32_t>(param.unknown[5]));
    return "{\"add_rc\":" + json_str(hex_u64(static_cast<uint32_t>(added))) + ",\"param_unknown\":" + json_str(hb) +
           ",\"insert\":" + ins + ",\"klog\":" + lines + "}";
}

void ConsoleIO::note_pad_line(const std::string& line) {
    if (line.find("processMbusEvent") == std::string::npos && line.find("[CIM] [") == std::string::npos && line.find("Open Pad [") == std::string::npos) return;
    MutexGuard g(&pad_mu_);
    pad_devices_.feed(line);
}

bool ConsoleIO::pad_open() const { return g_vpad_open && g_vpad_handle >= 0; }

bool ConsoleIO::user_has_pad() {
    MutexGuard g(&pad_mu_);
    return pad_session_.user_has_it(monotonic_ms());
}

std::string ConsoleIO::check_pad_use(const std::string& owner) {
    MutexGuard g(&pad_mu_);
    return pad_session_.check_use(owner, monotonic_ms());
}

std::string ConsoleIO::open_pad(const PadOpen& o, bool& was_open, std::string& detail) {
    MutexGuard og(&pad_open_mu_);
    {
        MutexGuard g(&pad_mu_);
        const std::string code = pad_session_.check_open(o.owner, o.again, monotonic_ms());
        if (!code.empty()) { detail = code == "E_BUSY" ? "the virtual pad belongs to \"" + pad_session_.owner() + "\"" : "the person took the controller back"; return code; }
    }
    bool gone;
    { MutexGuard g(&pad_mu_); gone = pad_open() && pad_devices_.removed(g_vpad_device_id); }
    if (gone) drop_virtual_pad();   // the console removed it: a new one is needed
    was_open = pad_open();
    if (!was_open && o.takeover) notify_toast("The AI is taking over the controller. Press PS on yours to take it back.");
    if (!init_virtual_pad(detail)) return "E_VPAD";
    if (o.takeover && g_mbus_disconnect) {
        std::vector<uint64_t> others;
        { MutexGuard g(&pad_mu_); others = pad_devices_.others(g_vpad_device_id, static_cast<uint32_t>(g_vpad_user_id)); }
        for (uint64_t id : others) {
            const int32_t rc = g_mbus_disconnect(id);
            LogHub::instance().push("daemon", "INFO", "Disconnected controller " + hex_u64(id) + " for the takeover rc=" + hex_u64(static_cast<uint32_t>(rc)));
        }
        detail += " disconnected=" + std::to_string(others.size());
    }
    MutexGuard g(&pad_mu_);
    pad_session_.opened(o.owner, o.takeover, o.lease, g_vpad_device_id, pad_devices_.arrivals(), monotonic_ms());
    return "";
}

std::string ConsoleIO::close_pad(const std::string& owner, bool force) {
    MutexGuard og(&pad_open_mu_);
    bool told;
    {
        MutexGuard g(&pad_mu_);
        if (!force && pad_session_.owned_by_other(owner)) return "E_BUSY";
        told = pad_session_.takeover() && pad_open();
        pad_session_.closed();
    }
    drop_virtual_pad();
    if (told) notify_toast("The controller is yours again. Press PS to connect it.");
    return "";
}

std::string ConsoleIO::reset_pad(const PadOpen& o, std::string& detail) {
    const int32_t old = g_vpad_handle;
    const std::string code = close_pad(o.owner, false);
    if (!code.empty()) { detail = "the virtual pad belongs to another client"; return code; }
    usleep(500000);
    if (old >= 0) scePadVirtualDeviceDeleteDevice(old);   // one disconnect was not always enough; harmless when it is gone
    usleep(700000);                                       // the console needs a moment to forget the old device
    bool was_open = false;
    return open_pad(o, was_open, detail);
}

// Twice a second: give way to the person, notice a device that the console removed, close a pad nobody uses.
void ConsoleIO::pad_tick() {
    if (pthread_mutex_trylock(&pad_open_mu_) != 0) return;   // an open or a close is under way
    bool user, idle, gone;
    {
        const uint64_t now = monotonic_ms();
        uint64_t starts;
        { MutexGuard g(&mu_); starts = run_.starts; }
        MutexGuard g(&pad_mu_);
        if (starts != pad_run_) { pad_run_ = starts; pad_session_.forget_user(); }
        if (PadMacro::instance().running()) pad_session_.touch(now);
        user = pad_session_.user_returned(pad_devices_);
        gone = pad_open() && pad_devices_.removed(g_vpad_device_id);
        idle = pad_session_.idle(now);
        if (user) pad_session_.give_to_user(now);
        else if (gone || idle) pad_session_.closed();
    }
    if (user || gone || idle) {
        drop_virtual_pad();
        LogHub::instance().push("daemon", "INFO", user ? "The person connected a controller: the virtual pad was closed"
                                                       : gone ? "The console removed the virtual pad" : "Virtual pad closed: not used for 10 minutes");
    }
    pthread_mutex_unlock(&pad_open_mu_);
    if (user) notify_toast("You have the controller again. The AI stopped pressing.");
}

void ConsoleIO::close_virtual_pad() { close_pad("", true); }

void ConsoleIO::drop_virtual_pad() {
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
    MutexGuard og(&pad_open_mu_);
    if (!load_pad_libs(detail_out)) return false;   // loads only: an open here would add a second pad
    if (user_id <= 1) {
        if (sceUserServiceGetForegroundUser(&user_id) != 0 || user_id <= 1) {
            sceUserServiceGetInitialUser(&user_id);
        }
    }
    if (!g_mbus_bind || device_id == 0) {
        detail_out = "mbus_bind unavailable or device_id=0";
        return false;
    }
    if (pad_open() && device_id != g_vpad_device_id) drop_virtual_pad();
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
            create_thread(&g_vpad_tid, vpad_insert_loop, nullptr, kBackgroundStackBytes);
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
    std::string known = "[";
    std::string session;
    {
        MutexGuard g(&pad_mu_);
        for (const auto& d : pad_devices_.all())
            known += std::string(known.size() > 1 ? "," : "") + "{\"device_id\":" + json_str(hex_u64(d.first)) + ",\"user_id\":" + json_str(hex_u64(d.second)) +
                     ",\"virtual\":" + (pad_open() && d.first == g_vpad_device_id ? "true" : "false") + "}";
        session = ",\"owner\":" + json_str(pad_session_.owner()) + ",\"takeover\":" + (pad_session_.takeover() ? "true" : "false") +
                  ",\"user_has_pad\":" + (pad_session_.user_has_it(monotonic_ms()) ? "true" : "false");
    }
    return "{\"mode\":" + json_str(g_vpad_mode) + ",\"open\":" + (pad_open() ? "true" : "false") + session + ",\"controllers\":" + known + "]" +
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

// Removes a screenshot this call created, so repeated captures cannot fill the gallery. Tries the console's content
// API first (keeps its thumbnail database consistent), then plain unlink, and verifies the file is gone.
static bool delete_gallery_capture_cleanly(const std::string& path) {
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
    struct stat st{};
    if (g_content_delete_by_path) g_content_delete_by_path(path.c_str());
    if (stat(path.c_str(), &st) != 0) return true;   // gone
    unlink(path.c_str());                            // the content API did not remove it: plain delete
    return stat(path.c_str(), &st) != 0;
}

bool ConsoleIO::capture_screen(bool hash_only, int crop_x, int crop_y, int crop_w, int crop_h,
                               CaptureResult& out, std::string& err, bool trigger_new) {
    static pthread_mutex_t capture_mu = PTHREAD_MUTEX_INITIALIZER;
    MutexGuard one(&capture_mu);   // two at once would press Create together and take each other's picture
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
    time_t mtime = 0;
    if (!find_latest_capture_file(path, &mtime)) {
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
    out.fresh = trigger_new && (path != prev_path || mtime > prev_mtime);
    time_t now = time(nullptr);
    out.age_s = now > mtime ? static_cast<uint64_t>(now - mtime) : 0;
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
    if (capture_policy::deletable(path, out.fresh)) {
        bool gone = delete_gallery_capture_cleanly(path);
        for (const std::string& side : capture_policy::sidecars(path, out.fresh)) unlink(side.c_str());
        LogHub::instance().push("capture", gone ? "INFO" : "WARN",
                                (gone ? "deleted the screenshot after reading it: " : "could NOT delete the screenshot: ") + path);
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
    // Write a copy of the overlay config to /data/ps5_mod_env/overlay.json (informational; GET /overlay answers from memory)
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
