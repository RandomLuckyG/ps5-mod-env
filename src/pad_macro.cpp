#include "pad_macro.hpp"
#include "console_io.hpp"
#include "file_follow.hpp"
#include "game_watch.hpp"
#include "log_hub.hpp"

#include <dirent.h>
#include <sys/stat.h>

namespace ps5mod {

static const char* kJobRoot = "/data/ps5_mod_env/macro_shots";
static constexpr size_t kKeepJobs = 5;

struct PadMacro::Live {
    GameWatch game;
    FileFollower ahead;        // started before the step in front of a wait_log with "from": "previous_step"
    bool ahead_ok = false;
};

PadMacro& PadMacro::instance() {
    static PadMacro inst;
    return inst;
}

bool PadMacro::start(padmacro::Plan plan, const Options& opt, std::string& id_out, std::string& err) {
    MutexGuard g(&mu_);
    if (running_.load()) {
        err = "Macro " + id_ + " is still running; wait for it or POST /pad/macro/cancel";
        return false;
    }
    if (joinable_) { pthread_join(tid_, nullptr); joinable_ = false; }
    id_ = "m" + std::to_string(unix_ms());
    state_ = "running";
    code_.clear();
    detail_.clear();
    crash_ = "null";
    plan_ = std::move(plan);
    opt_ = opt;
    results_.assign(plan_.steps.size(), Result{});
    current_ = 0;
    total_ms_ = 0;
    t0_ = monotonic_ms();
    cancel_.store(false);
    running_.store(true);
    if (create_thread(&tid_, thread_fn, this, kClientStackBytes) != 0) {
        running_.store(false);
        state_ = "failed";
        err = "could not start the macro thread";
        return false;
    }
    joinable_ = true;
    id_out = id_;
    return true;
}

bool PadMacro::cancel(const std::string& id) {
    MutexGuard g(&mu_);
    if (!running_.load() || (!id.empty() && id != id_)) return false;
    cancel_.store(true);
    return true;
}

void PadMacro::stop() {
    cancel_.store(true);
    bool join = false;
    { MutexGuard g(&mu_); join = joinable_; joinable_ = false; }
    if (join) pthread_join(tid_, nullptr);
}

void* PadMacro::thread_fn(void* arg) {
    static_cast<PadMacro*>(arg)->run();
    return nullptr;
}

bool PadMacro::game_ok() {
    if (opt_.takeover && ConsoleIO::instance().user_has_pad()) return false;
    return live_->game.poll() == GameWatch::State::Running && !live_->game.gone();
}

bool PadMacro::wait_ms(uint64_t ms) {
    const uint64_t end = monotonic_ms() + ms;
    uint64_t next_look = 0;
    while (true) {
        if (cancel_.load()) return false;
        const uint64_t now = monotonic_ms();
        if (now >= next_look) {
            if (!game_ok()) return false;
            next_look = now + 250;
        }
        if (now >= end) return true;
        usleep(static_cast<useconds_t>(std::min<uint64_t>(end - now, 50) * 1000));
    }
}

bool PadMacro::run_step(size_t i, Result& r) {
    const padmacro::Step& s = plan_.steps[i];
    // A log line can be written while the button before it is still held: start listening before that step
    FileFollower prepared;
    bool prepared_ok = false;
    if (s.kind == padmacro::Kind::WaitLog && s.from_previous && live_->ahead_ok) {
        prepared = live_->ahead;
        prepared_ok = true;
    }
    live_->ahead_ok = false;
    if (i + 1 < plan_.steps.size() && plan_.steps[i + 1].kind == padmacro::Kind::WaitLog && plan_.steps[i + 1].from_previous)
        live_->ahead_ok = live_->ahead.begin(plan_.steps[i + 1].path);

    switch (s.kind) {
        case padmacro::Kind::Sleep:
            return wait_ms(s.ms);
        case padmacro::Kind::Press: {
            if (!live_->game.alive_now()) return wait_ms(0);
            PadState ps;
            ps.buttons = s.buttons;
            ps.lx = s.lx; ps.ly = s.ly; ps.rx = s.rx; ps.ry = s.ry;
            ps.hold_ms = 0;                                  // held here, so that a cancel or a crash ends it at once
            std::string err;
            if (!ConsoleIO::instance().pad_open()) {
                if (!wait_ms(700)) return false;             // the person's controller may be the reason
                r.outcome = "failed";
                r.detail = "the console removed the virtual pad";
                return false;
            }
            ConsoleIO::instance().inject_pad(ps, -1, err);
            const bool ok = wait_ms(s.ms);
            ConsoleIO::instance().inject_pad(PadState{}, -1, err);
            return ok && wait_ms(0);
        }
        case padmacro::Kind::WaitLog: {
            FileFollower f;
            if (prepared_ok) f = prepared;
            else if (!f.begin(s.path)) { r.outcome = "failed"; r.detail = s.path + " is not a regular file"; return false; }
            const uint64_t end = monotonic_ms() + s.ms;
            while (true) {
                for (const std::string& l : f.poll()) {
                    if (l.find(s.match) != std::string::npos) { r.line = l; return true; }
                }
                if (monotonic_ms() >= end) {
                    r.outcome = "timeout";
                    r.detail = "no new line with \"" + s.match + "\" in " + std::to_string(s.ms) + " ms";
                    return false;
                }
                if (!wait_ms(200)) return false;
            }
        }
        case padmacro::Kind::Shot: {
            if (!live_->game.alive_now()) return wait_ms(0);
            CaptureResult cr;
            std::string err;
            if (!ConsoleIO::instance().capture_screen(false, 0, 0, 0, 0, cr, err, true) || !cr.fresh) {
                // An old picture would be misleading; a missing one is no reason to stop
                r.detail = err.empty() ? "the console made no new screenshot" : err;
                r.outcome = "no_picture";
                return wait_ms(0);
            }
            const std::string dir = std::string(kJobRoot) + "/" + id_;
            mkdir(kJobRoot, 0755);
            mkdir(dir.c_str(), 0755);
            const std::string file = dir + "/" + std::to_string(i) + "_" + s.name + "." + cr.format;
            int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            size_t done = 0;
            while (fd >= 0 && done < cr.bytes.size()) {
                const ssize_t n = write(fd, cr.bytes.data() + done, cr.bytes.size() - done);
                if (n <= 0) break;
                done += static_cast<size_t>(n);
            }
            if (fd >= 0) close(fd);
            if (fd < 0 || done != cr.bytes.size()) {
                unlink(file.c_str());
                r.outcome = "no_picture";
                r.detail = "could not save " + file;
            } else {
                r.file = file;
            }
            return wait_ms(0);
        }
    }
    return false;
}

void PadMacro::finish(const std::string& state, const std::string& code, const std::string& detail) {
    MutexGuard g(&mu_);
    state_ = state;
    code_ = code;
    detail_ = detail;
    if (code == "E_GAME_CRASHED") crash_ = crash_brief_json();
}

void PadMacro::run() {
    Live live;
    live_ = &live;
    prune_old_jobs();
    std::string state = "done", code, detail;

    const uint64_t start_end = monotonic_ms() + opt_.start_timeout_ms;
    while (live.game.attach(opt_.title_id) == GameWatch::State::NoGame) {
        if (cancel_.load()) { state = "cancelled"; code = "E_CANCELLED"; break; }
        if (monotonic_ms() >= start_end) {
            state = "failed";
            code = "E_NO_ACTIVE_GAME";
            detail = opt_.title_id.empty() ? "No game is running" : opt_.title_id + " is not running";
            break;
        }
        usleep(200000);
    }
    if (state == "done") {
        std::string pd;
        bool was_open = false;
        ConsoleIO::PadOpen po;
        po.owner = opt_.owner;
        po.takeover = opt_.takeover;
        po.again = opt_.again;
        po.lease = true;
        code = ConsoleIO::instance().open_pad(po, was_open, pd);
        if (!code.empty()) {
            state = "failed";
            detail = "The virtual pad did not open: " + pd;
        }
    }
    for (size_t i = 0; state == "done" && i < plan_.steps.size(); ++i) {
        Result r;
        r.outcome = "running";
        r.start_ms = monotonic_ms() - t0_;
        { MutexGuard g(&mu_); current_ = i; results_[i] = r; }
        const bool ok = run_step(i, r);
        if (ok) {
            if (r.outcome == "running") r.outcome = "ok";
        } else if (cancel_.load()) {
            r.outcome = "cancelled";
            state = "cancelled";
            code = "E_CANCELLED";
        } else if (r.outcome == "timeout") {
            state = "failed";
            code = "E_TIMEOUT";
            detail = r.detail;
        } else if (r.outcome == "failed") {
            state = "failed";
            code = "E_STEP_FAILED";
            detail = r.detail;
        } else if (opt_.takeover && ConsoleIO::instance().user_has_pad()) {
            r.outcome = "aborted";
            state = "aborted";
            code = "E_USER_HAS_PAD";
            detail = "The person took the controller back during step " + std::to_string(i) + " (" + plan_.steps[i].label + ")";
        } else {
            // The game ended. Wait for the crash report so the answer says which it was.
            r.outcome = "aborted";
            while (live.game.poll() != GameWatch::State::Ended) usleep(200000);
            state = "aborted";
            code = live.game.reason() == "crash" ? "E_GAME_CRASHED" : "E_GAME_EXITED";
            detail = live.game.title() + " ended during step " + std::to_string(i) + " (" + plan_.steps[i].label + "): " + live.game.reason();
        }
        r.duration_ms = monotonic_ms() - t0_ - r.start_ms;
        MutexGuard g(&mu_);
        results_[i] = r;
    }
    if (opt_.close_pad || state == "cancelled") ConsoleIO::instance().close_pad(opt_.owner, false);
    finish(state, code, detail);
    LogHub::instance().push("macro", state == "done" ? "INFO" : "WARN", id_ + " " + state + (detail.empty() ? "" : ": " + detail));
    MutexGuard g(&mu_);
    total_ms_ = monotonic_ms() - t0_;
    live_ = nullptr;
    running_.store(false);
}

std::string PadMacro::status_json(const std::string& id) const {
    MutexGuard g(&mu_);
    if (id_.empty() || (!id.empty() && id != id_)) return "";
    std::string steps = "[";
    for (size_t i = 0; i < results_.size(); ++i) {
        const Result& r = results_[i];
        if (r.outcome.empty()) break;   // not reached yet
        const padmacro::Step& s = plan_.steps[i];
        steps += std::string(i ? "," : "") + "{\"i\":" + std::to_string(i) + ",\"kind\":" + json_str(padmacro::kind_name(s.kind)) +
                 ",\"step\":" + json_str(s.label) + ",\"outcome\":" + json_str(r.outcome) +
                 ",\"start_ms\":" + std::to_string(r.start_ms) + ",\"duration_ms\":" + std::to_string(r.duration_ms);
        if (!r.line.empty()) steps += ",\"line\":" + json_str(r.line);
        if (!r.file.empty()) steps += ",\"file\":" + json_str(r.file);
        if (!r.detail.empty()) steps += ",\"detail\":" + json_str(r.detail);
        steps += "}";
    }
    steps += "]";
    const bool run = running_.load();
    return "{\"id\":" + json_str(id_) + ",\"state\":" + json_str(run ? "running" : state_) + ",\"running\":" + (run ? "true" : "false") +
           ",\"code\":" + json_str(code_) + ",\"detail\":" + json_str(detail_) +
           ",\"current_step\":" + std::to_string(current_) + ",\"total_steps\":" + std::to_string(plan_.steps.size()) +
           ",\"elapsed_ms\":" + std::to_string(run ? monotonic_ms() - t0_ : total_ms_) +
           ",\"crash\":" + crash_ + ",\"steps\":" + steps + "}";
}

// Screenshots are several MB each: keep the last few jobs only. Touches nothing but its own m<digits> folders.
void PadMacro::prune_old_jobs() {
    std::vector<std::string> jobs;
    DIR* d = opendir(kJobRoot);
    if (!d) return;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.size() > 1 && n[0] == 'm' && n.find_first_not_of("0123456789", 1) == std::string::npos) jobs.push_back(n);
    }
    closedir(d);
    std::sort(jobs.begin(), jobs.end());
    for (size_t i = 0; i + kKeepJobs <= jobs.size(); ++i) {
        const std::string dir = std::string(kJobRoot) + "/" + jobs[i];
        std::vector<std::string> files;
        if (DIR* jd = opendir(dir.c_str())) {
            while (struct dirent* e = readdir(jd)) {
                const std::string n = e->d_name;
                if (n != "." && n != "..") files.push_back(dir + "/" + n);
            }
            closedir(jd);
        }
        for (const std::string& f : files) unlink(f.c_str());
        rmdir(dir.c_str());
    }
}

}  // namespace ps5mod
