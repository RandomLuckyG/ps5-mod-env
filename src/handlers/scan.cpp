// REST handlers: SCANNER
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
bool handle_scan(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/scan/aob") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string aob = jbody.str("pattern", "");
        std::vector<uint8_t> pat, mask;
        size_t i = 0;
        while (i < aob.size()) {
            while (i < aob.size() && isspace(static_cast<unsigned char>(aob[i]))) ++i;
            if (i >= aob.size()) break;
            size_t j = i;
            while (j < aob.size() && !isspace(static_cast<unsigned char>(aob[j]))) ++j;
            std::string tok = aob.substr(i, j - i);
            if (tok == "?" || tok == "??") { pat.push_back(0); mask.push_back(0); }
            else if (tok.size() == 2) {
                pat.push_back(static_cast<uint8_t>((hex_nibble(tok[0]) << 4) | hex_nibble(tok[1])));
                mask.push_back(1);
            }
            i = j;
        }
        std::vector<ScanResult> res;
        std::string err;
        size_t max_r = static_cast<size_t>(jbody.i64("max_results", 64));
        MemEngine::set_scan_range(jbody.u64("start", 0), jbody.u64("end", 0));
        MemEngine::set_scan_include_image(jbody.boolean("include_image", false));
        bool scan_done = MemEngine::instance().scan_exact(pid, pat, mask, max_r, true, res, err, jbody.boolean("include_device", false));
        MemEngine::set_scan_range(0, 0);
        if (!scan_done) {
            resp.body = err_resp("E_SCAN_FAILED", err);
            return true;
        }
        std::string arr = "[";
        for (size_t k = 0; k < res.size(); ++k) {
            if (k) arr += ",";
            arr += "{\"addr\":" + json_str(hex_u64(res[k].addr)) + ",\"rva\":" + json_str(hex_u64(res[k].rva)) + "}";
        }
        arr += "]";
        uint64_t skipped = MemEngine::scan_skipped_image_bytes();
        resp.body = ok_resp("{\"count\":" + std::to_string(res.size()) + ",\"matches\":" + arr +
                            (skipped ? ",\"skipped_image_mb\":" + std::to_string(skipped >> 20) +
                                       ",\"note\":\"large executable image not scanned live; pass start/end to scan a window, or include_image=true to accept the risk\""
                                     : std::string()) + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/scan/value") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::vector<ScanResult> res;
        std::string err;
        size_t max_r = static_cast<size_t>(jbody.i64("max_results", 100));
        if (!MemEngine::instance().scan_value(pid, jbody.str("mode", "exact"), jbody.str("type", "u32"),
                                              jbody.text("value", "0"), jbody.text("value_max", "0"),
                                              max_r, res, err, jbody.boolean("include_device", false),
                                              static_cast<uint64_t>(std::max<int64_t>(0, jbody.i64("snapshot_cap_mb", 0))) << 20,
                                              static_cast<uint64_t>(std::max<int64_t>(0, jbody.i64("time_limit_s", 0))))) {
            const bool busy = err.compare(0, 5, "busy:") == 0;
            if (busy) resp.status = 409;
            resp.body = err_resp(busy ? "E_SCAN_BUSY" : "E_SCAN_FAILED", err);
            return true;
        }
        std::string arr = "[";
        size_t show = std::min<size_t>(res.size(), 64);
        for (size_t k = 0; k < show; ++k) {
            if (k) arr += ",";
            arr += "{\"addr\":" + json_str(hex_u64(res[k].addr)) + ",\"rva\":" + json_str(hex_u64(res[k].rva)) +
                   ",\"hex\":" + json_str(hex_encode(res[k].value.data(), res[k].value.size())) + "}";
        }
        arr += "]";
        const ScanStats st = MemEngine::instance().scan_last_stats();
        resp.body = ok_resp("{\"total_cached\":" + std::to_string(MemEngine::instance().scan_cached_count()) +
                            ",\"truncated\":" + (st.truncated ? "true" : "false") +
                            ",\"engine\":" + json_str(st.engine) +
                            ",\"stop_reason\":" + json_str(st.stop_reason) +
                            ",\"scanned_bytes\":" + std::to_string(st.scanned_bytes) +
                            ",\"scannable_bytes\":" + std::to_string(st.scannable_bytes) +
                            ",\"cap_bytes\":" + std::to_string(st.cap_bytes) +
                            ",\"matches\":" + arr + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/scan/reset") {
        MemEngine::instance().scan_reset();
        resp.body = ok_resp("{\"reset\":true}");
        return true;
    }

    if (req.method == "POST" && req.path == "/scan/pointers") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t target = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        std::string out_j, err;
        if (!MemEngine::instance().scan_pointers_json(
                pid, target, jbody.u64("max_offset", 0x1000),
                static_cast<size_t>(jbody.u64("max_results", 64)), out_j, err)) {
            resp.body = err_resp("E_SCAN_FAILED", err);
            return true;
        }
        resp.body = ok_resp(out_j);
        return true;
    }
    return false;
}

} // namespace ps5mod
