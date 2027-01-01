// REST handlers: CONSOLE IO / PAD / CAPTURE / PERF / OVERLAY
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "kmem_lock.hpp"
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"
#include "pad_macro.hpp"
#include "crash_logs.hpp"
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

namespace {
// True when the code stopped the request.
bool pad_refused(const std::string& code, const std::string& detail, HttpResponse& resp) {
    if (code.empty() || code == "E_VPAD") return false;
    resp.status = 409;
    resp.body = code == "E_USER_HAS_PAD"
                    ? err_resp(code, "The person took the controller back: do not press. Ask them; if they agree, POST /pad/open with \"again\": true")
                    : err_resp(code, detail.empty() ? "Another client owns the virtual pad (field \"owner\" of /pad/open)" : detail);
    return true;
}

ConsoleIO::PadOpen pad_open_args(const JsonVal& jbody) {
    ConsoleIO::PadOpen o;
    o.owner = jbody.str("owner", "").substr(0, 64);
    o.takeover = jbody.boolean("takeover", false);
    o.again = jbody.boolean("again", false);
    return o;
}

// GET /capture and /capture/live with open_pad=1: use the virtual pad that is connected, open one only when there is none,
// and leave it connected.
bool capture_pad_refused(const HttpRequest& req, HttpResponse& resp) {
    if (!req.params.count("open_pad") || req.params.at("open_pad") != "1" || PadMacro::instance().running()) return false;
    ConsoleIO::PadOpen o;
    o.owner = req.params.count("owner") ? req.params.at("owner") : "";
    o.takeover = o.lease = true;
    bool was_open = false;
    std::string detail;
    const std::string code = ConsoleIO::instance().open_pad(o, was_open, detail);
    if (code == "E_VPAD") {
        resp.status = 503;
        resp.body = err_resp(code, detail);
        return true;
    }
    return pad_refused(code, detail, resp);
}
}  // namespace

