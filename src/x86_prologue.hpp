#pragma once

// Instruction-boundary check for inline hooks (x86-64). A hook overwrites the first 14 bytes of a function and runs
// the displaced bytes from a trampoline. That is only correct when the 14 bytes end exactly where an instruction
// ends (otherwise the jump back lands in the middle of one), and when none of the displaced instructions depends on
// its own address (RIP-relative operands, relative jumps and calls). This is a deliberately small length decoder for
// the instructions found in function prologues; anything it does not know makes the result Unknown, never a guess.
// Pure logic, tested on a PC (tests/cpp/test_x86_prologue.cpp).

#include <stddef.h>
#include <stdint.h>

namespace ps5mod {
namespace x86p {

enum class Kind { Ok, Unknown, PositionDependent };

struct Insn {
    size_t len = 0;           // 0 = not decoded
    bool position_dependent = false;
};

// Length of the ModRM byte, SIB and displacement that start at p[0]. Returns 0 on truncation.
inline size_t modrm_len(const uint8_t* p, size_t avail, bool& rip_rel) {
    if (avail < 1) return 0;
    const uint8_t mod = p[0] >> 6, rm = p[0] & 7;
    size_t n = 1;
    if (mod == 3) return n;
    if (rm == 4) {                      // SIB follows
        if (avail < 2) return 0;
        n++;
        if (mod == 0 && (p[1] & 7) == 5) n += 4;
    } else if (mod == 0 && rm == 5) {   // [rip + disp32]
        rip_rel = true;
        n += 4;
    }
    if (mod == 1) n += 1;
    else if (mod == 2) n += 4;
    return n <= avail ? n : 0;
}

inline Insn decode(const uint8_t* p, size_t avail) {
    Insn r;
    size_t i = 0;
    bool opsize16 = false, rex_w = false;
    while (i < avail && (p[i] == 0x66 || p[i] == 0xF2 || p[i] == 0xF3 || p[i] == 0x2E || p[i] == 0x3E ||
                         p[i] == 0x26 || p[i] == 0x36 || p[i] == 0x64 || p[i] == 0x65)) {
        if (p[i] == 0x66) opsize16 = true;
        i++;
    }
    if (i < avail && (p[i] & 0xF0) == 0x40) { rex_w = (p[i] & 8) != 0; i++; }
    if (i >= avail) return r;
    const uint8_t op = p[i++];
    bool rip = false;
    size_t extra = 0;   // immediate bytes
    bool modrm = false;

    if (op == 0x0F) {
        if (i >= avail) return r;
        const uint8_t op2 = p[i++];
        if (op2 == 0x1E || op2 == 0x1F || (op2 >= 0x40 && op2 <= 0x4F) || op2 == 0xB6 || op2 == 0xB7 ||
            op2 == 0xBE || op2 == 0xBF || op2 == 0xAF || (op2 >= 0x90 && op2 <= 0x9F) ||
            op2 == 0x10 || op2 == 0x11 || op2 == 0x28 || op2 == 0x29 || op2 == 0x6F || op2 == 0x7F ||
            op2 == 0x6E || op2 == 0x7E || op2 == 0xEF || op2 == 0xD6) {
            modrm = true;
        } else if (op2 >= 0x80 && op2 <= 0x8F) {   // jcc rel32
            r.len = i + 4 <= avail ? i + 4 : 0;
            r.position_dependent = true;
            return r;
        } else {
            return r;
        }
    } else if (op >= 0x50 && op <= 0x5F) {          // push/pop reg
    } else if (op == 0x90 || op == 0xC3 || op == 0xC9 || op == 0xCC) {
    } else if (op < 0x40 && (op & 7) <= 3) {        // add/or/adc/sbb/and/sub/xor/cmp r/m, r  and r, r/m
        modrm = true;
    } else if (op < 0x40 && (op & 7) == 4) {        // arithmetic al, imm8
        extra = 1;
    } else if (op < 0x40 && (op & 7) == 5) {        // arithmetic eax, imm32
        extra = opsize16 ? 2 : 4;
    } else if (op == 0x63 || op == 0x84 || op == 0x85 || (op >= 0x86 && op <= 0x8B) || op == 0x8D) {
        modrm = true;
    } else if (op == 0x80 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6) {
        modrm = true; extra = 1;
    } else if (op == 0x81 || op == 0xC7) {
        modrm = true; extra = opsize16 ? 2 : 4;
    } else if (op == 0x68) {
        extra = 4;
    } else if (op == 0x6A) {
        extra = 1;
    } else if (op >= 0xB0 && op <= 0xB7) {
        extra = 1;
    } else if (op >= 0xB8 && op <= 0xBF) {
        extra = rex_w ? 8 : (opsize16 ? 2 : 4);
    } else if (op == 0xE8 || op == 0xE9) {          // call/jmp rel32
        r.len = i + 4 <= avail ? i + 4 : 0;
        r.position_dependent = true;
        return r;
    } else if (op == 0xEB || (op >= 0x70 && op <= 0x7F)) {   // short jumps
        r.len = i + 1 <= avail ? i + 1 : 0;
        r.position_dependent = true;
        return r;
    } else {
        return r;
    }

    if (modrm) {
        size_t m = modrm_len(p + i, avail - i, rip);
        if (m == 0) return r;
        i += m;
    }
    i += extra;
    if (i > avail) return r;
    r.len = i;
    r.position_dependent = rip;
    return r;
}

// How many bytes starting at `code` must be displaced to cover at least `min_bytes` whole instructions.
//  Ok                -> out_len is that count (>= min_bytes), no displaced instruction depends on its address
//  PositionDependent -> a displaced instruction is RIP-relative or a relative jump/call: it cannot be copied as is
//  Unknown           -> an instruction was not recognised (or the buffer ended): nothing can be said
inline Kind stolen_length(const uint8_t* code, size_t avail, size_t min_bytes, size_t& out_len) {
    size_t total = 0;
    out_len = 0;
    while (total < min_bytes) {
        Insn in = decode(code + total, avail - total);
        if (in.len == 0) return Kind::Unknown;
        if (in.position_dependent) return Kind::PositionDependent;
        total += in.len;
    }
    out_len = total;
    return Kind::Ok;
}

}  // namespace x86p
}  // namespace ps5mod
