#include "kmem_lock.hpp"
#include "firmware_check.hpp"

#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <ps5/kernel.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ctime>
#include <cstring>

#include "console_io.hpp"
#include "ftp_server.hpp"
#include "hook_policy.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "net_server.hpp"
#include "safety.hpp"

extern "C" {
int sceKernelGetCpuTemperature(int* temp);
int sceKernelGetSocSensorTemperature(int sensor, int* temp);
}

namespace ps5mod {

using fwreport::Check;

static const char* kReportPath = "/data/ps5_mod_env/firmware_check.txt";

FirmwareCheck& FirmwareCheck::instance() {
    static FirmwareCheck inst;
    return inst;
}

static bool tcp_open(uint16_t port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    struct timeval tv{2, 0};
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
    close(s);
    return ok;
}

// Part 1: nothing about any game is touched.
static void run_system(std::vector<Check>& out) {
    auto add = [&](const std::string& n, bool ok, const std::string& d) { out.push_back({n, ok ? "PASS" : "FAIL", d}); };
    const pid_t self = getpid();

    {   // kernel memory path: read and write our own memory through the kernel copy routines
        unsigned char src[16], dst[16] = {0}, wr[16] = {0};
        for (int i = 0; i < 16; ++i) src[i] = static_cast<unsigned char>(0xA0 + i);
        std::string e1, e2;
        bool r = MemEngine::instance().read_mem(self, reinterpret_cast<uint64_t>(src), dst, 16, e1) && memcmp(src, dst, 16) == 0;
        bool w = MemEngine::instance().write_mem_raw(self, reinterpret_cast<uint64_t>(wr), src, 16, e2) && memcmp(src, wr, 16) == 0;
        add("kernel memory path: read own memory", r, r ? "16 bytes equal" : e1);
        add("kernel memory path: write own memory", w, w ? "16 bytes equal" : e2);
    }
    {   // processes and app info
        auto procs = MemEngine::instance().list_processes();
        int titled = 0;
        for (const auto& p : procs) if (!p.title_id.empty()) ++titled;
        add("process list and app info", procs.size() > 10, std::to_string(procs.size()) + " processes, " + std::to_string(titled) + " with a title id");
    }
    {   // VM map of ourselves and the protection of libkernel text (decides which hook form is used)
        auto vm = MemEngine::instance().get_vm_map(self);
        add("VM map of the daemon process", vm.size() > 10, std::to_string(vm.size()) + " mappings");
        uint64_t open_addr = reinterpret_cast<uint64_t>(dlsym(RTLD_DEFAULT, "open"));
        std::string prot = "address of open not found";
        for (const auto& v : vm) {
            if (open_addr >= v.start && open_addr < v.end) {
                prot = std::string((v.prot & 1) ? "readable" : "EXECUTE-ONLY (hooks use the 13-byte form)") + ", prot=" + std::to_string(v.prot);
                break;
            }
        }
        out.push_back({"libkernel text protection (information)", "INFO", prot});
    }
    {   // module handles and symbol lookup through the kernel (used by plugin injection and hooks)
        uint32_t h = 0;
        bool hok = kdynlib_handle(self, "libkernel.sprx", &h) == 0 || kdynlib_handle(self, "libkernel_sys.sprx", &h) == 0;
        intptr_t ld = hok ? kdynlib_dlsym(self, h, "sceKernelLoadStartModule") : 0;
        intptr_t op = hok ? kdynlib_dlsym(self, h, "open") : 0;
        add("module handle and dlsym through the kernel", hok && ld > 0 && op > 0, hok ? "sceKernelLoadStartModule and open found" : "libkernel handle not found");
    }
    {   // Sony system libraries the daemon resolves at run time (launch/kill/suspend, PKG install)
        static const char* lnc[] = {"sceLncUtilInitialize", "sceLncUtilLaunchApp", "sceLncUtilKillApp", "sceLncUtilSuspendApp", "sceLncUtilResumeApp"};
        static const char* inst[] = {"sceAppInstUtilInitialize", "sceAppInstUtilInstallByPackage", "sceAppInstUtilAppInstallTitleDir", "sceAppInstUtilTerminate"};
        std::string lm, im;
        for (const char* n : lnc) if (!ConsoleIO::sony_function_present(0, n)) lm += (lm.empty() ? "" : ", ") + std::string(n);
        for (const char* n : inst) if (!ConsoleIO::sony_function_present(1, n)) im += (im.empty() ? "" : ", ") + std::string(n);
        add("launch / close games (libSceSystemService)", lm.empty(), lm.empty() ? "5 functions found" : "missing: " + lm);
        const bool title_dir_missing = im == "sceAppInstUtilAppInstallTitleDir";
        add("PKG install (libSceAppInstUtil)", im.empty() || title_dir_missing, im.empty() ? "4 functions found" : title_dir_missing ? "3 of 4 found; install-from-folder is optional" : "missing: " + im);
        if (title_dir_missing) out.push_back({"install from an app folder (information)", "INFO", "sceAppInstUtilAppInstallTitleDir not available on this firmware; the daemon reports it as unavailable"});
    }
    {   // sensors
        int t = -1, c = -1;
        int r1 = sceKernelGetSocSensorTemperature(0, &t), r2 = sceKernelGetCpuTemperature(&c);
        add("temperature sensors", r1 == 0 && r2 == 0, "SoC " + std::to_string(t) + " C, CPU " + std::to_string(c) + " C");
    }
    {   // our own storage
        const char* p = "/data/ps5_mod_env/fwcheck.tmp";
        mkdir("/data/ps5_mod_env", 0755);
        bool ok = false;
        int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            const char msg[] = "fwcheck";
            ok = write(fd, msg, sizeof(msg)) == static_cast<ssize_t>(sizeof(msg));
            close(fd);
            char b[16] = {0};
            int rf = open(p, O_RDONLY);
            ok = ok && rf >= 0 && read(rf, b, sizeof(b)) == static_cast<ssize_t>(sizeof(msg)) && strcmp(b, "fwcheck") == 0;
            if (rf >= 0) close(rf);
            unlink(p);
        }
        add("write, read and delete under /data", ok, ok ? "ok" : "failed");
    }
    {   // servers
        const uint16_t ftp = FtpServer::instance().active_port();
        add("HTTP server (9500) answers", tcp_open(9500), "");
        add("FTP server answers", ftp != 0 && tcp_open(ftp), ftp ? "port " + std::to_string(ftp) : "not listening");
        add("binary stream server (9501) answers", tcp_open(9501), "");
    }
    {   // logs
        auto k = LogHub::instance().query(0, "klog", "", 20);
        add("kernel log is read", !k.empty(), std::to_string(k.size()) + " recent lines");
        add("kernel log reaches the crash watcher", LogHub::instance().klog_active() || !k.empty(), LogHub::instance().klog_active() ? "direct /dev/klog" : "through the shared log");
    }
    {   // installed apps
        int n = 0;
        if (DIR* d = opendir("/user/app")) {
            while (struct dirent* e = readdir(d)) if (e->d_name[0] != '.') ++n;
            closedir(d);
        }
        out.push_back({"installed apps in /user/app (information)", "INFO", std::to_string(n) + " entries"});
    }
}

