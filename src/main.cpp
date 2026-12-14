#include "common.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "console_io.hpp"
#include "ftp_server.hpp"
#include "net_server.hpp"

#include <signal.h>
#include <ps5/klog.h>

static std::atomic<bool> g_shutdown{false};

static void on_signal(int sig) {
    (void)sig;
    g_shutdown.store(true);
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    klog_puts("[ps5_mod_env] Starting standalone PS5 modding daemon v" PS5_MOD_ENV_VERSION);

    ps5mod::LogHub::instance().start();
    ps5mod::SafetyGuard::instance().init();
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
    ps5mod::notify_toast(ready_msg);

    while (!g_shutdown.load()) {
        usleep(250000);
    }

    ps5mod::LogHub::instance().push("daemon", "INFO", "Shutting down cleanly...");
    ps5mod::NetServer::instance().stop();
    ps5mod::FtpServer::instance().stop();
    ps5mod::ConsoleIO::instance().stop();
    ps5mod::Injector::instance().stop();
    ps5mod::MemEngine::instance().stop();
    ps5mod::LogHub::instance().stop();
    return 0;
}
