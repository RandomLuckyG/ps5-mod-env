#pragma once

// Which game runs, and how the one before it ended. The console watchdog feeds it twice a second; GET /console/status,
// GET /watch and the pad macros read it. Pure logic, unit-tested on a PC (tests/cpp/test_game_run.cpp).

#include <stdint.h>

#include <string>

namespace ps5mod {

struct GameEnd {
    bool known = false;
    long pid = -1;
    std::string title_id;
    uint64_t ran_ms = 0;       // from when the daemon first saw it
    uint64_t ended_ms = 0;     // monotonic clock
    std::string reason;        // "exit", "crash", "closed_by_daemon"
};

struct GameRun {
    bool running = false;
    long pid = -1;
    std::string title_id;
    uint64_t seen_ms = 0;      // monotonic clock, first sight of this process
    uint64_t starts = 0;       // number of game processes seen
    GameEnd last;

    void on_running(long p, const std::string& title, uint64_t now) {
        if (running && pid == p) return;
        if (running) finish(now);          // replaced between two looks
        running = true;
        pid = p;
        title_id = title;
        seen_ms = now;
        ++starts;
    }
    void on_gone(uint64_t now) {
        if (running) finish(now);
    }
    // The daemon was asked to close this process, so its end is not a surprise.
    void on_close_requested(long p) { closing_pid = p; }
    bool close_requested(long p) const { return p > 0 && closing_pid == p; }
    // A crash report for this process can arrive before or after the process is gone.
    void on_crash(long p) {
        crashed_pid = p;
        if (last.known && last.pid == p) last.reason = "crash";
    }

private:
    long closing_pid = -1;
    long crashed_pid = -1;

    void finish(uint64_t now) {
        last.known = true;
        last.pid = pid;
        last.title_id = title_id;
        last.ran_ms = now - seen_ms;
        last.ended_ms = now;
        last.reason = crashed_pid == pid ? "crash" : closing_pid == pid ? "closed_by_daemon" : "exit";
        running = false;
        pid = -1;
        title_id.clear();
        closing_pid = crashed_pid = -1;
    }
};

}  // namespace ps5mod
