#include <cstdio>
#include <cstdlib>

#include "../../src/hook_encode.hpp"

using namespace ps5mod::hookenc;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

int main() {
    uint8_t a[14];
    abs_jmp14(a, 0x1122334455667788ULL);
    const uint8_t want14[14] = {0xFF, 0x25, 0, 0, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    CHECK(memcmp(a, want14, 14) == 0);

    uint8_t b[13];
    xo_jmp13(b, 0x00000002103a4000ULL);
    const uint8_t want13[13] = {0x49, 0xBB, 0x00, 0x40, 0x3a, 0x10, 0x02, 0x00, 0x00, 0x00, 0x41, 0xFF, 0xE3};
    CHECK(memcmp(b, want13, 13) == 0);
    // The execute-only form must not contain the RIP-relative indirect jump opcode FF 25 (a data read of the code).
    for (int i = 0; i + 1 < 13; ++i) CHECK(!(b[i] == 0xFF && b[i + 1] == 0x25));
    std::printf("hook_encode OK\n");
    return 0;
}
