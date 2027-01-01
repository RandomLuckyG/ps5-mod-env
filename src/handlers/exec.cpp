// REST handlers: PRIVATE TRAMPOLINE CAVE & REMOTE CALL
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
bool handle_exec(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/exec/alloc_cave") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = 0;
        std::string ec, eh;
        if (!MemEngine::instance().alloc_private_trampoline(pid, static_cast<size_t>(jbody.u64("size", 16384)), addr, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"addr\":" + json_str(hex_u64(addr)) + ",\"private_trampoline\":true}");
        return true;
    }

    if (req.method == "POST" && req.path == "/exec/call") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t fn = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        uint64_t args[6]{};
        if (const JsonVal* a = jbody.get("args"); a && a->type == JsonVal::Array) {
            for (size_t i = 0; i < std::min<size_t>(6, a->aval.size()); ++i) {
                if (!a->aval[i].as_u64(args[i])) {       // never call the game's code with a guessed 0
                    resp.status = 400;
                    resp.body = err_resp("E_INVALID_ARG", "args: numbers, or text such as \"0x1F00\"");
                    return true;
                }
            }
        }
        uint64_t ret = 0;
        std::string ec, eh, fault;
        if (!MemEngine::instance().remote_call(pid, fn, args, ret, ec, eh, &fault)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh, fault.empty() ? "{}" : fault);
            return true;
        }
        resp.body = ok_resp("{\"ret\":" + json_str(hex_u64(ret)) + "}");
        return true;
    }

    if (req.method == "GET" && req.path == "/exec/log") {
        auto logs = MemEngine::instance().get_call_log(64);
        std::string arr = "[";
        for (size_t i = 0; i < logs.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"ts_ms\":" + std::to_string(logs[i].ts_ms) + ",\"pid\":" + std::to_string(logs[i].pid) +
                   ",\"fn\":" + json_str(hex_u64(logs[i].fn_addr)) + ",\"ret\":" + json_str(hex_u64(logs[i].ret)) +
                   ",\"ok\":" + (logs[i].ok ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"calls\":" + arr + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
