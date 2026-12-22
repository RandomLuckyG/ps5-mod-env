// REST handlers: PROCESS & VM_MAP
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"
#include "selftest.hpp"
#include "ftp_server.hpp"
#include "webui.hpp"
#include <signal.h>
#include <ps5/kernel.h>
#include <map>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <regex.h>

namespace ps5mod {

// Returns true when it answered the request (resp is filled in), false when the route is not one of its own.
bool handle_proc(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/proc/list") {
        auto procs = MemEngine::instance().list_processes();
        std::string arr = "[";
        for (size_t i = 0; i < procs.size(); ++i) {
            if (i) arr += ",";
            arr += proc_to_json(procs[i]);
        }
        arr += "]";
        resp.body = ok_resp("{\"processes\":" + arr + "}");
        return true;
    }
    if (req.method == "GET" && req.path == "/proc/active") {
        ProcInfo g;
        if (!MemEngine::instance().get_active_game(g)) {
            resp.body = err_resp("E_NO_ACTIVE_GAME", "No active PPSA*/CUSA* game process found");
            return true;
        }
        resp.body = ok_resp(proc_to_json(g));
        return true;
    }
    if (req.method == "GET" && req.path == "/proc/vmmap") {
        pid_t pid = resolve_pid_arg(jbody, req);
        auto vmas = MemEngine::instance().get_vm_map(pid);
        std::string arr = "[";
        for (size_t i = 0; i < vmas.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"start\":" + json_str(hex_u64(vmas[i].start)) +
                   ",\"end\":" + json_str(hex_u64(vmas[i].end)) +
                   ",\"size\":" + std::to_string(vmas[i].end - vmas[i].start) +
                   ",\"prot\":" + std::to_string(vmas[i].prot) +
                   ",\"type\":" + std::to_string(vmas[i].type) +
                   ",\"name\":" + json_str(vmas[i].name) + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"vmas\":" + arr + "}");
        return true;
    }
    if (req.method == "GET" && req.path == "/proc/modules") {
        pid_t pid = resolve_pid_arg(jbody, req);
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"modules\":" +
                            MemEngine::instance().list_modules_json(pid) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/proc/dlsym") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = 0;
        std::string err;
        if (!MemEngine::instance().resolve_module_symbol(
                pid, jbody.str("module", "libkernel.sprx"), jbody.str("symbol", ""),
                jbody.boolean("is_nid", false), addr, err)) {
            resp.body = err_resp("E_DLSYM", err);
            return true;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"addr\":" + json_str(hex_u64(addr)) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/mem/dissect") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        bool ok = false;
        std::string err;
        std::string data = MemEngine::instance().dissect_struct_json(
            pid, addr, static_cast<size_t>(jbody.u64("size", 256)), jbody.boolean("diff_prev", false), ok, err);
        resp.body = ok ? ok_resp(data) : err_resp("E_MEM_READ", err);
        return true;
    }
    return false;
}

} // namespace ps5mod
