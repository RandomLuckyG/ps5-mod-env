/* ps5mod.h - plugin SDK for ps5_mod_env (stable C ABI, versioned).
 *
 * Plugins are freestanding: they may import only libkernel (see the Sony NID preflight in the host tools), so this
 * library uses nothing but open/read/write/close/mmap/usleep and sceKernelSendNotificationRequest.
 *
 * VERSION 0.1 - EXPERIMENTAL. Nothing here has run on a console yet and the ABI may change in any release:
 * while the major version is 0, a plugin works only with a library of exactly the same version (ps5mod_check_abi).
 * From 1.0 on: PS5MOD_ABI_MAJOR changes on a breaking change (struct layout, removed or changed function),
 * PS5MOD_ABI_MINOR on additions, and a plugin built against 1.x works with every library 1.y, y >= x.
 *
 * Status of each feature is reported at run time by ps5mod_capabilities(); a feature that is not verified on
 * a console returns PS5MOD_E_UNSUPPORTED instead of pretending to work.
 */
#ifndef PS5MOD_H
#define PS5MOD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS5MOD_ABI_MAJOR 0
#define PS5MOD_ABI_MINOR 1
#define PS5MOD_ABI_VERSION ((PS5MOD_ABI_MAJOR << 16) | PS5MOD_ABI_MINOR)

/* Error codes (negative) */
#define PS5MOD_OK 0
#define PS5MOD_E_INVALID (-1)      /* bad argument */
#define PS5MOD_E_IO (-2)           /* open/read/write failed */
#define PS5MOD_E_UNSUPPORTED (-3)  /* feature not implemented / not verified on a console */
#define PS5MOD_E_NOT_FOUND (-4)    /* pattern not found */
#define PS5MOD_E_TOO_LONG (-5)

/* Capability bits returned by ps5mod_capabilities() */
#define PS5MOD_CAP_LOG (1u << 0)     /* file log under /data/ps5_mod_env/plugin_logs */
#define PS5MOD_CAP_NOTIFY (1u << 1)  /* toast via sceKernelSendNotificationRequest */
#define PS5MOD_CAP_AOB (1u << 2)     /* pattern search in a readable memory range */
#define PS5MOD_CAP_PAD (1u << 3)     /* virtual pad state written by the daemon */
#define PS5MOD_CAP_HOOKS (1u << 4)   /* daemon-mediated hooks (only work while the operator set "plugin_hooks": true) */

/* The ABI version this library was built with, and the features it implements. */
uint32_t ps5mod_abi_version(void);
uint32_t ps5mod_capabilities(void);
/* Returns PS5MOD_OK when the library can serve a plugin built against `wanted`: same major and minor <= ours, except
 * that major 0 (experimental) requires the exact same version. */
int ps5mod_check_abi(uint32_t wanted);

/* ---- logging ----
 * Appends "<level> [<name>] message\n" to /data/ps5_mod_env/plugin_logs/<name>.log (read it with GET /fs).
 * `name` is 1..32 chars of [A-Za-z0-9_-]. Messages are cut at 480 bytes. */
int ps5mod_log_open(const char* name);
int ps5mod_log(const char* level, const char* message);
int ps5mod_log_hex(const char* level, const char* label, uint64_t value);
void ps5mod_log_close(void);

/* ---- notifications ---- */
int ps5mod_notify(const char* message);

/* ---- pattern search ----
 * `pattern` is "48 8B ?? 05" (hex bytes, ?? or ? or * wildcards). Searches [base, base+len) which the CALLER
 * guarantees is readable (execute-only pages fault). On success *out_offset is the first match. */
int ps5mod_aob_find(const void* base, size_t len, const char* pattern, size_t* out_offset);

/* ---- virtual pad ----
 * Reads the state the daemon publishes in /data/ps5_mod_env/vpad_state.ipc (virtual controller, see the /pad endpoints). */
typedef struct ps5mod_pad_state {
    int32_t user_id;
    uint32_t buttons;
    uint8_t lx, ly, rx, ry;
    uint8_t l2, r2;
    uint16_t reserved;
    uint32_t hold_ms;
} ps5mod_pad_state;
int ps5mod_pad_read_virtual(ps5mod_pad_state* out);

/* ---- hooks (daemon-mediated, see docs/SDK_DESIGN.md) ----
 * The plugin never patches code itself: it writes a request file and the daemon applies it with its own hook engine,
 * only while the operator enabled "plugin_hooks" in config.json, only for a process the daemon injected this plugin into,
 * with every existing guard (game-process lock, write whitelist). Each call waits up to 3 s for the daemon's answer.
 * Returns PS5MOD_E_UNSUPPORTED when the operator has not enabled plugin hooks, PS5MOD_E_INVALID when the daemon refused
 * the request (bad address, too many hooks, not your hook), PS5MOD_E_IO when it did not answer or failed.
 * ps5mod_hook_ret_int makes the function at image_rva return `value` (the first 11 bytes of the function are replaced
 * by `mov rax, value; ret`, so it fits only functions that do not need their original code); hooks are removed by
 * ps5mod_hook_remove or automatically when the game exits. */
typedef struct ps5mod_hook {
    uint32_t id;
    uint32_t reserved;
} ps5mod_hook;
int ps5mod_hook_ret_int(uint64_t image_rva, int64_t value, ps5mod_hook* out);
int ps5mod_hook_remove(ps5mod_hook* hook);

#ifdef __cplusplus
}
#endif
#endif /* PS5MOD_H */
