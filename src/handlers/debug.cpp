// REST handlers: DEBUGGER CONTROLS (PAUSE / RESUME / REGS / STEP)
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
bool handle_debug(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/debug/pause") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string ec, eh;
        if (!MemEngine::instance().debug_pause(pid, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"paused\":true,\"pid\":" + std::to_string(pid) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/debug/resume") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string ec, eh;
        if (!MemEngine::instance().debug_resume(pid, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"resumed\":true,\"pid\":" + std::to_string(pid) + "}");
        return true;
    }
    if (req.method == "GET" && req.path == "/debug/regs") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_regs_json(pid, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp(out_j);
        return true;
    }
    if (req.method == "POST" && req.path == "/debug/step") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_step_json(pid, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp(out_j);
        return true;
    }
    if (req.method == "GET" && req.path == "/debug/threads") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_threads_json(pid, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp(out_j);
        return true;
    }
    if (req.method == "GET" && req.path == "/debug/backtrace") {
        pid_t pid = resolve_pid_arg(jbody, req);
        int32_t lwpid = req.params.count("lwpid") ? atoi(req.params.at("lwpid").c_str()) : 0;
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_backtrace_json(pid, lwpid, 16, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp(out_j);
        return true;
    }
    if (req.method == "POST" && req.path == "/debug/bp") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_sw_breakpoint(
                pid, jbody.u64("addr", 0), jbody.boolean("is_rva", true),
                static_cast<uint32_t>(jbody.i64("timeout_ms", 4000)), out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp(out_j);
        return true;
    }
    if (req.method == "GET" && req.path == "/proc/files") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string files = MemEngine::instance().list_open_files_json(pid);
        if (files.empty()) {
            resp.body = err_resp("E_UNSUPPORTED", "Could not read the process file table");
            return true;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"files\":" + files + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
