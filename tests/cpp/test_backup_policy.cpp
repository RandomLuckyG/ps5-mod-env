#include "backup_policy.hpp"

#include <stdio.h>

using namespace ps5mod;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

int main() {
    BackupTracker t;
    CHECK(t.next("PPSA01", 100) == BackupAction::Attempt);          // first write: try
    t.record("PPSA01", BackupOutcome::Failed, 100, "disk full");
    CHECK(!t.is_done("PPSA01"));                                      // a failure is NOT "done"
    CHECK(t.next("PPSA01", 110) == BackupAction::WaitRetry);          // cool-down, but still reported
    CHECK(t.retry_in("PPSA01", 110) == 50);
    CHECK(t.last_error("PPSA01") == "disk full");
    CHECK(t.next("PPSA01", 160) == BackupAction::Attempt);            // retried after the cool-down
    t.record("PPSA01", BackupOutcome::Failed, 160, "still full");
    CHECK(t.last_error("PPSA01") == "still full");
    t.record("PPSA01", BackupOutcome::Ok, 230);
    CHECK(t.is_done("PPSA01") && t.next("PPSA01", 231) == BackupAction::AlreadyDone && t.last_error("PPSA01").empty());

    t.record("CUSA02", BackupOutcome::NothingToBackup, 5);            // no save data: final, no warning
    CHECK(t.next("CUSA02", 6) == BackupAction::AlreadyDone);
    CHECK(t.next("OTHER", 6) == BackupAction::Attempt);               // titles are independent
    CHECK(t.retry_in("OTHER", 6) == 0 && t.last_error("OTHER").empty());
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
