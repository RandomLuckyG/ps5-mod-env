// REST handlers: LOG HUB
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "log_tail.hpp"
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
bool handle_logs(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/logs") {
        uint64_t since = req.params.count("since_id") ? strtoull(req.params.at("since_id").c_str(), nullptr, 10) : 0;
        std::string src = req.params.count("source") ? req.params.at("source") : "all";
        std::string rx  = req.params.count("filter") ? req.params.at("filter") : "";
        size_t tail     = req.params.count("tail") ? static_cast<size_t>(strtoull(req.params.at("tail").c_str(), nullptr, 10)) : 50;
        // after=<id>&wait_ms=<ms>: answer as soon as there is a line newer than that id, or after this time. A client that
        // records the log gets the last lines before a sudden end without asking many times a second.
        uint64_t after = 0, wait_ms = 0;
        const bool waits = req.params.count("wait_ms") && parse_dec(req.params.at("wait_ms"), wait_ms) &&
                           req.params.count("after") && parse_dec(req.params.at("after"), after);
        const uint64_t until = monotonic_ms() + std::min<uint64_t>(wait_ms, 10000);
        uint32_t turns = 0;
        while (waits && LogHub::instance().latest_id() == after && monotonic_ms() < until && NetServer::instance().running()) {
            if (++turns % 25 == 0 && client_gone(req)) break;
            usleep(20000);
        }
        resp.body = ok_resp(std::string("{") + (waits ? "\"waited\":true," : "") + "\"latest_id\":" + std::to_string(LogHub::instance().latest_id()) +
                            ",\"entries\":" + LogHub::instance().query_json(since, src, rx, tail) + "}");
        return true;
    }
    if (req.method == "POST" && req.path == "/logs/ingest") {
        uint64_t id = LogHub::instance().push(jbody.str("source", "sprx"), jbody.str("level", "INFO"), jbody.str("msg", ""));
        resp.body = ok_resp("{\"id\":" + std::to_string(id) + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
