// REST handlers: WATCHPOINTS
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
bool handle_watch(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/watchpoint/set") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        std::vector<WatchpointHit> hits;
        std::string ec, eh;
        if (!MemEngine::instance().set_watchpoint(pid, addr, static_cast<int>(jbody.i64("size", 4)),
                                                  jbody.str("access", "write"),
                                                  static_cast<uint32_t>(jbody.i64("timeout_ms", 4000)),
                                                  hits, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        std::string arr = "[";
        for (size_t i = 0; i < hits.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"lwpid\":" + std::to_string(hits[i].lwpid) +
                   ",\"rip\":" + json_str(hex_u64(hits[i].rip)) +
                   ",\"rva\":" + json_str(hex_u64(hits[i].rva)) +
                   ",\"insn_hex\":" + json_str(hits[i].insn_hex) +
                   ",\"rax\":" + json_str(hex_u64(hits[i].rax)) +
                   ",\"rdi\":" + json_str(hex_u64(hits[i].rdi)) +
                   ",\"rsi\":" + json_str(hex_u64(hits[i].rsi)) +
                   ",\"rdx\":" + json_str(hex_u64(hits[i].rdx)) +
                   ",\"xmm_f32\":[";
            for (int xi = 0; xi < 8; ++xi) {
                if (xi) arr += ",";
                char fb[24];
                snprintf(fb, sizeof(fb), "%.4f", hits[i].xmm_f32[xi]);
                arr += fb;
            }
            arr += "]}";
        }
        arr += "]";
        resp.body = ok_resp("{\"cleaned_dr\":true,\"hits\":" + arr + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/watchpoint/clear") {
        pid_t pid = resolve_pid_arg(jbody, req);
        bool ok = MemEngine::instance().clear_all_watchpoints(pid);
        resp.body = ok_resp("{\"cleared\":" + std::string(ok ? "true" : "false") + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
