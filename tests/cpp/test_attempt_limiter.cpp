// Host-side tests for the PIN attempt limiter (src/attempt_limiter.hpp).
#include "attempt_limiter.hpp"

#include <stdio.h>

using ps5mod::AttemptLimiter;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static void fail_n(AttemptLimiter& l, const std::string& c, int n, int64_t t) {
    for (int i = 0; i < n; i++) l.record_failure(c, t);
}

int main() {
    // fresh client may try
    {
        AttemptLimiter l;
        CHECK(l.allowed("203.0.113.2", 1000));
    }
    // 4 failures are fine, the 5th locks for 60 s, then it unlocks
    {
        AttemptLimiter l;
        fail_n(l, "a", 4, 1000);
        CHECK(l.allowed("a", 1000));
        CHECK(l.record_failure("a", 1000));
        CHECK(!l.allowed("a", 1000));
        CHECK(!l.allowed("a", 1059));
        CHECK(l.allowed("a", 1060));
    }
    // an attacker's lock must NOT lock the owner
    {
        AttemptLimiter l;
        fail_n(l, "attacker", 5, 1000);
        CHECK(!l.allowed("attacker", 1001));
        CHECK(l.allowed("owner", 1001));
    }
    // success clears the counter
    {
        AttemptLimiter l;
        fail_n(l, "a", 4, 1000);
        l.record_success("a");
        fail_n(l, "a", 4, 1001);
        CHECK(l.allowed("a", 1001));
    }
    // many addresses together hit the global ceiling and lock everyone
    {
        AttemptLimiter l;
        for (int i = 0; i < 29; i++) l.record_failure("ip" + std::to_string(i), 2000 + i);
        CHECK(l.allowed("owner", 2030));
        l.record_failure("ip99", 2030);
        CHECK(!l.allowed("owner", 2031));
        CHECK(l.allowed("owner", 2030 + 60));
    }
    // slow guessing outside the window never trips the global lock
    {
        AttemptLimiter l;
        for (int i = 0; i < 100; i++) l.record_failure("ip" + std::to_string(i), 1000 + i * 700LL);
        CHECK(l.allowed("owner", 1000 + 100 * 700LL));
    }
    // table stays bounded under address flooding
    {
        AttemptLimiter l;
        for (int i = 0; i < 5000; i++) l.record_failure("ip" + std::to_string(i), 100000 + i * 1000LL);
        CHECK(l.allowed("fresh", 100000 + 5000 * 1000LL));
    }
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