// Returns true when it answered the request (resp is filled in), false when the route is not one of its own.
bool handle_console(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    // A running macro owns the pad: other presses would mix into its steps
    if (req.method == "POST" && req.path.compare(0, 5, "/pad/") == 0 && PadMacro::instance().running()) {
        resp.status = 409;
        resp.body = err_resp("E_BUSY", "A pad macro is running; wait for it or POST /pad/macro/cancel");
        return true;
    }
    if (req.method == "POST" && req.path == "/console/kill") {
        std::string err;
        bool ok = ConsoleIO::instance().kill_game(static_cast<pid_t>(jbody.i64("pid", -1)), err);
        resp.body = ok ? ok_resp("{\"killed\":true}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/launch") {
        std::string err, state;
        bool ok = ConsoleIO::instance().launch_game(jbody.str("title_id", ""), err, &state);
        resp.body = ok ? ok_resp("{\"launched\":true}")
                       : err_resp("E_CONSOLE_OP", err, state.empty() ? "{}" : "{\"state\":" + json_str(state) + ",\"status\":" + game_status_json() + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/console/restart") {
        std::string err;
        bool ok = ConsoleIO::instance().restart_game(err);
        resp.body = ok ? ok_resp("{\"restarted\":true}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/reboot") {
        std::string err;
        bool ok = ConsoleIO::instance().reboot_console(err);
        resp.body = ok ? ok_resp("{\"rebooting\":true}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/shutdown") {
        std::string err;
        bool ok = ConsoleIO::instance().shutdown_console(err);
        resp.body = ok ? ok_resp("{\"shutting_down\":true}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/refresh_home") {
        std::string err;
        pid_t pid = -1;
        const bool ok = ConsoleIO::instance().refresh_home(pid, err);
        if (!ok) resp.status = 409;
        resp.body = ok ? ok_resp("{\"refreshed\":true,\"pid\":" + std::to_string(pid) + "}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/suspend") {
        std::string err;
        bool ok = ConsoleIO::instance().suspend_game(static_cast<pid_t>(jbody.i64("pid", -1)), err);
        resp.body = ok ? ok_resp("{\"suspended\":true}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/resume") {
        std::string err;
        bool ok = ConsoleIO::instance().resume_game(static_cast<pid_t>(jbody.i64("pid", -1)), err);
        resp.body = ok ? ok_resp("{\"resumed\":true}") : err_resp("E_CONSOLE_OP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/console/toast") {
        std::string msg = jbody.str("msg", "");
        if (msg.empty() || msg.size() > 300) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "msg: the text for the TV, 1 to 300 bytes");
            return true;
        }
        notify_toast(msg);
        resp.body = ok_resp("{\"sent\":true}");
        return true;
    }
    if (req.method == "GET" && req.path == "/daemon/creds") {
        pid_t me = getpid();
        uint8_t caps[16] = {0};
        pthread_mutex_lock(KMemLock::mu());   // looks only: KMemLock itself would repair what is shown here
        kernel_get_ucred_caps(me, caps);
        resp.body = ok_resp("{\"authid\":" + json_str(hex_u64(kernel_get_ucred_authid(me))) +
                            ",\"caps\":" + json_str(hex_encode(caps, 16)) +
                            ",\"repairs\":" + std::to_string(g_cred_repairs.load()) + "}");
        pthread_mutex_unlock(KMemLock::mu());
        return true;
    }
    if (req.method == "POST" && req.path == "/daemon/exit") {
        // Used by a freshly loaded daemon to take over the ports from the previous instance.
        resp.body = ok_resp("{\"exiting\":true}");
        kill(getpid(), SIGTERM);
        return true;
    }
    if (req.method == "GET" && req.path == "/ftp/progress") {
        resp.body = ok_resp(FtpServer::instance().progress_json());
        return true;
    }
    if (req.method == "GET" && req.path == "/apps/list") {
        resp.body = ok_resp("{\"apps\":" + ConsoleIO::instance().list_installed_apps_json() + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/pkg/install") {
        std::string err;
        bool ok = ConsoleIO::instance().install_pkg(jbody.str("path", ""), err, jbody.str("ex_uri", ""), jbody.str("content_id", ""));
        resp.body = ok ? ok_resp("{\"installing\":true}") : err_resp("E_PKG_INSTALL", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/pkg/install_dir") {
        std::string err;
        bool ok = ConsoleIO::instance().install_title_dir(jbody.str("title_id", ""), jbody.str("base_dir", "/user/app/"), err);
        resp.body = ok ? ok_resp("{\"installed\":true}") : err_resp("E_PKG_INSTALL", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/payload/send") {
        uint16_t used_port = 0;
        std::string err;
        bool ok = ConsoleIO::instance().send_local_payload(
            jbody.str("path", ""), static_cast<uint16_t>(jbody.i64("port", 0)), used_port, err);
        resp.body = ok ? ok_resp("{\"sent\":true,\"port\":" + std::to_string(used_port) + "}")
                       : err_resp("E_PAYLOAD_SEND", err);
        return true;
    }
    if (req.method == "GET" && req.path == "/console/storage") {
        resp.body = ok_resp(ConsoleIO::instance().get_storage_json());
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/open") {
        std::string det;
        bool was_open = false;
        const std::string code = ConsoleIO::instance().open_pad(pad_open_args(jbody), was_open, det);
        if (pad_refused(code, det, resp)) return true;
        resp.body = ok_resp("{\"opened\":" + std::string(code.empty() ? "true" : "false") +
                            ",\"was_open\":" + (was_open ? "true" : "false") +
                            ",\"detail\":" + json_str(det) +
                            ",\"vpad\":" + ConsoleIO::instance().vpad_status_json() + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/diag") {
        resp.body = ok_resp(ConsoleIO::instance().pad_diag_json(static_cast<int>(jbody.i64("seconds", 10)),
                                                              jbody.boolean("add", true),
                                                              static_cast<int32_t>(jbody.i64("insert_handle", 0)),
                                                              static_cast<uint32_t>(jbody.u64("buttons", 0)),
                                                              static_cast<int>(jbody.i64("hold_ms", 150))));
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/close") {
        if (pad_refused(ConsoleIO::instance().close_pad(jbody.str("owner", ""), jbody.boolean("force", false)), "", resp)) return true;
        resp.body = ok_resp("{\"closed\":true}");
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/reset") {
        // For a pad whose presses do nothing: close, wait, open a new one
        std::string det;
        const std::string code = ConsoleIO::instance().reset_pad(pad_open_args(jbody), det);
        if (pad_refused(code, det, resp)) return true;
        resp.body = ok_resp("{\"opened\":" + std::string(code.empty() ? "true" : "false") + ",\"detail\":" + json_str(det) +
                            ",\"vpad\":" + ConsoleIO::instance().vpad_status_json() + "}");
        return true;
    }
    if (req.method == "GET" && req.path == "/pad/status") {
        resp.body = ok_resp(ConsoleIO::instance().vpad_status_json());
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/bind") {
        std::string det;
        bool ok = ConsoleIO::instance().bind_virtual_pad(
            jbody.u64("device_id", 0), static_cast<int32_t>(jbody.i64("user_id", -1)), det);
        resp.body = ok ? ok_resp("{\"bound\":true,\"detail\":" + json_str(det) + "}")
                       : err_resp("E_VPAD_BIND", det);
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/evict") {
        std::string det;
        bool ok = ConsoleIO::instance().evict_pad_device(jbody.u64("device_id", 0), det);
        resp.body = ok ? ok_resp("{\"evicted\":true,\"detail\":" + json_str(det) + "}")
                       : err_resp("E_VPAD_EVICT", det);
        return true;
    }
    if (req.method == "GET" && req.path == "/console/crash") {
        auto c = ConsoleIO::instance().last_crash();
        resp.body = ok_resp("{\"has_crash\":" + std::string(c.has_crash ? "true" : "false") +
                            ",\"proc_name\":" + json_str(c.proc_name) +
                            ",\"title_id\":" + json_str(c.title_id) +
                            ",\"fault_rip\":" + json_str(hex_u64(c.fault_rip)) +
                            ",\"fault_rva\":" + json_str(hex_u64(c.fault_rva)) +
                            ",\"registers\":" + json_str(c.registers) +
                            ",\"signal\":" + json_str(c.signal_text) +
                            ",\"fault_addr\":" + json_str(hex_u64(c.fault_addr)) +
                            ",\"fault_module\":" + json_str(c.fault_module) +
                            ",\"report_path\":" + json_str(c.report_path) +
                            ",\"saved_logs\":" + json_str(c.saved_logs) +
                            ",\"crash_dir_ready\":" + std::string(ConsoleIO::instance().crash_dir_ready() ? "true" : "false") +
                            ",\"klog_excerpt\":" + json_str(c.klog_excerpt) + "}");
        return true;
    }

    if (req.method == "GET" && req.path == "/crash/logs") {
        resp.body = ok_resp(CrashLogs::instance().json());
        return true;
    }
    if (req.method == "POST" && req.path == "/crash/logs") {
        auto bad = [&](int status, const char* code, const std::string& why) {
            resp.status = status;
            resp.body = err_resp(code, why);
            return true;
        };
        const JsonVal* list = jbody.get("paths");
        if (!list || list->type != JsonVal::Array) return bad(400, "E_INVALID_ARG", "paths: a list of log files on the console (empty = forget them)");
        std::vector<std::string> paths;
        for (const auto& p : list->aval) {
            std::string canon, why;
            if (p.type != JsonVal::String) return bad(400, "E_INVALID_ARG", "paths: text only");
            if (!SafetyGuard::instance().is_read_path_allowed(p.sval, canon, why)) return bad(403, "E_PATH_FORBIDDEN", why);
            paths.push_back(canon);
        }
        std::string err;
        if (!CrashLogs::instance().set(jbody.str("title_id", ""), paths, err)) return bad(400, "E_INVALID_ARG", err);
        resp.body = ok_resp(CrashLogs::instance().json());
        return true;
    }

    if (req.method == "POST" && (req.path == "/pad/inject" || req.path == "/pad/combo")) {
        if (pad_refused(ConsoleIO::instance().check_pad_use(jbody.str("owner", "")), "", resp)) return true;
        PadState ps;
        ps.buttons = static_cast<uint32_t>(jbody.u64("buttons", 0));
        ps.lx = static_cast<uint8_t>(jbody.i64("lx", 128));
        ps.ly = static_cast<uint8_t>(jbody.i64("ly", 128));
        ps.rx = static_cast<uint8_t>(jbody.i64("rx", 128));
        ps.ry = static_cast<uint8_t>(jbody.i64("ry", 128));
        ps.l2 = static_cast<uint8_t>(jbody.i64("l2", 0));
        ps.r2 = static_cast<uint8_t>(jbody.i64("r2", 0));
        ps.hold_ms = static_cast<uint32_t>(jbody.i64("hold_ms", 100));
        int32_t uid = static_cast<int32_t>(jbody.i64("user_id", SafetyGuard::instance().config().default_user_id));
        std::string err;
        // Opt-in guard for scripts: after a crash the buttons would land on the home screen
        if (jbody.boolean("require_game", false)) {
            const GameRun run = ConsoleIO::instance().game_run();
            if (!run.running || !MemEngine::instance().is_process_alive(static_cast<pid_t>(run.pid))) {
                resp.body = err_resp("E_NO_ACTIVE_GAME", "No game is running, nothing was pressed", game_status_json());
                return true;
            }
        }
        // A press reaches the console only through a connected virtual pad, and it is held for 3 s at most
        const bool pressed = ConsoleIO::instance().pad_open();
        const std::string press = ",\"pressed\":" + std::string(pressed ? "true" : "false") + ",\"held_ms\":" + std::to_string(pressed && ps.buttons ? std::min<uint32_t>(ps.hold_ms, 3000) : 0);
        ConsoleIO::instance().inject_pad(ps, uid, err);
        if (req.path == "/pad/combo") {
            uint32_t delay = static_cast<uint32_t>(std::min<int64_t>(jbody.i64("delay_ms", 200), 5000));
            if (delay) usleep(delay * 1000);
            std::string extra = "\"injected\":true" + press;
            if (jbody.has("read_addr")) {
                pid_t pid = resolve_pid_arg(jbody, req);
                uint64_t raddr = MemEngine::instance().resolve_addr(pid, jbody.u64("read_addr", 0), jbody.boolean("is_rva", false));
                size_t rlen = static_cast<size_t>(std::min<uint64_t>(jbody.u64("read_len", 8), 256));
                std::vector<uint8_t> rbuf(rlen);
                std::string rerr;
                if (MemEngine::instance().read_mem(pid, raddr, rbuf.data(), rlen, rerr)) {
                    extra += ",\"read_hex\":" + json_str(hex_encode(rbuf.data(), rlen));
                }
            }
            if (jbody.boolean("capture", false)) {
                CaptureResult cr;
                std::string cerr;
                ConsoleIO::instance().capture_screen(true, 0, 0, 0, 0, cr, cerr);
                extra += ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash));
            }
            resp.body = ok_resp("{" + extra + "}");
            return true;
        }
        resp.body = ok_resp("{\"injected\":true" + press + ",\"vpad\":" + ConsoleIO::instance().vpad_status_json() + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/pad/record/start") {
        ConsoleIO::instance().start_pad_record();
        resp.body = ok_resp("{\"recording\":true}");
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/record/stop") {
        auto evs = ConsoleIO::instance().stop_pad_record();
        resp.body = ok_resp("{\"recording\":false,\"events_recorded\":" + std::to_string(evs.size()) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/replay") {
        if (pad_refused(ConsoleIO::instance().check_pad_use(jbody.str("owner", "")), "", resp)) return true;
        std::vector<PadMacroEvent> evs;
        if (const JsonVal* arr = jbody.get("events"); arr && arr->type == JsonVal::Array) {
            for (const auto& e : arr->aval) {
                PadMacroEvent ev;
                ev.delay_ms = e.u64("delay_ms", 0);
                ev.state.buttons = static_cast<uint32_t>(e.u64("buttons", 0));
                evs.push_back(ev);
            }
        }
        std::string err;
        ConsoleIO::instance().replay_pad_macro(evs, static_cast<int32_t>(jbody.i64("user_id", -1)), err);
        resp.body = ok_resp("{\"replayed\":" + std::to_string(evs.size()) + "}");
        return true;
    }

    if (req.method == "GET" && req.path == "/capture") {
        if (capture_pad_refused(req, resp)) return true;
        bool hash_only = req.params.count("hash_only") && req.params.at("hash_only") == "1";
        bool trigger   = req.params.count("trigger") && req.params.at("trigger") == "1" && !PadMacro::instance().running();
        int cx = req.params.count("x") ? atoi(req.params.at("x").c_str()) : 0;
        int cy = req.params.count("y") ? atoi(req.params.at("y").c_str()) : 0;
        int cw = req.params.count("w") ? atoi(req.params.at("w").c_str()) : 0;
        int ch = req.params.count("h") ? atoi(req.params.at("h").c_str()) : 0;
        CaptureResult cr;
        std::string err;
        bool ok = ConsoleIO::instance().capture_screen(hash_only, cx, cy, cw, ch, cr, err, trigger);
        if (!ok) {
            resp.body = ok_resp("{\"available\":false,\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) + "}", err);
            return true;
        }
        std::string data = "{\"available\":true,\"format\":" + json_str(cr.format) +
                           ",\"path\":" + json_str(cr.path) +
                           ",\"fresh\":" + (cr.fresh ? "true" : "false") +
                           ",\"age_s\":" + std::to_string(cr.age_s) +
                           ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) +
                           ",\"crop\":{\"x\":" + std::to_string(cx) + ",\"y\":" + std::to_string(cy) +
                           ",\"w\":" + std::to_string(cw) + ",\"h\":" + std::to_string(ch) + "}";
        if (!hash_only) {
            data += ",\"b64\":" + json_str(base64_encode(cr.bytes.data(), cr.bytes.size()));
        }
        data += "}";
        resp.body = ok_resp(data);
        return true;
    }

    if (req.method == "GET" && req.path == "/capture/live") {
        if (capture_pad_refused(req, resp)) return true;
        bool trigger = !(req.params.count("trigger") && req.params.at("trigger") == "0") && !PadMacro::instance().running();
        CaptureResult cr;
        std::string err;
        if (!ConsoleIO::instance().capture_screen(false, 0, 0, 0, 0, cr, err, trigger)) {
            resp.status = 404;
            resp.body = err_resp("E_NO_CAPTURE", err);
            return true;
        }
        if (cr.format == "png") resp.content_type = "image/png";
        else if (cr.format == "jpg") resp.content_type = "image/jpeg";
        else resp.content_type = "image/vnd.ms-photo";
        // Without these an old picture looks like a new one
        resp.extra_headers = std::string("X-Capture-Fresh: ") + (cr.fresh ? "1" : "0") + "\r\nX-Capture-Age: " + std::to_string(cr.age_s) + "\r\n";
        resp.body.assign(reinterpret_cast<const char*>(cr.bytes.data()), cr.bytes.size());
        return true;
    }

    if (req.method == "GET" && req.path == "/perf") {
        auto t = ConsoleIO::instance().get_telemetry();
        resp.body = ok_resp("{\"soc_temp_c\":" + std::to_string(t.soc_temp_c) +
                            ",\"cpu_temp_c\":" + std::to_string(t.cpu_temp_c) +
                            ",\"cpu_freq_mhz\":" + std::to_string(t.cpu_freq_mhz) +
                            ",\"game_rss_bytes\":" + std::to_string(t.game_rss_bytes) +
                            ",\"fw_version\":" + json_str(hex_u64(t.fw_version)) + "}");
        return true;
    }

    if (req.path == "/overlay") {
        if (req.method == "POST") {
            ConsoleIO::instance().set_overlay(jbody.boolean("enabled", true), jbody.str("text", ""),
                                              static_cast<int>(jbody.i64("x", 32)), static_cast<int>(jbody.i64("y", 32)));
        }
        resp.body = ok_resp(ConsoleIO::instance().get_overlay_json());
        return true;
    }
    return false;
}

} // namespace ps5mod
