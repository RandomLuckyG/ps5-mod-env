// Helpers shared by the REST handler groups (moved from net_server.cpp, stage 3).
#include "handlers.hpp"
#include "net_server.hpp"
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

std::string proc_to_json(const ProcInfo& p) {
    return "{\"pid\":" + std::to_string(p.pid) +
           ",\"ppid\":" + std::to_string(p.ppid) +
           ",\"app_id\":" + std::to_string(p.app_id) +
           ",\"title_id\":" + json_str(p.title_id) +
           ",\"app_ver\":" + json_str(p.app_ver) +
           ",\"comm\":" + json_str(p.comm) +
           ",\"state\":" + json_str(p.state) +
           ",\"rss_bytes\":" + std::to_string(p.rss_bytes) +
           ",\"vsize_bytes\":" + std::to_string(p.vsize_bytes) +
           ",\"image_base\":" + json_str(hex_u64(p.image_base)) +
           ",\"image_size\":" + std::to_string(p.image_size) + "}";
}

pid_t resolve_pid_arg(const JsonVal& body, const HttpRequest& req) {
    if (body.has("pid") && body.i64("pid", -1) > 0) return static_cast<pid_t>(body.i64("pid"));
    auto it = req.params.find("pid");
    if (it != req.params.end() && !it->second.empty()) return static_cast<pid_t>(atoi(it->second.c_str()));
    ProcInfo g;
    if (MemEngine::instance().get_active_game(g)) return g.pid;
    return -1;
}

std::string build_snapshot_data(bool include_capture, uint64_t since_id, uint64_t prev_frame_hash) {
    ProcInfo g;
    bool has_game = MemEngine::instance().get_active_game(g);
    auto tel = ConsoleIO::instance().get_telemetry();
    auto mods = Injector::instance().list_injected();
    auto patches = Injector::instance().list_patches();
    auto freezes = MemEngine::instance().list_freezes();
    auto vfs = VfsSaveManager::instance().list_redirects();
    auto crash = ConsoleIO::instance().last_crash();

    std::string mods_j = "[";
    for (size_t i = 0; i < mods.size(); ++i) {
        if (i) mods_j += ",";
        mods_j += "{\"id\":" + std::to_string(mods[i].id) + ",\"pid\":" + std::to_string(mods[i].pid) +
                  ",\"path\":" + json_str(mods[i].path) + ",\"method\":" + json_str(mods[i].method) +
                  ",\"base\":" + json_str(hex_u64(mods[i].base_addr)) +
                  ",\"healthy_500ms\":" + (mods[i].healthy_500ms ? "true" : "false") +
                  ",\"healthy_3000ms\":" + (mods[i].healthy_3000ms ? "true" : "false") + "}";
    }
    mods_j += "]";

    std::string patches_j = "[";
    for (size_t i = 0; i < patches.size(); ++i) {
        if (i) patches_j += ",";
        patches_j += "{\"id\":" + std::to_string(patches[i].id) + ",\"name\":" + json_str(patches[i].name) +
                     ",\"addr\":" + json_str(hex_u64(patches[i].addr)) +
                     ",\"rva\":" + json_str(hex_u64(patches[i].rva)) +
                     ",\"active\":" + (patches[i].active ? "true" : "false") +
                     ",\"is_probe\":" + (patches[i].is_probe ? "true" : "false") + "}";
    }
    patches_j += "]";

    std::string freezes_j = "[";
    for (size_t i = 0; i < freezes.size(); ++i) {
        if (i) freezes_j += ",";
        freezes_j += "{\"id\":" + std::to_string(freezes[i].id) +
                     ",\"addr\":" + json_str(hex_u64(freezes[i].addr)) +
                     ",\"bytes\":" + json_str(hex_encode(freezes[i].bytes.data(), freezes[i].bytes.size())) + "}";
    }
    freezes_j += "]";

    std::string vfs_j = "[";
    for (size_t i = 0; i < vfs.size(); ++i) {
        if (i) vfs_j += ",";
        vfs_j += "{\"id\":" + std::to_string(vfs[i].id) +
                 ",\"orig\":" + json_str(vfs[i].original_path) +
                 ",\"target\":" + json_str(vfs[i].target_path) + "}";
    }
    vfs_j += "]";

    std::string cap_j = "null";
    uint64_t fhash = ConsoleIO::instance().last_frame_hash();
    if (include_capture) {
        CaptureResult cr;
        std::string cerr;
        bool ok = ConsoleIO::instance().capture_screen(false, 0, 0, 0, 0, cr, cerr);
        fhash = cr.frame_hash;
        if (ok && (prev_frame_hash == 0 || fhash != prev_frame_hash)) {
            cap_j = "{\"format\":" + json_str(cr.format) +
                    ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) +
                    ",\"skipped\":false,\"b64\":" + json_str(base64_encode(cr.bytes.data(), cr.bytes.size())) + "}";
        } else if (ok) {
            cap_j = "{\"format\":" + json_str(cr.format) +
                    ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) +
                    ",\"skipped\":true}";
        }
    }

    std::string logs_j = LogHub::instance().query_json(since_id, "all", "", 15);

    return "{"
           "\"version\":" + json_str(PS5_MOD_ENV_VERSION) + ","
           "\"log_cursor\":" + std::to_string(LogHub::instance().latest_id()) + ","
           "\"frame_hash\":" + json_str(hex_u64(fhash)) + ","
           "\"game\":" + (has_game ? proc_to_json(g) : "null") + ","
           "\"modules\":" + mods_j + ","
           "\"patches\":" + patches_j + ","
           "\"freezes\":" + freezes_j + ","
           "\"vfs\":" + vfs_j + ","
           "\"perf\":{\"soc_temp_c\":" + std::to_string(tel.soc_temp_c) +
           ",\"cpu_temp_c\":" + std::to_string(tel.cpu_temp_c) +
           ",\"cpu_freq_mhz\":" + std::to_string(tel.cpu_freq_mhz) +
           ",\"game_rss_bytes\":" + std::to_string(tel.game_rss_bytes) +
           ",\"fw_version\":" + json_str(hex_u64(tel.fw_version)) + "},"
           "\"status\":" + game_status_json() + ","
           "\"crash\":{\"has_crash\":" + std::string(crash.has_crash ? "true" : "false") +
           ",\"fault_rva\":" + json_str(hex_u64(crash.fault_rva)) +
           ",\"excerpt\":" + json_str(crash.klog_excerpt) + "},"
           "\"logs\":" + logs_j + ","
           "\"capture\":" + cap_j +
           "}";
}

