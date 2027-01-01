// REST handlers: PATCH ENGINE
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
bool handle_patch(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && (req.path == "/patch/apply" || req.path == "/patch/probe")) {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::vector<uint8_t> orig_b, new_b;
        // A typing mistake in orig_hex must not switch off the check of the original bytes
        if (!hex_decode(jbody.str("orig_hex", ""), orig_b) || !hex_decode(jbody.str("new_hex", ""), new_b)) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "orig_hex and new_hex: pairs of hex digits");
            return true;
        }
        uint32_t probe_ms = (req.path == "/patch/probe") ? static_cast<uint32_t>(jbody.i64("probe_ms", 3000))
                                                         : static_cast<uint32_t>(jbody.i64("probe_ms", 0));
        PatchEntry pe;
        std::string ec, eh;
        if (!Injector::instance().apply_patch(pid, jbody.str("name", ""), jbody.u64("addr", 0),
                                              jbody.boolean("is_rva", true), orig_b, new_b,
                                              jbody.str("aob_fallback", ""), probe_ms, pe, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 400;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(pe.id) + ",\"addr\":" + json_str(hex_u64(pe.addr)) +
                            ",\"is_probe\":" + (pe.is_probe ? "true" : "false") + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/patch/rollback") {
        std::string ec, eh;
        if (!Injector::instance().rollback_patch(jbody.u64("id", 0), ec, eh)) {
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"rolled_back\":true}");
        return true;
    }
    if (req.method == "POST" && req.path == "/patch/rollback_all") {
        size_t n = Injector::instance().rollback_all(-1);
        resp.body = ok_resp("{\"rolled_back_count\":" + std::to_string(n) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/patch/clear_cache") {
        Injector::instance().clear_patch_cache();
        resp.body = ok_resp("{\"cleared\":true}");
        return true;
    }
    if (req.method == "GET" && req.path == "/patch/list") {
        auto list = Injector::instance().list_patches();
        std::string arr = "[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(list[i].id) + ",\"name\":" + json_str(list[i].name) +
                   ",\"addr\":" + json_str(hex_u64(list[i].addr)) + ",\"active\":" + (list[i].active ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"patches\":" + arr + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/patch/load_xml") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::vector<std::string> names;
        const JsonVal* nv = jbody.get("names");
        bool have_names = nv && nv->type == JsonVal::Array;
        if (have_names) for (const auto& e : nv->aval) if (e.type == JsonVal::String) names.push_back(e.sval);
        std::string tid = jbody.str("title_id", "");
        if (tid.empty()) { ProcInfo g; if (MemEngine::instance().get_process_info(pid, g)) tid = g.title_id; }
        size_t applied = 0;
        std::string report, ec, eh;
        if (!Injector::instance().load_xml_prospero(pid, tid, have_names ? &names : nullptr, applied, report, ec, eh)) {
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp(report);
        return true;
    }
    if (req.method == "GET" && req.path == "/patch/xml_list") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string tid = req.params.count("title_id") ? req.params.at("title_id") : "";
        ProcInfo g;
        std::string ver;
        if (MemEngine::instance().get_process_info(pid, g)) { ver = g.app_ver; if (tid.empty()) tid = g.title_id; }
        if (req.params.count("app_ver")) ver = req.params.at("app_ver");
        resp.body = ok_resp(Injector::instance().xml_list_json(tid, ver));
        return true;
    }
    if (req.method == "POST" && req.path == "/patch/xml_enable") {
        std::string err;
        if (!Injector::instance().xml_set_enabled(jbody.str("title_id", ""), jbody.str("name", ""),
                                                  jbody.boolean("enabled", true), err)) {
            resp.body = err_resp("E_INVALID_ARG", err);
            return true;
        }
        resp.body = ok_resp("{\"saved\":true}");
        return true;
    }
    return false;
}

} // namespace ps5mod
