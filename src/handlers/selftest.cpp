// REST handlers: SELF-TEST
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"
#include "selftest.hpp"
#include "firmware_check.hpp"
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
bool handle_selftest(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.path == "/selftest/run") {
        resp.body = ok_resp(SelfTest::run_all_json());
        return true;
    }
    if (req.path == "/tester/run" && req.method == "POST") {
        // Same check the tester build runs by itself; works in every build.
        std::string text = FirmwareCheck::instance().run(true);
        resp.body = ok_resp("{\"summary\":" + json_str(FirmwareCheck::instance().last_summary()) + ",\"report\":" + json_str(text) + "}");
        return true;
    }
    if (req.path == "/tester/report" && req.method == "GET") {
        resp.body = ok_resp("{\"summary\":" + json_str(FirmwareCheck::instance().last_summary()) + ",\"report\":" + json_str(FirmwareCheck::instance().last_text()) + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
