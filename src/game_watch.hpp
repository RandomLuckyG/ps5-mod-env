#pragma once

// Watches one game process for its end: a crash, a normal exit, or closed by the daemon. Used by GET /watch and the pad
// macros. Costs one read of the process table per poll; no game memory and no kernel-memory lock is touched.

#include "console_io.hpp"
#include "mem_engine.hpp"

namespace ps5mod {

class GameWatch {
public:
    enum class State { NoGame, Running, Ended };

    // Attach to the running game, if there is one (title empty = any). Call again while it answers NoGame.
    State attach(const std::string& title = "") {
        const GameRun r = ConsoleIO::instance().game_run();
        if (!r.running || (!title.empty() && r.title_id != title)) return State::NoGame;
        if (!MemEngine::instance().is_process_alive(static_cast<pid_t>(r.pid))) return State::NoGame;
        pid_ = r.pid;
        title_ = r.title_id;
        crash_before_ = ConsoleIO::instance().last_crash().ts_ms;
        return State::Running;
    }

    bool alive_now() const { return pid_ > 0 && MemEngine::instance().is_process_alive(static_cast<pid_t>(pid_)); }

    // Ended: reason() says how. After the process is gone the answer waits for the crash report (the kernel's dump takes
    // a second or more to arrive), so a crash is not reported as a normal exit.
    State poll() {
        if (pid_ <= 0) return State::NoGame;
        const CrashReport c = ConsoleIO::instance().last_crash();
        if (c.ts_ms != crash_before_ && c.pid == static_cast<pid_t>(pid_) && !c.signal_text.empty()) {
            reason_ = "crash";
            return State::Ended;
        }
        if (alive_now()) return State::Running;
        const uint64_t now = monotonic_ms();
        if (gone_ms_ == 0) gone_ms_ = now;
        const GameRun r = ConsoleIO::instance().game_run();
        if (r.last.known && r.last.pid == pid_) {
            reason_ = r.last.reason;
            return State::Ended;
        }
        if (now - gone_ms_ > 17000) {
            reason_ = "exit";
            return State::Ended;
        }
        return State::Running;
    }

    bool gone() const { return gone_ms_ != 0; }
    const std::string& reason() const { return reason_; }
    const std::string& title() const { return title_; }
    long pid() const { return pid_; }

private:
    long pid_ = -1;
    std::string title_;
    std::string reason_;
    uint64_t crash_before_ = 0;
    uint64_t gone_ms_ = 0;
};

inline std::string crash_brief_json() {
    const CrashReport c = ConsoleIO::instance().last_crash();
    return "{\"id\":" + std::to_string(c.ts_ms) + ",\"title_id\":" + json_str(c.title_id) + ",\"signal\":" + json_str(c.signal_text) +
           ",\"fault_addr\":" + json_str(hex_u64(c.fault_addr)) + ",\"fault_rva\":" + json_str(hex_u64(c.fault_rva)) +
           ",\"fault_module\":" + json_str(c.fault_module) + ",\"report_path\":" + json_str(c.report_path) + "}";
}

}  // namespace ps5mod
