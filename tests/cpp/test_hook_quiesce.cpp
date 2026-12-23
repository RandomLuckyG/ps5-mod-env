#include <cstdio>
#include <cstdlib>
#include "hook_quiesce.hpp"
using ps5mod::hookquiesce::rip_inside_patch;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
int main() {
    const uint64_t a = 0x1000;
    CHECK(!rip_inside_patch({}, a, 14));
    CHECK(!rip_inside_patch({0x500, 0x2000}, a, 14));            // elsewhere
    CHECK(!rip_inside_patch({a}, a, 14));                        // at the first byte: will run the new code from the start
    CHECK(rip_inside_patch({a + 1}, a, 14));                     // in the middle of the new code
    CHECK(rip_inside_patch({a + 13}, a, 14));                    // last byte
    CHECK(!rip_inside_patch({a + 14}, a, 14));                   // right after the patch
    CHECK(!rip_inside_patch({a - 1}, a, 14));
    CHECK(rip_inside_patch({0x500, a + 5, 0x9000}, a, 14));      // any one thread is enough
    CHECK(!rip_inside_patch({a + 1}, a, 0));                     // nothing to write
    std::printf("hook_quiesce OK\n");
    return 0;
}
