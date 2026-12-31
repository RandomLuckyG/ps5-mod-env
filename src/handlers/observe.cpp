// REST handlers: STATUS AND WAITING (GET /console/status, GET /watch)
#include "handlers.hpp"
#include "safety.hpp"
#include "console_io.hpp"
#include "file_follow.hpp"
#include "game_watch.hpp"
#include <regex.h>

namespace ps5mod {

namespace {
// Every waiting request holds one of the server's 16 connections: leave most of them to everybody else.
constexpr int kMaxWatchers = 4;
constexpr uint64_t kMaxWatchSec = 300;
std::atomic<int> g_watchers{0};

struct WatcherSlot {
    bool ok;
    WatcherSlot() : ok(g_watchers.fetch_add(1) < kMaxWatchers) {}
    ~WatcherSlot() { g_watchers.fetch_sub(1); }
};

struct Regex {
    regex_t re{};
    bool ok = false;
    ~Regex() { if (ok) regfree(&re); }
};
}  // namespace

// Returns true when it answered the request (resp is filled in), false when the route is not one of its own.
bool handle_observe(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/console/status") {
        resp.body = ok_resp(game_status_json());
        return true;
    }
    if (req.method == "GET" && req.path == "/watch") {
        auto bad = [&](const std::string& why) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", why);
            return true;
        };
        const std::string raw_path = req.params.count("path") ? req.params.at("path") : "";
        const std::string pattern = req.params.count("pattern") ? req.params.at("pattern") : "";
        const std::string title = req.params.count("title_id") ? req.params.at("title_id") : "";
        const bool need_game = !(req.params.count("need_game") && req.params.at("need_game") == "0");
        uint64_t timeout_s = 60, start_s = 10, from = 0;
        const bool has_from = req.params.count("offset") > 0;
        if (req.params.count("timeout") && !parse_dec(req.params.at("timeout"), timeout_s)) return bad("timeout: seconds");
        if (req.params.count("start_timeout") && !parse_dec(req.params.at("start_timeout"), start_s)) return bad("start_timeout: seconds");
        if (has_from && !parse_dec(req.params.at("offset"), from)) return bad("offset: the offset field of an earlier answer");
        timeout_s = std::min(timeout_s, kMaxWatchSec);

        std::string path;
        Regex rx;
        if (!raw_path.empty()) {
            std::string perr;
            if (!SafetyGuard::instance().is_read_path_allowed(raw_path, path, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return true;
            }
        } else if (!pattern.empty()) {
            return bad("pattern needs path");
        }
        if (path.empty() && !need_game) return bad("nothing to wait for: give path, or leave need_game out");
        if (!pattern.empty()) {
            if (!pattern_ok(pattern)) return bad("pattern: at most 256 characters and one {n,m}");
            if (regcomp(&rx.re, pattern.c_str(), REG_EXTENDED | REG_NOSUB) != 0) return bad("pattern is not a valid extended regular expression");
            rx.ok = true;
        }
        WatcherSlot slot;
        if (!slot.ok) {
            resp.status = 503;
            resp.body = err_resp("E_BUSY", "Too many waiting requests (at most 4); close one or retry");
            return true;
        }
        FileFollower follow;
        if (!path.empty() && !follow.begin(path, has_from ? static_cast<int64_t>(from) : -1)) return bad("path is not a regular file");

        const uint64_t t0 = monotonic_ms();
        const uint64_t deadline = t0 + timeout_s * 1000;
        GameWatch game;
        auto answer = [&](const char* event, const std::string& reason, const std::string& line) {
            resp.body = ok_resp("{\"event\":" + json_str(event) + ",\"reason\":" + json_str(reason) +
                                ",\"line\":" + json_str(line) + ",\"offset\":" + std::to_string(follow.offset()) +
                                ",\"waited_ms\":" + std::to_string(monotonic_ms() - t0) +
                                ",\"crash\":" + (reason == "crash" ? crash_brief_json() : std::string("null")) +
                                ",\"status\":" + game_status_json() + "}");
            return true;
        };
        while (true) {
            // The log first: a line written just before the game ended still counts
            if (!path.empty()) {
                for (const std::string& l : follow.poll()) {
                    if (!rx.ok || regexec(&rx.re, l.c_str(), 0, nullptr, 0) == 0) return answer("match", "", l);
                }
            }
            if (need_game) {
                if (game.pid() <= 0) {
                    if (game.attach(title) == GameWatch::State::NoGame && monotonic_ms() - t0 >= start_s * 1000)
                        return answer("exit", "not_running", "");
                } else if (game.poll() == GameWatch::State::Ended) {
                    return answer(game.reason() == "crash" ? "crash" : "exit", game.reason(), "");
                }
            }
            if (monotonic_ms() >= deadline) return game.gone() ? answer("exit", "exit", "") : answer("timeout", "", "");
            if (!NetServer::instance().running()) return answer("timeout", "daemon_restarting", "");
            if (client_gone(req)) {
                resp.body = err_resp("E_CLIENT_GONE", "");
                return true;
            }
            usleep(200000);
        }
    }
    return false;
}

}  // namespace ps5mod
