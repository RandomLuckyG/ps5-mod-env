/* Signal-frame layout of this console (firmware 13.60), decoded from a real SIGILL dump on Stormboy (2026-12-23).
 * The SDK header puts uc_mcontext at byte 16; on the console the machine context starts at byte 64 (qword 8).
 * Evidence: qword 28 equalled the address of the executed `ud2`; the next qwords were cs 0x43, rflags 0x10202,
 * rsp (close to rbp) and ss 0x3b. Plain C, no includes beyond stdint/stddef, so a PC test can check it. */
#ifndef CRASH_CTX_H
#define CRASH_CTX_H

#include <stddef.h>
#include <stdint.h>

#define PS5_UCONTEXT_MCTX_OFFSET 64

struct ps5_mctx {
    uint64_t onstack, rdi, rsi, rdx, rcx, r8, r9, rax, rbx, rbp, r10, r11, r12, r13, r14, r15;
    uint32_t trapno;
    uint16_t fs, gs;
    uint64_t addr;
    uint32_t flags;
    uint16_t es, ds;
    uint64_t err, rip, cs, rflags, rsp, ss;
};

#ifdef __cplusplus
#define PS5_STATIC_ASSERT static_assert
#else
#define PS5_STATIC_ASSERT _Static_assert
#endif

PS5_STATIC_ASSERT(offsetof(struct ps5_mctx, rip) == 160, "rip must be qword 20 of the context (qword 28 of the frame)");
PS5_STATIC_ASSERT(offsetof(struct ps5_mctx, ss) == 192, "ss must be qword 24 of the context");

static inline const struct ps5_mctx* ps5_mctx_of(const void* ucontext) {
    return (const struct ps5_mctx*)((const unsigned char*)ucontext + PS5_UCONTEXT_MCTX_OFFSET);
}

#endif
