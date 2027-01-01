#include <sys/stat.h>
#include "kmem_lock.hpp"
#include "common.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "console_io.hpp"
#include "pad_macro.hpp"
#include "ftp_server.hpp"
#include "net_server.hpp"
#include "handlers/handlers.hpp"
#include "net_watch.hpp"
#include <ifaddrs.h>

#include <signal.h>
#include <sys/types.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/syscall.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ps5/klog.h>
#include <ps5/kernel.h>

static std::atomic<bool> g_shutdown{false};

static void on_signal(int sig) {
    (void)sig;
    g_shutdown.store(true);
}

// Process name shown in Active Processes / Payload Manager. The ".elf" suffix is required for Payload
// Manager to list it; ki_comm holds at most 19 characters. SYS_thr_set_name with thread -1 renames the
// whole process on the PS5 (same call elfldr and other payloads use).
static constexpr char kProcessName[] = "ps5modenv.elf";
static_assert(sizeof(kProcessName) - 1 <= 19, "ki_comm holds at most 19 characters");

static int set_process_name() {
    return static_cast<int>(::syscall(SYS_thr_set_name, -1, kProcessName));
}

// Another running instance of this daemon (e.g. one wedged by a long operation), by process name.
// Uses the PS5 kinfo_proc layout: ki_pid at offset 72, ki_comm at offset 447.
static pid_t find_other_instance_pid() {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    if (sysctl(mib, 4, nullptr, &sz, nullptr, 0) != 0 || sz == 0) return -1;
    std::vector<uint8_t> buf(sz + 4096);
    size_t actual = buf.size();
    if (sysctl(mib, 4, buf.data(), &actual, nullptr, 0) != 0) return -1;
    pid_t self = getpid();
    size_t off = 0;
    while (off + sizeof(int) <= actual) {
        int ss = 0;
        memcpy(&ss, buf.data() + off, sizeof(ss));
        if (ss <= 0 || off + static_cast<size_t>(ss) > actual) break;
        if (static_cast<size_t>(ss) >= 447 + 20) {
            pid_t pid = 0;
            char comm[20] = {};
            memcpy(&pid, buf.data() + off + 72, sizeof(pid));
            memcpy(comm, buf.data() + off + 447, sizeof(comm) - 1);
            if (pid > 1 && pid != self && strcmp(comm, kProcessName) == 0) return pid;
        }
        off += static_cast<size_t>(ss);
    }
    return -1;
}

// The console's non-loopback IPv4 addresses.
static std::vector<std::string> local_addresses() {
    std::vector<std::string> out;
    struct ifaddrs* ifa = nullptr;
    if (getifaddrs(&ifa) != 0 || !ifa) return out;
    for (struct ifaddrs* p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        char buf[INET_ADDRSTRLEN] = {0};
        const struct sockaddr_in* sin = reinterpret_cast<const struct sockaddr_in*>(p->ifa_addr);
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) out.push_back(buf);
    }
    freeifaddrs(ifa);
    return out;
}

