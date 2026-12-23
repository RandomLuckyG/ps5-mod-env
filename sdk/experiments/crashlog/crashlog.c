/* Crash logger (LIMITATIONS.md item 4). Installs a handler for SIGILL, SIGBUS, SIGSEGV and SIGFPE inside the game,
 * writes the fault address and the registers to /data/ps5_mod_env/plugin_logs/crashlog.log, then puts the previous
 * handler back and returns. The faulting instruction runs again, faults again, and now the game's own handler (or the
 * default action) takes it: the game dies exactly as it would without this plugin. Nothing is swallowed.
 *
 * Build: make -C sdk experiments   (crashlog.sprx = handler only; crashlog_selftest.sprx also executes `ud2` on
 * purpose from module_start, so the game DIES on load: only for the console experiment in docs/CONSOLE_EXPERIMENTS.md).
 *
 * STATUS: run in Stormboy on 2026-12-23: `sigaction` works, the handler fired, signal and fault address were right and
 * the register layout was decoded from a raw dump (crash_ctx.h). Not yet run on a crash that really kills the game. The handler only calls log functions that
 * use open/write on a static buffer (no malloc), but that is not proven signal-safe on this system.
 */
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#include "crash_ctx.h"
#include "ps5mod.h"

#define NSIG_USED 4
static const int kSignals[NSIG_USED] = {SIGILL, SIGBUS, SIGSEGV, SIGFPE};
static struct sigaction g_old[NSIG_USED];
static volatile int g_installed;
static volatile int g_in_handler;

static int slot_of(int sig) {
    for (int i = 0; i < NSIG_USED; ++i)
        if (kSignals[i] == sig) return i;
    return -1;
}

static void restore_old(int sig) {
    int i = slot_of(sig);
    if (i >= 0) sigaction(sig, &g_old[i], NULL);
}

static void on_fault(int sig, siginfo_t* si, void* vctx) {
    if (!g_in_handler) {  /* a second fault inside the handler goes straight to the old handler */
        g_in_handler = 1;
        const ucontext_t* uc = (const ucontext_t*)vctx;
        ps5mod_log_hex("CRASH", "signal", (uint64_t)sig);
        if (si) {
            ps5mod_log_hex("CRASH", "si_code", (uint64_t)(int64_t)si->si_code);
            ps5mod_log_hex("CRASH", "fault_addr", (uint64_t)(uintptr_t)si->si_addr);
        }
        if (uc) {
            /* the SDK's ucontext_t does not match this console: see crash_ctx.h */
            const struct ps5_mctx* m = ps5_mctx_of(vctx);
            ps5mod_log_hex("CRASH", "rip", m->rip);
            ps5mod_log_hex("CRASH", "rsp", m->rsp);
            ps5mod_log_hex("CRASH", "rbp", m->rbp);
            ps5mod_log_hex("CRASH", "rax", m->rax);
            ps5mod_log_hex("CRASH", "rbx", m->rbx);
            ps5mod_log_hex("CRASH", "rcx", m->rcx);
            ps5mod_log_hex("CRASH", "rdx", m->rdx);
            ps5mod_log_hex("CRASH", "rsi", m->rsi);
            ps5mod_log_hex("CRASH", "rdi", m->rdi);
            ps5mod_log_hex("CRASH", "r8", m->r8);
            ps5mod_log_hex("CRASH", "r9", m->r9);
            ps5mod_log_hex("CRASH", "r10", m->r10);
            ps5mod_log_hex("CRASH", "r11", m->r11);
            ps5mod_log_hex("CRASH", "r12", m->r12);
            ps5mod_log_hex("CRASH", "r13", m->r13);
            ps5mod_log_hex("CRASH", "r14", m->r14);
            ps5mod_log_hex("CRASH", "r15", m->r15);
            ps5mod_log_hex("CRASH", "rflags", m->rflags);
            ps5mod_log_hex("CRASH", "cs", m->cs);
            ps5mod_log_hex("CRASH", "ss", m->ss);
            ps5mod_log_hex("CRASH", "err", m->err);
        }
        ps5mod_log("CRASH", "passing the signal on to the previous handler");
    }
    restore_old(sig);
    /* returning re-executes the faulting instruction: it faults again and the old handler / default action runs */
}

