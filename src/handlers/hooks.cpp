// REST handlers: INLINE HOOK MANAGER
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "plugin_service.hpp"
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
bool handle_hooks(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/plugin_hooks/status") {
        resp.body = ok_resp(PluginHooks::instance().status_json());
        return true;
    }
    if (req.method == "POST" && req.path == "/plugin_hooks/clear") {
        resp.body = ok_resp("{\"removed\":" + std::to_string(PluginHooks::instance().clear()) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/hook/install") {
        pid_t pid = resolve_pid_arg(jbody, req);
        HookEntry he;
        std::string ec, eh;
        if (!MemEngine::instance().install_hook(
                pid, jbody.str("name", ""), jbody.u64("addr", 0), jbody.boolean("is_rva", true),
                jbody.str("mode", "detour"), jbody.u64("detour", jbody.u64("value", 0)),
                jbody.f64("float_val", 0.0), he, ec, eh, jbody.boolean("allow_unknown_prologue", false))) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 400;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(he.id) + ",\"name\":" + json_str(he.name) +
                            ",\"mode\":" + json_str(he.mode) +
                            ",\"target\":" + json_str(hex_u64(he.target_addr)) +
                            ",\"trampoline\":" + json_str(hex_u64(he.trampoline_addr)) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/hook/remove") {
        std::string ec, eh;
        if (!MemEngine::instance().remove_hook(jbody.u64("id", 0), ec, eh)) {
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"removed\":true}");
        return true;
    }
    if (req.method == "GET" && req.path == "/hook/list") {
        auto list = MemEngine::instance().list_hooks();
        std::string arr = "[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(list[i].id) + ",\"name\":" + json_str(list[i].name) +
                   ",\"mode\":" + json_str(list[i].mode) +
                   ",\"target\":" + json_str(hex_u64(list[i].target_addr)) +
                   ",\"trampoline\":" + json_str(hex_u64(list[i].trampoline_addr)) +
                   ",\"active\":" + (list[i].active ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"hooks\":" + arr + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