// Does the daemon answer on its own HTTP port? (loopback, GET /health, 2 s)
static bool probe_self(uint16_t port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    struct timeval tv{2, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = false;
    if (connect(s, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) == 0) {
        const char rq[] = "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        char buf[64];
        ok = send(s, rq, sizeof(rq) - 1, 0) > 0 && recv(s, buf, sizeof(buf), 0) > 0;
    }
    close(s);
    return ok;
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    // Elevate daemon privileges cleanly on startup for /dev/klog, ptrace, and libScePad/MBus
    {
        pid_t me = getpid();
        static const uint8_t kCaps[16] = {
            0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff
        };
        kernel_set_ucred_uid(me, 0);
        kernel_set_ucred_authid(me, 0x4800000000010003ULL);
        kernel_set_ucred_caps(me, kCaps);
    }

    klog_puts("[ps5_mod_env] Starting standalone PS5 modding daemon v" PS5_MOD_ENV_VERSION " (" PS5_MOD_ENV_FLAVOR " build)");

    ps5mod::LogHub::instance().start();
    int name_rc = set_process_name();
    ps5mod::LogHub::instance().push("daemon", "INFO", std::string("Process name set to ") + kProcessName + " (rc=" + std::to_string(name_rc) + ")");
    ps5mod::SafetyGuard::instance().init();

    // Replace a previously loaded instance instead of shifting to other ports.
    {
        const auto& c0 = ps5mod::SafetyGuard::instance().config();
        int s = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(c0.http_port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        struct timeval tv{2, 0};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        if (s >= 0 && connect(s, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) == 0) {
            std::string rq = "POST /daemon/exit HTTP/1.1\r\nHost: 127.0.0.1\r\nX-API-Key: " + c0.api_key +
                             "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(s, rq.data(), rq.size(), 0);
            char tmp[256];
            while (recv(s, tmp, sizeof(tmp), 0) > 0) {}
            for (int i = 0; i < 20; i++) usleep(250000); // let the old instance release :9500/:9501/:1337
            // Still answering (an old build that refused the exit request, e.g. with require_challenge): stop it by force.
            int s2 = socket(AF_INET, SOCK_STREAM, 0);
            if (s2 >= 0 && connect(s2, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) == 0) {
                pid_t stale = find_other_instance_pid();
                if (stale > 1) {
                    ps5mod::LogHub::instance().push("daemon", "WARN", "Old instance ignored the exit request: killing pid " + std::to_string(stale));
                    kill(stale, SIGKILL);
                    for (int i = 0; i < 8; i++) usleep(250000);
                }
            }
            if (s2 >= 0) close(s2);
        } else {
            // Nothing answered on the HTTP port: an older instance may still be alive but wedged.
            pid_t stale = find_other_instance_pid();
            if (stale > 1) {
                kill(stale, SIGKILL);
                for (int i = 0; i < 8; i++) usleep(250000);
            }
        }
        if (s >= 0) close(s);
    }
    ps5mod::MemEngine::instance().scan_cleanup_dir();  // leftover scan snapshots from a previous run
    // Plugins run inside the game process and may not be able to create directories there: make the log folder
    // from the daemon, writable for the game's user. (Whether a game may write to it is checked on the console.)
    mkdir("/data/ps5_mod_env", 0755);
    mkdir("/data/ps5_mod_env/plugin_logs", 0777);
    chmod("/data/ps5_mod_env/plugin_logs", 0777);
    ps5mod::mods_recover_at_start();  // undo/finish a mod install that a crash interrupted (no-op when there is none)
    ps5mod::MemEngine::instance().start();
    ps5mod::Injector::instance().start();
    ps5mod::ConsoleIO::instance().start();
    ps5mod::FtpServer::instance().start(1337);

    const auto& cfg = ps5mod::SafetyGuard::instance().config();
    if (!ps5mod::NetServer::instance().start(cfg.http_port, cfg.bin_port)) {
        ps5mod::LogHub::instance().push("daemon", "ERROR", "Failed to start NetServer");
        klog_puts("[ps5_mod_env] ERROR: NetServer failed to bind");
        return 1;
    }

    std::string ready_msg = "ps5_mod_env v" PS5_MOD_ENV_VERSION " ready HTTP:" +
                            std::to_string(ps5mod::NetServer::instance().active_http_port()) +
                            " FTP:" + std::to_string(ps5mod::FtpServer::instance().active_port());
    ps5mod::LogHub::instance().push("daemon", "INFO", ready_msg);
    ps5mod::notify_toast("ps5_mod_env v" PS5_MOD_ENV_VERSION "\nReady | HTTP:" +
                         std::to_string(ps5mod::NetServer::instance().active_http_port()) +
                         " | FTP:" + std::to_string(ps5mod::FtpServer::instance().active_port()) + "\nBy RandomLuckyG");
    // The PS5 decides how long a notification stays, so the one with the address and the PIN is shown three times (main
    // loop below). Only on the screen, never in the log.
    int pin_toasts = 0;

    // Network watch: when the console changes network, loses it and gets it back, or the daemon stops answering on its
    // own port, the listening sockets are closed and opened again (same ports), so the daemon is reachable on the
    // new network without a restart. Decision logic: net_watch.hpp (unit-tested).
    ps5mod::NetWatch net_watch;
    uint64_t tick_ms = 0;
    int ticks = 0;
    while (!g_shutdown.load()) {
        usleep(250000);
        tick_ms += 250;
        if (pin_toasts < 3 && tick_ms >= 4500u * (pin_toasts + 1)) {
            ++pin_toasts;
            const auto ips = ps5mod::normalize_addresses(local_addresses());
            ps5mod::notify_toast("ps5_mod_env WebUI\n" +
                                 (ips.empty() ? std::string() : "http://" + ips.front() + ":" +
                                  std::to_string(ps5mod::NetServer::instance().active_http_port()) + "\n") +
                                 "PIN: " + ps5mod::SafetyGuard::instance().config().api_key);
        }
        if (++ticks < 8) continue;   // every 2 s
        ticks = 0;
        const uint16_t http_port = ps5mod::NetServer::instance().active_http_port();
        std::vector<std::string> addrs = local_addresses();
        if (net_watch.tick(addrs, probe_self(http_port), static_cast<int64_t>(tick_ms))) {
            std::string now_addr;
            for (const auto& a : ps5mod::normalize_addresses(addrs)) now_addr += (now_addr.empty() ? "" : ", ") + a;
            ps5mod::LogHub::instance().push("daemon", "WARN", "Network changed or the daemon stopped answering: reopening the servers (addresses: " + now_addr + ")");
            ps5mod::NetServer::instance().stop();
            ps5mod::FtpServer::instance().stop();
            ps5mod::FtpServer::instance().start(1337);
            const auto& c1 = ps5mod::SafetyGuard::instance().config();
            if (ps5mod::NetServer::instance().start(c1.http_port, c1.bin_port)) {
                ps5mod::notify_toast("ps5_mod_env reachable at " + now_addr + " (network changed)");
            } else {
                ps5mod::LogHub::instance().push("daemon", "ERROR", "could not reopen the servers; will try again");
            }
        }
    }

    ps5mod::LogHub::instance().push("daemon", "INFO", "Shutting down cleanly...");
    ps5mod::NetServer::instance().stop();
    ps5mod::FtpServer::instance().stop();
    ps5mod::PadMacro::instance().stop();   // closes the virtual pad
    ps5mod::ConsoleIO::instance().stop();
    ps5mod::Injector::instance().stop();
    ps5mod::MemEngine::instance().stop();
    ps5mod::LogHub::instance().stop();
    // Do not leave while a request thread is inside a kernel access: the process would end with switched credentials or a
    // half-used kernel channel. The lock is kept until the end; after 3 s (a read that hangs) leave anyway.
    for (int i = 0; i < 300 && pthread_mutex_trylock(ps5mod::KMemLock::mu()) != 0; ++i) usleep(10000);
    return 0;
}
