#pragma once
// Entry patches written over the first bytes of a hooked function. Pure encoders (no memory access), unit-tested.
#include <cstdint>
#include <cstring>

namespace ps5mod {
namespace hookenc {

// 14-byte absolute indirect jump: FF 25 00 00 00 00 <u64 target>. The CPU reads the 8-byte operand as DATA, so this
// form cannot sit in execute-only code.
inline void abs_jmp14(uint8_t out[14], uint64_t target) {
    out[0] = 0xFF; out[1] = 0x25;
    out[2] = 0x00; out[3] = 0x00; out[4] = 0x00; out[5] = 0x00;
    memcpy(out + 6, &target, 8);
}

// 13-byte jump for EXECUTE-ONLY code (libkernel text on this firmware): mov r11, imm64 ; jmp r11
// (49 BB <u64> 41 FF E3). The address is part of the instruction stream, so no data read of the code is needed.
// r11 is a scratch register at a function entry and is clobbered. A jump placed in execute-only code with the
// 14-byte form killed the game with SYSTEM_XO_VIOLATION on a console (2026-12-23).
inline void xo_jmp13(uint8_t out[13], uint64_t target) {
    out[0] = 0x49; out[1] = 0xBB;
    memcpy(out + 2, &target, 8);
    out[10] = 0x41; out[11] = 0xFF; out[12] = 0xE3;
}

}  // namespace hookenc
}  // namespace ps5mod
