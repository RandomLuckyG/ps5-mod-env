// REST handlers: AI CONTROL PLANE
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
bool handle_ai(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/ai/capabilities") {
        std::string data = "{"
            "\"version\":" + json_str(PS5_MOD_ENV_VERSION) + ","
            "\"http_port\":" + std::to_string(NetServer::instance().active_http_port()) + ","
            "\"bin_port\":" + std::to_string(NetServer::instance().active_bin_port()) + ","
            "\"ftp_port\":" + std::to_string(FtpServer::instance().active_port()) + ","
            "\"services\":" + ConsoleIO::instance().detect_services_json() + ","
            "\"safety\":{\"fs_write_whitelist\":[\"/data/\",\"/mnt/usb0/\"],\"game_proc_lock\":true,\"unsafe_mode\":" +
            std::string(SafetyGuard::instance().config().unsafe_mode ? "true" : "false") + "},"
            "\"workflows\":[\"Dump/Scan -> Watchpoint -> Host Disasm/XREF -> Generate AOB/Patch -> Probe & Auto-Revert -> Verify via Cropped Screenshot & Perf\"],"
            "\"endpoints\":["
            "\"GET /ai/capabilities\",\"GET /ai/snapshot\",\"GET /ai/delta\",\"POST /wait/until\","
            "\"GET/PUT/DELETE /fs\",\"POST /fs/chmod\",\"POST /proc/dlsym/batch\",\"GET /logs\",\"POST /logs/ingest\","
            "\"GET /proc/list\",\"GET /proc/active\",\"GET /proc/vmmap\","
            "\"POST /mem/read\",\"POST /mem/write\",\"POST /mem/batch\",\"POST /mem/read_struct\",\"POST /mem/window\","
            "\"POST /mem/freeze\",\"DELETE /mem/freeze\",\"POST /mem/freeze/clear\",\"GET /mem/freeze\",\"GET /mem/dump_eboot\","
            "\"POST /scan/aob\",\"POST /scan/value\",\"POST /scan/reset\","
            "\"POST /watchpoint/set\",\"POST /watchpoint/clear\","
            "\"POST /exec/alloc_cave\",\"POST /exec/call\",\"GET /exec/log\","
            "\"POST /sprx/inject\",\"GET /sprx/list\","
            "\"POST /patch/apply\",\"POST /patch/probe\",\"POST /patch/rollback\",\"POST /patch/rollback_all\",\"POST /patch/clear_cache\",\"GET /patch/list\",\"POST /patch/load_xml\","
            "\"POST /vfs/add\",\"DELETE /vfs/remove\",\"GET /vfs/list\","
            "\"POST /save/backup\",\"POST /save/restore\",\"GET /save/list\","
            "\"POST /console/kill\",\"POST /console/launch\",\"POST /console/restart\",\"POST /console/reboot\",\"POST /console/refresh_home\",\"GET /console/crash\",\"GET /console/status\",\"GET /watch\","
            "\"POST /pad/inject\",\"POST /pad/combo\",\"POST /pad/record/start\",\"POST /pad/record/stop\",\"POST /pad/replay\","
            "\"POST /pad/open\",\"POST /pad/close\",\"POST /pad/reset\",\"GET /pad/status\",\"GET /crash/logs\",\"POST /crash/logs\",\"POST /pad/macro\",\"GET /pad/macro/status\",\"POST /pad/macro/cancel\","
            "\"GET /capture\",\"GET /perf\",\"POST /overlay\",\"GET /overlay\",\"POST /selftest/run\""
            "]}";
        resp.body = ok_resp(data);
        return true;
    }

    if (req.method == "GET" && req.path == "/ai/snapshot") {
        bool cap = (req.params.count("capture") && req.params.at("capture") == "1");
        resp.body = ok_resp(build_snapshot_data(cap, 0, 0));
        return true;
    }

    if (req.method == "GET" && req.path == "/ai/delta") {
        uint64_t since = req.params.count("since_id") ? strtoull(req.params.at("since_id").c_str(), nullptr, 10) : 0;
        uint64_t fhash = req.params.count("frame_hash") ? strtoull(req.params.at("frame_hash").c_str(), nullptr, 16) : 0;
        bool cap = (req.params.count("capture") && req.params.at("capture") == "1");
        resp.body = ok_resp(build_snapshot_data(cap, since, fhash));
        return true;
    }

    if (req.method == "POST" && req.path == "/wait/until") {
        std::string cond = jbody.str("condition", "process_active");
        uint32_t timeout_ms = static_cast<uint32_t>(jbody.i64("timeout_ms", 5000));
        if (timeout_ms > 30000) timeout_ms = 30000;
        uint64_t deadline = monotonic_ms() + timeout_ms;

        if (cond == "process_active") {
            std::string want_tid = jbody.str("title_id", "");
            while (monotonic_ms() < deadline) {
                ProcInfo g;
                if (MemEngine::instance().get_active_game(g) && (want_tid.empty() || g.title_id == want_tid)) {
                    resp.body = ok_resp("{\"matched\":true,\"game\":" + proc_to_json(g) + "}");
                    return true;
                }
                usleep(50000);
            }
            resp.body = err_resp("E_TIMEOUT", "Timed out waiting for process_active");
            return true;
        }
        if (cond == "log_regex") {
            std::string pattern = jbody.str("regex", "");
            uint64_t since = jbody.u64("since_id", LogHub::instance().latest_id());
            while (monotonic_ms() < deadline) {
                auto entries = LogHub::instance().query(since, jbody.str("source", "all"), pattern, 5);
                if (!entries.empty()) {
                    resp.body = ok_resp("{\"matched\":true,\"entry_id\":" + std::to_string(entries.front().id) +
                                        ",\"msg\":" + json_str(entries.front().message) + "}");
                    return true;
                }
                usleep(50000);
            }
            resp.body = err_resp("E_TIMEOUT", "Timed out waiting for log_regex");
            return true;
        }
        if (cond == "mem_equals") {
            pid_t pid = resolve_pid_arg(jbody, req);
            uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
            std::vector<uint8_t> want;
            hex_decode(jbody.str("hex", ""), want);
            std::vector<uint8_t> cur(want.size());
            while (monotonic_ms() < deadline && !want.empty()) {
                std::string rerr;
                if (MemEngine::instance().read_mem(pid, addr, cur.data(), cur.size(), rerr) && cur == want) {
                    resp.body = ok_resp("{\"matched\":true,\"addr\":" + json_str(hex_u64(addr)) + "}");
                    return true;
                }
                usleep(50000);
            }
            resp.body = err_resp("E_TIMEOUT", "Timed out waiting for mem_equals");
            return true;
        }
        resp.status = 400;
        resp.body = err_resp("E_INVALID_ARG", "Unknown condition: " + cond);
        return true;
    }
    return false;
}

} // namespace ps5mod
