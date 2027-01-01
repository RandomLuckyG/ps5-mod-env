#include "plugin_service.hpp"

#include <dirent.h>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "injector.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "safety.hpp"

namespace ps5mod {

static const char* kDir = "/data/ps5_mod_env/plugin_requests";

PluginHooks& PluginHooks::instance() {
    static PluginHooks inst;
    return inst;
}

void PluginHooks::answer(int32_t pid, uint32_t seq, const std::string& text) {
    const std::string path = std::string(kDir) + "/" + plughook::result_name(pid, seq);
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    ssize_t w = write(fd, text.data(), text.size());   // one write: the plugin reads a complete answer or nothing
    (void)w;
    close(fd);
    chmod(path.c_str(), 0666);
}

static bool plugin_registered(pid_t pid) {
    for (const auto& m : Injector::instance().list_injected()) {
        if (m.pid == pid) return true;
    }
    return false;
}

void PluginHooks::handle_file(const std::string& name) {
    int32_t pid = 0;
    uint32_t seq = 0;
    if (!plughook::parse_request_name(name, pid, seq)) return;   // not ours: left alone
    const std::string path = std::string(kDir) + "/" + name;

    // Only a process that this daemon injected a plugin into may ask for hooks: a stray file does nothing.
    if (!plugin_registered(pid) || !MemEngine::instance().is_process_alive(pid)) {
        unlink(path.c_str());
        ++refused_;
        LogHub::instance().push("daemon", "WARN", "Plugin hook request " + name + " ignored: no plugin of this daemon in that process");
        return;
    }
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return;
    if (!SafetyGuard::instance().config().plugin_hooks) {   // off: say so, so the plugin gets PS5MOD_E_UNSUPPORTED, not a timeout
        unlink(path.c_str());
        answer(pid, seq, plughook::answer_err("disabled"));
        ++refused_;
        return;
    }
    if (static_cast<size_t>(st.st_size) > plughook::kMaxRequestBytes) {
        unlink(path.c_str());
        answer(pid, seq, plughook::answer_err("invalid"));
        ++refused_;
        return;
    }
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return;
    char buf[plughook::kMaxRequestBytes + 1];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    plughook::Request rq;
    std::string perr;
    if (!plughook::parse_request(std::string(buf, static_cast<size_t>(n)), rq, perr)) {
        if (perr == "incomplete" && time(nullptr) - st.st_mtime < 60) return;   // still being written: try again next tick
        unlink(path.c_str());
        answer(pid, seq, plughook::answer_err("invalid"));
        ++refused_;
        return;
    }
    unlink(path.c_str());
    ++handled_;

    if (rq.op == plughook::Request::Remove) {
        if (!owners_.owns(pid, rq.id)) {
            answer(pid, seq, plughook::answer_err("invalid"));   // not your hook
            ++refused_;
            return;
        }
        std::string ec, eh;
        if (!MemEngine::instance().remove_hook(rq.id, ec, eh)) {
            last_error_ = ec + ": " + eh;
            answer(pid, seq, plughook::answer_err("failed"));
            return;
        }
        owners_.forget(pid, rq.id);
        LogHub::instance().push("daemon", "INFO", "Plugin hook " + std::to_string(rq.id) + " removed by plugin in PID " + std::to_string(pid));
        answer(pid, seq, plughook::answer_ok(rq.id));
        return;
    }

    if (!owners_.can_add(pid)) {
        answer(pid, seq, plughook::answer_err("invalid"));
        ++refused_;
        return;
    }
    ProcInfo pi;
    if (!MemEngine::instance().get_process_info(pid, pi) || rq.rva + 11 > pi.image_size) {
        answer(pid, seq, plughook::answer_err("invalid"));   // the address is not inside the game image
        ++refused_;
        return;
    }
    HookEntry he;
    std::string ec, eh;
    if (!MemEngine::instance().install_hook(pid, "plugin", rq.rva, true, "ret_int", static_cast<uint64_t>(rq.value), 0.0, he, ec, eh)) {
        last_error_ = ec + ": " + eh;
        LogHub::instance().push("daemon", "WARN", "Plugin hook refused (" + ec + "): " + eh);
        answer(pid, seq, plughook::answer_err(ec == "E_SYS_PROC_LOCKED" || ec == "E_WRITE_FORBIDDEN" ? "refused" : "failed"));
        ++refused_;
        return;
    }
    owners_.add(pid, he.id);
    LogHub::instance().push("daemon", "INFO", "Plugin hook " + std::to_string(he.id) + " installed for PID " + std::to_string(pid) +
                            " at RVA " + hex_u64(rq.rva));
    answer(pid, seq, plughook::answer_ok(he.id));
}

void PluginHooks::poll() {
    MutexGuard g(&mu_);
    if (!dir_ready_) {   // always: the game process (another user) cannot create it, and a disabled daemon still has to answer "disabled"
        mkdir("/data/ps5_mod_env", 0755);
        mkdir(kDir, 0777);
        chmod(kDir, 0777);
        dir_ready_ = true;
    }
    DIR* d = opendir(kDir);
    if (!d) return;
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (names.size() < 256) names.push_back(n);
    }
    closedir(d);
    size_t handled = 0;
    const time_t now = time(nullptr);
    for (const auto& n : names) {
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".res") == 0) {   // answers nobody picked up: drop after a minute
            struct stat st{};
            const std::string p = std::string(kDir) + "/" + n;
            if (stat(p.c_str(), &st) == 0 && now - st.st_mtime > 60) unlink(p.c_str());
            continue;
        }
        if (handled >= plughook::kMaxRequestsPerTick) break;   // rate limit: the rest waits for the next tick
        ++handled;
        handle_file(n);
    }
}

size_t PluginHooks::clear_locked() {
    size_t removed = 0;
    for (int32_t pid : owners_.pids()) {
        for (uint64_t id : owners_.take_all(pid)) {
            std::string ec, eh;
            if (MemEngine::instance().remove_hook(id, ec, eh)) ++removed;
        }
    }
    return removed;
}

size_t PluginHooks::clear() {
    MutexGuard g(&mu_);
    return clear_locked();
}

void PluginHooks::on_game_exited() {
    MutexGuard g(&mu_);
    if (owners_.pids().empty()) return;
    size_t n = clear_locked();
    LogHub::instance().push("daemon", "INFO", "Game exited: dropped " + std::to_string(n) + " plugin hook record(s)");
}

std::string PluginHooks::status_json() {
    MutexGuard g(&mu_);
    std::string plugins = "[";
    bool first = true;
    for (int32_t pid : owners_.pids()) {
        if (!first) plugins += ",";
        first = false;
        plugins += "{\"pid\":" + std::to_string(pid) + ",\"hooks\":[";
        auto ids = owners_.ids(pid);
        for (size_t i = 0; i < ids.size(); ++i) plugins += (i ? "," : "") + std::to_string(ids[i]);
        plugins += "]}";
    }
    plugins += "]";
    return std::string("{\"enabled\":") + (SafetyGuard::instance().config().plugin_hooks ? "true" : "false") +
           ",\"handled\":" + std::to_string(handled_) + ",\"refused\":" + std::to_string(refused_) +
           ",\"max_hooks_per_plugin\":" + std::to_string(plughook::kMaxHooksPerPlugin) +
           ",\"plugins\":" + plugins + ",\"last_error\":" + json_str(last_error_) + "}";
}

}  // namespace ps5mod