// Part 2: a running game. Only a private page of the daemon's own is written.
static void run_game(const ProcInfo& g, std::vector<Check>& out) {
    auto add = [&](const std::string& n, bool ok, const std::string& d) { out.push_back({n, ok ? "PASS" : "FAIL", d}); };
    const pid_t pid = g.pid;
    MemEngine& me = MemEngine::instance();
    const uint64_t base = me.get_image_base(pid);
    add("game image base", base != 0, "0x" + hex_u64(base).substr(2));
    if (base) out.push_back({"ASLR of the game (information)", "INFO", hookpolicy::aslr_note(base)});
    auto vm = me.get_vm_map(pid);
    add("VM map of the game", vm.size() > 10, std::to_string(vm.size()) + " mappings");
    {
        unsigned char b[16] = {0};
        std::string e;
        bool ok = base != 0 && me.read_mem(pid, base, b, 16, e);
        char hx[40];
        snprintf(hx, sizeof(hx), "%02x%02x%02x%02x...", b[0], b[1], b[2], b[3]);
        add("read the game's memory (kernel path)", ok, ok ? std::string("first bytes ") + hx : e);
    }
    {
        uint32_t h = 0;
        bool hok = kdynlib_handle(pid, "libkernel.sprx", &h) == 0 || kdynlib_handle(pid, "libkernel_sys.sprx", &h) == 0;
        intptr_t op = hok ? kdynlib_dlsym(pid, h, "open") : 0;
        std::string prot = "n/a";
        for (const auto& v : vm) if (op > 0 && static_cast<uint64_t>(op) >= v.start && static_cast<uint64_t>(op) < v.end) { prot = (v.prot & 1) ? "readable" : "EXECUTE-ONLY (13-byte hook form)"; break; }
        add("game's libkernel: symbol lookup", op > 0, "open at 0x" + hex_u64(static_cast<uint64_t>(op)).substr(2));
        out.push_back({"game's libkernel text protection (information)", "INFO", prot});
    }
    // remote code execution and hooks on a private page (this is the part that depends on kstuff / ptrace)
    uint64_t cave = 0;
    std::string ec, eh;
    if (!me.alloc_private_trampoline(pid, 16384, cave, ec, eh)) {
        add("private executable page in the game", false, ec + ": " + eh);
        out.push_back({"remote call, hook (need the page above)", "SKIP", ""});
        return;
    }
    add("private executable page in the game", true, "0x" + hex_u64(cave).substr(2));
    const unsigned char fn[] = {0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3};   // mov eax, 42 ; ret
    std::string we;
    if (!me.write_mem_raw(pid, cave, fn, sizeof(fn), we)) {
        add("write code into the private page", false, we);
        return;
    }
    add("write code into the private page", true, "6 bytes");
    uint64_t args[6] = {0, 0, 0, 0, 0, 0}, ret = 0;
    bool call = me.remote_call(pid, cave, args, ret, ec, eh);
    add("remote call into the game (ptrace)", call && static_cast<uint32_t>(ret) == 42, call ? "returned " + std::to_string(static_cast<uint32_t>(ret)) : ec + ": " + eh);
    if (!call) { out.push_back({"hook on the private page", "SKIP", "needs the remote call"}); return; }
    HookEntry he;
    bool hk = me.install_hook(pid, "fwcheck", cave, false, "ret_int", 7, 0.0, he, ec, eh);
    uint64_t r2 = 0;
    bool c2 = hk && me.remote_call(pid, cave, args, r2, ec, eh);
    add("hook (ret_int) on the private page", hk && c2 && static_cast<uint32_t>(r2) == 7, hk ? (c2 ? "hooked function returned " + std::to_string(static_cast<uint32_t>(r2)) : ec) : ec + ": " + eh);
    if (hk) {
        std::string re, rh;
        bool rm = me.remove_hook(he.id, re, rh);
        uint64_t r3 = 0;
        bool c3 = rm && me.remote_call(pid, cave, args, r3, ec, eh);
        add("remove the hook, original code is back", rm && c3 && static_cast<uint32_t>(r3) == 42, rm ? "returned " + std::to_string(static_cast<uint32_t>(r3)) : re);
    }
}

