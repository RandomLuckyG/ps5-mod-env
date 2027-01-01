// REST handlers: PAD MACROS (POST /pad/macro, GET /pad/macro/status, POST /pad/macro/cancel)
#include "handlers.hpp"
#include "file_follow.hpp"
#include "pad_macro.hpp"

namespace ps5mod {

// Returns true when it answered the request (resp is filled in), false when the route is not one of its own.
bool handle_macro(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/pad/macro") {
        // Either the steps themselves, or the name of a macro stored as /data/ps5_mod_env/macros/<name>.json (PUT /fs)
        JsonVal stored;
        const JsonVal* src = &jbody;
        const std::string name = jbody.str("name", "");
        if (!name.empty()) {
            std::string text;
            const std::string file = "/data/ps5_mod_env/macros/" + name + ".json";
            if (!padmacro::safe_name(name) || !read_at(file, 0, 256 * 1024, text)) {
                resp.status = 404;
                resp.body = err_resp("E_FILE_NOT_FOUND", "No stored macro " + file);
                return true;
            }
            if (!parse_json(text, stored)) {
                resp.status = 400;
                resp.body = err_resp("E_BAD_JSON", file + " is not valid JSON");
                return true;
            }
            src = &stored;
        }
        padmacro::Plan plan;
        std::string err;
        if (!padmacro::build_plan(*src, plan, err)) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", err);
            return true;
        }
        PadMacro::Options opt;
        opt.title_id = jbody.str("title_id", src->str("title_id"));
        opt.start_timeout_ms = static_cast<uint32_t>(std::min<uint64_t>(jbody.u64("start_timeout_ms", 10000), 120000));
        opt.owner = jbody.str("owner", "").substr(0, 64);
        opt.takeover = jbody.boolean("takeover", true);
        opt.again = jbody.boolean("again", false);
        opt.close_pad = jbody.boolean("close_pad", false);
        const size_t steps = plan.steps.size();
        const uint64_t worst = plan.worst_ms;
        std::string id;
        if (!PadMacro::instance().start(std::move(plan), opt, id, err)) {
            resp.status = 409;
            resp.body = err_resp("E_BUSY", err);
            return true;
        }
        resp.body = ok_resp("{\"id\":" + json_str(id) + ",\"total_steps\":" + std::to_string(steps) +
                            ",\"worst_case_ms\":" + std::to_string(worst) + "}");
        return true;
    }
    if (req.method == "GET" && req.path == "/pad/macro/status") {
        // wait=<seconds>: answer when the macro has ended, or after that time
        uint64_t wait_s = 0;
        const std::string id = req.params.count("id") ? req.params.at("id") : "";
        if (req.params.count("wait")) parse_dec(req.params.at("wait"), wait_s);
        const uint64_t end = monotonic_ms() + std::min<uint64_t>(wait_s, 300) * 1000;
        while (PadMacro::instance().running() && monotonic_ms() < end && NetServer::instance().running() && !client_gone(req)) usleep(200000);
        const std::string s = PadMacro::instance().status_json(id);
        if (s.empty()) {
            resp.status = 404;
            resp.body = err_resp("E_NOT_FOUND", "No such macro (only the last one is kept)");
            return true;
        }
        resp.body = ok_resp(s);
        return true;
    }
    if (req.method == "POST" && req.path == "/pad/macro/cancel") {
        const bool ok = PadMacro::instance().cancel(jbody.str("id", ""));
        resp.body = ok ? ok_resp("{\"cancelling\":true}") : err_resp("E_NOT_FOUND", "No such running macro");
        return true;
    }
    return false;
}

}  // namespace ps5mod
