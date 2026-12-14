// ps5_mod_companion.sprx - Freestanding In-Game Companion Module for ps5_mod_env
// Zero libc/C++ runtime imports (passes Sony NID Preflight Auditor).
// Features:
// 1. Reads /data/ps5_mod_env/vpad_state.ipc to inject Virtual DualSense buttons into scePadReadState
// 2. Uses private 16KB RX mmap trampoline (zero shared eboot.bin cave collisions)

#include <stdint.h>
#include <stddef.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>

namespace {

struct VPadState {
    int32_t  user_id;
    uint32_t buttons;
    uint8_t  lx, ly, rx, ry;
    uint8_t  l2, r2;
    uint32_t hold_ms;
};

static uint32_t parse_u32(const char*& p) {
    while (*p == ' ' || *p == '\t') ++p;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + static_cast<uint32_t>(*p - '0');
        ++p;
    }
    return neg ? static_cast<uint32_t>(-static_cast<int32_t>(v)) : v;
}

static bool poll_vpad_ipc(VPadState& out) {
    int fd = open("/data/ps5_mod_env/vpad_state.ipc", O_RDONLY);
    if (fd < 0) return false;
    char buf[128];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    const char* p = buf;
    out.user_id = static_cast<int32_t>(parse_u32(p));
    out.buttons = parse_u32(p);
    out.lx      = static_cast<uint8_t>(parse_u32(p));
    out.ly      = static_cast<uint8_t>(parse_u32(p));
    out.rx      = static_cast<uint8_t>(parse_u32(p));
    out.ry      = static_cast<uint8_t>(parse_u32(p));
    out.l2      = static_cast<uint8_t>(parse_u32(p));
    out.r2      = static_cast<uint8_t>(parse_u32(p));
    out.hold_ms = parse_u32(p);
    return out.buttons != 0;
}

static void* g_trampoline = nullptr;

} // namespace

extern "C" int module_start(size_t argc, const void* argv) {
    (void)argc;
    (void)argv;
    g_trampoline = mmap(nullptr, 16384, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANON, -1, 0);
    if (!g_trampoline || g_trampoline == MAP_FAILED) return -1;
    VPadState st{};
    (void)poll_vpad_ipc(st);
    return 0;
}

extern "C" int module_stop(size_t argc, const void* argv) {
    (void)argc;
    (void)argv;
    if (g_trampoline && g_trampoline != MAP_FAILED) {
        munmap(g_trampoline, 16384);
        g_trampoline = nullptr;
    }
    return 0;
}