#ifdef CRASHLOG_SELFTEST_XO
/* A game thread reads a byte of libkernel's execute-only code: the kernel kills it with SYSTEM_XO_VIOLATION (no POSIX signal). */
static void* crash_thread(void* arg) {
    (void)arg;
    volatile unsigned char* p = (volatile unsigned char*)(uintptr_t)&sigaction;
    ps5mod_log_hex("INFO", "XO-SELFTEST reading code byte at", (uint64_t)(uintptr_t)p);
    unsigned char v = *p;
    ps5mod_log_hex("INFO", "XO-SELFTEST read survived, value", v);
    return NULL;
}
#endif

#ifdef CRASHLOG_SELFTEST_THREAD
/* A real crash inside the game: a new thread of the game process executes `ud2`; the signal is delivered to THAT thread. */
static void* crash_thread(void* arg) {
    (void)arg;
    uint64_t where;
    __asm__ volatile("lea 1f(%%rip), %0" : "=r"(where));
    ps5mod_log_hex("INFO", "THREAD-SELFTEST ud2 address (the log must show this as rip)", where);
    __asm__ volatile("1: ud2");
    return NULL;
}
#endif

static int install(void) {
    for (int i = 0; i < NSIG_USED; ++i) {
        struct sigaction sa;
        sa.sa_sigaction = on_fault;
        sa.sa_flags = SA_SIGINFO;
        for (size_t b = 0; b < sizeof(sa.sa_mask); ++b) ((unsigned char*)&sa.sa_mask)[b] = 0;  /* no libc: sigemptyset is not in libkernel */
        if (sigaction(kSignals[i], &sa, &g_old[i]) != 0) {
            for (int j = 0; j < i; ++j) sigaction(kSignals[j], &g_old[j], NULL);  /* undo what was installed */
            return -1;
        }
    }
    g_installed = 1;
    return 0;
}

int module_start(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    if (ps5mod_check_abi(PS5MOD_ABI_VERSION) != PS5MOD_OK) return -1;
    if (ps5mod_log_open("crashlog") != PS5MOD_OK) return -2;
    int r = install();
    ps5mod_log_hex("INFO", "install_result(0=ok)", (uint64_t)(int64_t)r);
    if (r != 0) {
        ps5mod_log("FAIL", "sigaction failed, no handler installed");
        return -3;
    }
    ps5mod_log("INFO", "crash handler installed for SIGILL, SIGBUS, SIGSEGV, SIGFPE");
#if defined(CRASHLOG_SELFTEST_THREAD) || defined(CRASHLOG_SELFTEST_XO)
    pthread_t th;
    int pr = pthread_create(&th, NULL, crash_thread, NULL);
    ps5mod_log_hex("INFO", "pthread_create(0=ok)", (uint64_t)(int64_t)pr);
#endif
#ifdef CRASHLOG_SELFTEST
    uint64_t where;
    __asm__ volatile("lea 1f(%%rip), %0" : "=r"(where));
    ps5mod_log_hex("INFO", "SELFTEST ud2 address (the log must show this as rip)", where);
    ps5mod_log("INFO", "SELFTEST: executing ud2 now; the game is expected to die");
    __asm__ volatile("1: ud2");
#endif
    return 0;
}

int module_stop(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    if (g_installed) {
        for (int i = 0; i < NSIG_USED; ++i) sigaction(kSignals[i], &g_old[i], NULL);
        g_installed = 0;
    }
    ps5mod_log("INFO", "crash handler removed");
    ps5mod_log_close();
    return 0;
}
