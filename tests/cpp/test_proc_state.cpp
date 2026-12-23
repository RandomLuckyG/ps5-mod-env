#include <cstdio>
#include <cstdlib>

#include "../../src/proc_state.hpp"

using namespace ps5mod;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

int main() {
    CHECK(proc_state_is_alive("RUN"));
    CHECK(proc_state_is_alive("SLEEP"));
    CHECK(proc_state_is_alive("STOP"));   // a stopped game is still alive (suspended)
    CHECK(proc_state_is_alive("START"));  // still being created
    CHECK(!proc_state_is_alive("ZOMB"));  // exited, not reaped: kill(pid, 0) says "alive", it is not
    CHECK(!proc_state_is_alive(""));      // pid does not exist
    std::printf("proc_state OK\n");
    return 0;
}
