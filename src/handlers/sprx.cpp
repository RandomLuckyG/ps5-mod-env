// REST handlers: SPRX INJECTOR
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
bool handle_sprx(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/sprx/inject") {
        pid_t pid = resolve_pid_arg(jbody, req);
        InjectedModule mod;
        std::string ec, eh, sce_error;
        // manual_map: true = map it ourselves, false = system loader only, absent = system loader, then the mapper
        const bool manual = jbody.boolean("manual_map", false);
        const bool system_only = jbody.has("manual_map") && !manual;
        if (!Injector::instance().inject_sprx(pid, jbody.str("path", ""), manual, system_only, mod, ec, eh, sce_error)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED" || ec == "E_PATH_FORBIDDEN") ? 403 : 500;
            resp.body = err_resp(ec, eh, sce_error.empty() ? std::string() : "{\"sce_error\":" + json_str(sce_error) + "}");
            return true;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(mod.id) + ",\"method\":" + json_str(mod.method) +
                            ",\"handle\":" + std::to_string(mod.handle) +
                            ",\"base\":" + json_str(hex_u64(mod.base_addr)) +
                            ",\"healthy_500ms\":" + (mod.healthy_500ms ? "true" : "false") + "}");
        return true;
    }

    if (req.method == "GET" && req.path == "/sprx/list") {
        auto mods = Injector::instance().list_injected();
        std::string arr = "[";
        for (size_t i = 0; i < mods.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(mods[i].id) + ",\"path\":" + json_str(mods[i].path) +
                   ",\"method\":" + json_str(mods[i].method) + ",\"healthy_3000ms\":" +
                   (mods[i].healthy_3000ms ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"modules\":" + arr + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
