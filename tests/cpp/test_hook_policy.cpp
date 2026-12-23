#include <cstdio>
#include <cstdlib>
#include "hook_policy.hpp"
using namespace ps5mod::hookpolicy;
using ps5mod::x86p::Kind;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
int main() {
    CHECK(decide(true, Kind::Ok, false) == Decision::Use);
    CHECK(decide(true, Kind::Ok, true) == Decision::Use);
    CHECK(decide(true, Kind::PositionDependent, false) == Decision::RefuseUnsafe);
    CHECK(decide(true, Kind::PositionDependent, true) == Decision::RefuseUnsafe);   // never overridden
    CHECK(decide(true, Kind::Unknown, false) == Decision::RefuseUnknown);           // refused by default
    CHECK(decide(true, Kind::Unknown, true) == Decision::Use);                      // explicit opt-in keeps the old behaviour
    CHECK(decide(false, Kind::Ok, false) == Decision::RefuseUnknown);               // bytes could not be read for the check
    CHECK(decide(false, Kind::Ok, true) == Decision::Use);
    std::printf("hook_policy OK\n");
    return 0;
}
