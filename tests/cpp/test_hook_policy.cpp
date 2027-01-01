#include <cstdio>
#include <cstdlib>
#include "hook_policy.hpp"
using namespace ps5mod::hookpolicy;
using ps5mod::x86p::Kind;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
struct Hook { int pid; uint64_t id, target_addr; std::vector<uint8_t> orig_bytes; bool active; };
int main() {
    CHECK(mode_ok("detour") && mode_ok("ret_int") && mode_ok("ret_float") && !mode_ok("ret_itn") && !mode_ok(""));
    const std::vector<Hook> hooks = {{5, 1, 0x1000, std::vector<uint8_t>(11), true}, {5, 2, 0x2000, std::vector<uint8_t>(14), false}};
    CHECK(overlapping(hooks, 5, 0x1000, 14) == 1 && overlapping(hooks, 5, 0x100A, 1) == 1 && overlapping(hooks, 5, 0x0FF3, 14) == 1);
    CHECK(overlapping(hooks, 5, 0x100B, 14) == 0 && overlapping(hooks, 5, 0x0FF2, 14) == 0);     // next to it
    CHECK(overlapping(hooks, 6, 0x1000, 14) == 0 && overlapping(hooks, 5, 0x2000, 14) == 0);     // other process, removed hook
    uint64_t rw = 9, len = 9;
    std::string err;
    CHECK(watch_bits("exec", 4, 0x1001, rw, len, err) && rw == 0 && len == 0);     // the CPU refuses any other length
    CHECK(watch_bits("write", 4, 0x1004, rw, len, err) && rw == 1 && len == 3);
    CHECK(watch_bits("rw", 8, 0x1008, rw, len, err) && rw == 3 && len == 2);
    CHECK(watch_bits("write", 1, 0x1003, rw, len, err) && len == 0);
    CHECK(!watch_bits("write", 4, 0x1002, rw, len, err) && !err.empty());
    CHECK(!watch_bits("write", 3, 0x1000, rw, len, err) && !watch_bits("wirte", 4, 0x1000, rw, len, err) && !watch_bits("write", 0, 0, rw, len, err));
    CHECK(decide(true, Kind::Ok, false) == Decision::Use);
    CHECK(decide(true, Kind::Ok, true) == Decision::Use);
    CHECK(decide(true, Kind::PositionDependent, false) == Decision::RefuseUnsafe);
    CHECK(decide(true, Kind::PositionDependent, true) == Decision::RefuseUnsafe);   // never overridden
    CHECK(decide(true, Kind::Unknown, false) == Decision::RefuseUnknown);           // refused by default
    CHECK(decide(true, Kind::Unknown, true) == Decision::Use);                      // explicit opt-in keeps the old behaviour
    CHECK(decide(false, Kind::Ok, false) == Decision::RefuseUnknown);               // bytes could not be read for the check
    CHECK(decide(false, Kind::Ok, true) == Decision::Use);
    CHECK(rva_in_image(0x401234, 0x400000) == 0x1234 && rva_in_image(0x1a2b401234ULL, 0x1a2b400000ULL) == 0x1234);   // ASLR off and on
    CHECK(rva_in_image(0x800001000ULL, 0x400000) == 0 && rva_in_image(0x1000, 0x400000) == 0 && rva_in_image(0x401234, 0) == 0);
    CHECK(aslr_note(0x400000).rfind("off", 0) == 0 && aslr_note(0x7c0000).rfind("ON", 0) == 0);
    std::printf("hook_policy OK\n");
    return 0;
}
