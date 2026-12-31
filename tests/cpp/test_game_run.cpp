// Unit tests for src/game_run.hpp (which game runs, how the last one ended).
#include "game_run.hpp"
#include <stdio.h>
static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
using namespace ps5mod;

int main() {
    GameRun r;
    CHECK(!r.running && !r.last.known);
    r.on_gone(1);
    CHECK(!r.last.known);
    r.on_running(10, "CUSA00001", 1000);
    r.on_running(10, "CUSA00001", 1500);
    CHECK(r.running && r.pid == 10 && r.seen_ms == 1000 && r.starts == 1);
    r.on_gone(5000);
    CHECK(!r.running && r.last.pid == 10 && r.last.reason == "exit" && r.last.ran_ms == 4000);
    // crash report before the process is gone
    r.on_running(11, "CUSA00001", 6000);
    r.on_crash(11);
    r.on_gone(7000);
    CHECK(r.last.reason == "crash" && r.starts == 2);
    // ... and after
    r.on_running(12, "PPSA00001", 8000);
    r.on_gone(9000);
    r.on_crash(12);
    CHECK(r.last.reason == "crash" && r.last.title_id == "PPSA00001");
    // closed on request; the marks do not leak into the next run
    r.on_running(13, "A", 10000);
    r.on_close_requested(13);
    r.on_gone(11000);
    CHECK(r.last.reason == "closed_by_daemon");
    r.on_running(14, "A", 12000);
    r.on_gone(13000);
    CHECK(r.last.reason == "exit");
    // replaced between two looks
    r.on_running(15, "A", 14000);
    r.on_running(16, "B", 15000);
    CHECK(r.running && r.pid == 16 && r.last.pid == 15 && r.starts == 7);
    // a late crash of an older process does not touch the running one
    r.on_crash(15);
    r.on_gone(16000);
    CHECK(r.last.pid == 16 && r.last.reason == "exit");
    printf("test_game_run: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
