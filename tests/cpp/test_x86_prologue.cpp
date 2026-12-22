#include "x86_prologue.hpp"

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

using namespace ps5mod::x86p;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static std::vector<uint8_t> hex(const char* s) {
    std::vector<uint8_t> v;
    for (; s[0] && s[1]; s += 2) { unsigned x; sscanf(s, "%2x", &x); v.push_back(static_cast<uint8_t>(x)); }
    return v;
}

int main() {
    size_t n = 0;
    // The libkernel open() prologue seen on the console: 14 bytes end in the middle of "sub rsp, 0xd8" (7 bytes at offset 13).
    auto open_pro = hex("554889e54157415641554154534881ecd80000004189f64989ff84c07437");
    CHECK(stolen_length(open_pro.data(), open_pro.size(), 14, n) == Kind::Ok && n == 20);
    // Boundary already at 14: push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; (13) + nop(1)
    auto exact = hex("554889e5415741564155415453" "90" "c3");
    CHECK(stolen_length(exact.data(), exact.size(), 14, n) == Kind::Ok && n == 14);
    // RIP-relative operand inside the displaced bytes: mov rax,[rip+0x1234]
    auto ripr = hex("488b0534120000" "4889e5" "4889e5" "90");
    CHECK(stolen_length(ripr.data(), ripr.size(), 14, n) == Kind::PositionDependent);
    // call rel32 in the displaced bytes
    std::string cs = "55e800100000" "4889e54889e59090909090";
    auto callv = hex(cs.c_str());
    CHECK(stolen_length(callv.data(), callv.size(), 14, n) == Kind::PositionDependent);
    // short jump
    auto jmp = hex("55" "7405" "4889e54889e5909090909090");
    CHECK(stolen_length(jmp.data(), jmp.size(), 14, n) == Kind::PositionDependent);
    // VEX is not known to the small decoder: Unknown, never a guess
    auto vex = hex("c5f82985" "30ffffff" "c5f8298d40ffffff");
    CHECK(stolen_length(vex.data(), vex.size(), 14, n) == Kind::Unknown);
    // truncated buffer
    auto cut = hex("554889e5");
    CHECK(stolen_length(cut.data(), cut.size(), 14, n) == Kind::Unknown);
    // SIB and displacement forms: mov [rsp+8], rdi ; mov rax,[rbp-0x10] ; mov dword [rax*4+0x10],1 (disp32 with no base)
    auto sib = hex("48897c2408" "488b45f0" "c7048510000000" "01000000" "90");
    CHECK(stolen_length(sib.data(), sib.size(), 14, n) == Kind::Ok && n == 5 + 4 + 11);
    // endbr64 and mov r32, imm32 / movabs
    auto mov = hex("f30f1efa" "b82a000000" "48b8" "0102030405060708" "90");
    CHECK(stolen_length(mov.data(), mov.size(), 14, n) == Kind::Ok && n == 4 + 5 + 10);
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
