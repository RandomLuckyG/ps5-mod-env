#pragma once
// On-console firmware check: a short, safe set of checks that runs INSIDE the daemon (no PC tool, no AI) and writes a
// plain-text log to /data/ps5_mod_env/firmware_check.txt that a tester can send back. Part 1 needs no game; part 2 runs
// when a game is running and uses a private page the daemon allocates for itself (nothing of the game is changed).
// The tester build runs both parts by itself (see tick); every build can run it on request (POST /tester/run).
#include "common.hpp"
#include "fw_report.hpp"

namespace ps5mod {

class FirmwareCheck {
public:
    static FirmwareCheck& instance();
    // Runs part 1 and, when a game is running (or `want_game`), part 2. Writes the log file, shows a toast and returns the text.
    std::string run(bool toast);
    // Called by the watchdog every tick. Only does something in the tester build.
    void tick(bool has_game, pid_t game_pid);
    std::string last_text();
    std::string last_summary();

private:
    FirmwareCheck() = default;
    pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::string text_, summary_;
    uint64_t first_tick_ms_ = 0;
    bool system_done_ = false;
    pid_t game_done_pid_ = -1;
    pid_t game_seen_pid_ = -1;
    uint64_t game_seen_ms_ = 0;
};

}  // namespace ps5mod
