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
    if (req.method == "POST" && req.path == "/proc/dlsym/batch") {
        // {"symbols":["a","b"], "modules":["libkernel.sprx",...]}: modules are tried in order for every symbol
        const JsonVal* syms = jbody.get("symbols");
        if (!syms || syms->type != JsonVal::Array || syms->aval.empty() || syms->aval.size() > 2048) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "symbols: array of 1 to 2048 names required");
            return true;
        }
        std::vector<std::string> modules;
        if (const JsonVal* m = jbody.get("modules"); m && m->type == JsonVal::Array) {
            for (const auto& e : m->aval) {
                if (e.type == JsonVal::String && modules.size() < 64) modules.push_back(e.sval);
            }
        }
        if (modules.empty()) modules.push_back(jbody.str("module", "libkernel.sprx"));
        const pid_t pid = resolve_pid_arg(jbody, req);
        const bool is_nid = jbody.boolean("is_nid", false);
        const uint64_t t0 = monotonic_ms();
        std::map<std::string, uint64_t> found;
        std::vector<std::string> pending;
        for (const auto& e : syms->aval) {
            if (e.type == JsonVal::String && !e.sval.empty()) pending.push_back(e.sval);
        }
        for (int pass = 0; pass < 3 && !pending.empty(); ++pass) {
            if (pass) usleep(50000);  // a lookup can miss while the game is changing its module list
            std::vector<std::string> still;
            for (const std::string& name : pending) {
                uint64_t addr = 0;
                std::string err;
                bool ok = false;
                for (const std::string& mod : modules) {
                    ok = MemEngine::instance().resolve_module_symbol(pid, mod, name, is_nid, addr, err);
                    if (ok) break;
                }
                if (ok) found[name] = addr;
                else still.push_back(name);
            }
            pending.swap(still);
        }
        std::string resolved = "{", missing = "[";
        for (const auto& kv : found) {
            if (resolved.size() > 1) resolved += ",";
            resolved += json_str(kv.first) + ":" + json_str(hex_u64(kv.second));
        }
        for (const std::string& name : pending) {
            if (missing.size() > 1) missing += ",";
            missing += json_str(name);
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"resolved\":" + resolved + "},\"missing\":" +
                            missing + "],\"elapsed_ms\":" + std::to_string(monotonic_ms() - t0) + "}");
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