// The likely cause of each failed check. Matched by the start of the check name.
static std::string cause_for(const std::string& name) {
    struct Row { const char* key; const char* cause; };
    static const Row rows[] = {
        {"firmware version", "The kernel did not report a firmware number: the jailbreak did not finish, or kernel access was not granted to the payload."},
        {"kernel memory path", "The kernel read/write primitive does not work for this payload: the jailbreak did not give it kernel access, or the kernel offsets of this firmware are missing or wrong in the ps5-payload-sdk the daemon was built with."},
        {"process list", "The kernel process list could not be read: the ps5-payload-sdk the daemon was built with has no correct kernel offsets for this firmware."},
        {"VM map", "The process memory map could not be read: kernel offsets for this firmware are missing or wrong in the ps5-payload-sdk the daemon was built with."},
        {"module handle", "Module lookup through the kernel failed: kernel offsets for this firmware are missing or wrong in the SDK. Plugin injection and hooks depend on it."},
        {"launch / close games", "Sony's launch library has other function names or is not loadable on this firmware, so launching and closing games from the daemon is not possible."},
        {"PKG install", "Sony's install library has other function names or is not loadable on this firmware, so installing a PKG from the daemon is not possible."},
        {"temperature", "The sensor functions are not available on this firmware. Only the temperature view is affected."},
        {"write, read and delete", "/data is not writable for the payload: the jailbreak did not grant file access to /data, or the disk is full."},
        {"HTTP server", "Port 9500 is already used or blocked: an older copy of the daemon or another payload is still running."},
        {"FTP server", "Port 1337 is already used: an older copy of the daemon or another FTP payload is still running."},
        {"binary stream server", "Port 9501 is already used: an older copy of the daemon is still running."},
        {"kernel log", "/dev/klog could not be opened on this firmware or is held by another program. Crash reports and the live kernel log are affected."},
        {"game image base", "The game's main module was not found: the game was still starting, or the module list of the game could not be read."},
        {"VM map of the game", "The game's memory map could not be read: kernel process offsets for this firmware are wrong in the SDK (see the kernel memory path result)."},
        {"read the game's memory", "Reading the game's memory failed: the game was still starting, or kernel offsets for this firmware are wrong."},
        {"game's libkernel", "Module lookup in the game failed: kernel offsets for this firmware are wrong (same cause as the module handle check)."},
        {"private executable page", "Allocating memory inside the game failed: the ptrace part (kstuff) is not loaded, or the loaded kstuff does not support this firmware."},
        {"write code into the private page", "Writing into the game failed: kstuff (ptrace) is not loaded, or does not support this firmware."},
        {"remote call", "Running code inside the game failed: kstuff (ptrace) is not loaded or does not support this firmware. Without it, memory read/write works but hooks, breakpoints, watchpoints and plugin injection do not."},
        {"hook (ret_int)", "The hook did not take effect although the remote call worked: the hook encoder needs a change for this firmware or game type. Needs a developer; please send this log."},
        {"remove the hook", "The original code was not restored after removing the hook. Needs a developer; please send this log."},
    };
    for (const auto& r : rows) if (name.compare(0, strlen(r.key), r.key) == 0) return r.cause;
    return "";
}

