#include <cstdio>
#include <cstdlib>
#include <vector>
#include "hook_state.hpp"
using namespace ps5mod::hookstate;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
struct E { uint64_t id = 0; bool active = false; int v = 0; };
int main() {
    std::vector<E> v = {{1, true, 10}, {2, true, 20}, {3, false, 30}};
    E out;
    CHECK(!claim_for_removal(v, 9, out));            // unknown id
    CHECK(!claim_for_removal(v, 3, out));            // already inactive
    CHECK(claim_for_removal(v, 2, out) && out.v == 20 && !v[1].active);
    CHECK(!claim_for_removal(v, 2, out));            // a second removal cannot claim it again
    CHECK(release_claim(v, 2) && v[1].active);       // the restore failed: the hook is active again
    CHECK(claim_for_removal(v, 2, out));             // and the removal can be retried
    CHECK(!release_claim(v, 1));                     // an active entry has no claim to give back
    CHECK(!release_claim(v, 9));
    std::printf("hook_state OK\n");
    return 0;
}
