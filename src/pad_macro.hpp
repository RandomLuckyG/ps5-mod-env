#pragma once

// Runs pad macros on the console (POST /pad/macro). One at a time, in its own thread. Rules it keeps:
//  - no button is pressed unless the game it started with is still alive (checked right before every press);
//  - it uses a virtual pad that is already connected and leaves it connected; one that it opened is closed when nobody
//    uses it for 10 minutes, when the macro is cancelled and when the daemon stops;
//  - it stops when the person connects their own controller.

#include "pad_macro_plan.hpp"

namespace ps5mod {

class PadMacro {
public:
    static PadMacro& instance();

    struct Options {
        std::string title_id;             // empty: whatever game runs
        uint32_t start_timeout_ms = 10000;  // how long to wait for the game to appear
        std::string owner;                // as in /pad/open
        bool takeover = true;             // tell the person and disconnect their controller
        bool again = false;               // the person agreed after E_USER_HAS_PAD
        bool close_pad = false;           // close the pad at the end although the macro did not open it
    };
    // False with err when a macro already runs or the thread cannot start.
    bool start(padmacro::Plan plan, const Options& opt, std::string& id_out, std::string& err);
    bool cancel(const std::string& id);   // empty id: the running one
    bool running() const { return running_.load(); }
    void stop();                          // cancel and wait (daemon shutdown)
    // Empty when there is no such job (only the last one is kept).
    std::string status_json(const std::string& id) const;

private:
    struct Result {
        std::string outcome;              // "", "running", "ok", "timeout", "cancelled", "aborted", "failed"
        uint64_t start_ms = 0, duration_ms = 0;   // start: since the macro started
        std::string line, file, detail;
    };
    static void* thread_fn(void* arg);
    void run();
    bool wait_ms(uint64_t ms);            // false: cancelled or the game ended
    bool game_ok();
    bool run_step(size_t i, Result& r);
    void finish(const std::string& state, const std::string& code, const std::string& detail);
    static void prune_old_jobs();

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_{false};
    pthread_t tid_{};
    bool joinable_ = false;

    std::string id_, state_, code_, detail_, crash_;
    padmacro::Plan plan_;
    Options opt_;
    std::vector<Result> results_;
    size_t current_ = 0;
    uint64_t t0_ = 0, total_ms_ = 0;
    struct Live;
    Live* live_ = nullptr;                // the runner thread's own data
};

}  // namespace ps5mod