// The watchdog refreshes its picture twice a second; a process that ended since then is reported as not running.
std::string game_status_json() {
    const GameRun r = ConsoleIO::instance().game_run();
    const CrashReport c = ConsoleIO::instance().last_crash();
    const bool alive = r.running && MemEngine::instance().is_process_alive(static_cast<pid_t>(r.pid));
    const uint64_t now = monotonic_ms();
    std::string last = "null";
    if (r.last.known) {
        last = "{\"title_id\":" + json_str(r.last.title_id) + ",\"pid\":" + std::to_string(r.last.pid) +
               ",\"reason\":" + json_str(r.last.reason) + ",\"ran_s\":" + std::to_string(r.last.ran_ms / 1000) +
               ",\"ended_s_ago\":" + std::to_string((now - r.last.ended_ms) / 1000) + "}";
    }
    return "{\"running\":" + std::string(alive ? "true" : "false") +
           ",\"ending\":" + (r.running && !alive ? "true" : "false") +
           ",\"title_id\":" + json_str(r.running ? r.title_id : "") +
           ",\"pid\":" + std::to_string(r.running ? r.pid : -1) +
           ",\"uptime_s\":" + std::to_string(r.running ? (now - r.seen_ms) / 1000 : 0) +
           ",\"last_run\":" + last +
           ",\"last_crash_id\":" + std::to_string(c.has_crash ? c.ts_ms : 0) +
           ",\"last_crash_title\":" + json_str(c.title_id) +
           ",\"last_crash_signal\":" + json_str(c.signal_text) + "}";
}

bool client_gone(const HttpRequest& req) {
    if (req.client_fd < 0) return false;
    char c;
    const ssize_t n = recv(req.client_fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    return n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
}

// Host must be an address or a LAN-only name: a public domain here means DNS rebinding.
std::string header_value(const HttpRequest& req, const char* name) {
    auto it = req.headers.find(name);
    if (it == req.headers.end()) return "";
    std::string v = it->second;
    while (!v.empty() && isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
    return v;
}

} // namespace ps5mod