std::string FirmwareCheck::run(bool toast) {
    MutexGuard g(&mu_);
    std::vector<Check> checks;
    fwreport::Info info;
    const uint32_t fw = kernel_get_fw_version();
    char raw[16];
    snprintf(raw, sizeof(raw), "0x%08x", fw);
    info.fw_raw = raw;
    info.fw = fwreport::decode_fw(fw);
    info.version = PS5_MOD_ENV_VERSION;
    info.flavor = PS5_MOD_ENV_FLAVOR;
    char when[32];
    time_t now = time(nullptr);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M", gmtime(&now));
    info.when = std::string(when) + " UTC";

    checks.push_back({"firmware version", fw != 0 ? "PASS" : "FAIL", info.fw + " (raw " + info.fw_raw + ")"});
    run_system(checks);
    ProcInfo game;
    if (MemEngine::instance().get_active_game(game)) {
        info.game = game.title_id;
        info.game_kind = game.title_id.compare(0, 4, "CUSA") == 0 ? "PS4 (CUSA)" : game.title_id.compare(0, 4, "PPSA") == 0 ? "PS5 (PPSA)" : "other";
        run_game(game, checks);
    }
    for (auto& c : checks) if (c.status == "FAIL") c.cause = cause_for(c.name);
    text_ = fwreport::format_text(info, checks);
    summary_ = "firmware " + info.fw + ": " + fwreport::summary(checks);
    int fd = open(kReportPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        ssize_t w = write(fd, text_.data(), text_.size());
        (void)w;
        close(fd);
    }
    LogHub::instance().push("daemon", fwreport::count(checks).fail ? "WARN" : "INFO", "Firmware check: " + summary_);
    if (toast) notify_toast(fwreport::toast_text(info, checks));
    return text_;
}

void FirmwareCheck::tick(bool has_game, pid_t game_pid) {
#ifdef PS5_MOD_ENV_TESTER
    const uint64_t now = monotonic_ms();
    bool do_run = false;
    {
        MutexGuard g(&mu_);
        if (first_tick_ms_ == 0) first_tick_ms_ = now;
        if (!system_done_ && now - first_tick_ms_ > 15000) { system_done_ = true; do_run = true; }   // servers and loader have settled
        if (has_game) {
            if (game_pid != game_seen_pid_) { game_seen_pid_ = game_pid; game_seen_ms_ = now; }
            if (game_pid != game_done_pid_ && now - game_seen_ms_ > 25000) { game_done_pid_ = game_pid; do_run = true; }   // the loader needs a moment
        }
    }
    if (do_run) run(true);
#else
    (void)has_game; (void)game_pid;
    (void)first_tick_ms_; (void)system_done_; (void)game_done_pid_; (void)game_seen_pid_; (void)game_seen_ms_;
#endif
}

std::string FirmwareCheck::last_text() {
    MutexGuard g(&mu_);
    return text_;
}

std::string FirmwareCheck::last_summary() {
    MutexGuard g(&mu_);
    return summary_;
}

}  // namespace ps5mod
