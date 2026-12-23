// The crash logger's context layout, checked against the raw words captured from a real SIGILL on a console
// (Stormboy CUSA14233, firmware 13.60, 2026-12-23): rip must equal the address of the executed ud2.
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
#include "../../sdk/experiments/crashlog/crash_ctx.h"
}

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

int main() {
    static const uint64_t raw[40] = {
        0, 0, 0, 0, 0, 0, 0, 0,
        0x0000000000000000ull, 0x0000000880f4c540ull, 0x0000000000000000ull, 0x0000000000000049ull,
        0x0000000000000001ull, 0x000000000000002eull, 0x0000000000000065ull, 0x0000000000000000ull,
        0x0000000000000000ull, 0x00000007eefe2c60ull, 0x000000000515ca11ull, 0x0000000000ece100ull,
        0x0000000210390690ull, 0x0000000210391420ull, 0x0000000210391378ull, 0x000000021039084dull,
        0x001b001300000001ull, 0x0000000000000000ull, 0x003b003b00000005ull, 0x0000000000000000ull,
        0x00000002103900faull, 0x0000000000000043ull, 0x0000000000010202ull, 0x00000007eefe2c10ull,
        0x000000000000003bull, 0x0000000000000480ull, 0x0000000000010002ull, 0x0000000000020002ull,
        0xffffffffffffffffull, 0xffffffffffffffffull, 0x0000000000000006ull, 0x0000000000000000ull};
    const ps5_mctx* m = ps5_mctx_of(raw);
    CHECK(m->rip == 0x00000002103900faull);       // the ud2 address that the plugin logged before executing it
    CHECK(m->cs == 0x43 && m->ss == 0x3b);        // valid user-mode selectors
    CHECK(m->rflags == 0x10202);
    CHECK(m->rsp == 0x00000007eefe2c10ull);
    CHECK(m->rbp == 0x00000007eefe2c60ull);       // frame pointer is just above the stack pointer
    CHECK(m->rdi == 0x0000000880f4c540ull && m->rdx == 0x49);
    CHECK((m->trapno & 0xFFFF) == 1 && m->fs == 0x13 && m->gs == 0x1b);
    CHECK(sizeof(ps5_mctx) >= 200);
    if (g_fail == 0) std::puts("ALL PASS");
    return g_fail ? 1 : 0;
}
