/* ps5mod library 1.0: thin system layer over the pure helpers in ps5mod_core.h.
 * Imports (all libkernel): open, close, read, write, mkdir, sceKernelSendNotificationRequest.
 * NOT VERIFIED ON A CONSOLE: the file log, notification and pad file paths have not been run inside a game yet
 * (see sdk/experiments/probe and docs/SDK_DESIGN.md). */
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ps5mod.h"
#include "ps5mod_core.h"

typedef struct pm_notify_request {
    char reserved[45];
    char message[3075];
} pm_notify_request;
extern int sceKernelSendNotificationRequest(int device, pm_notify_request* req, size_t size, int blocking);

static char g_name[40];
static char g_path[96];
static int g_fd = -1;
static pm_notify_request g_req; /* static: zero-initialised without needing memset */

uint32_t ps5mod_abi_version(void) { return PS5MOD_ABI_VERSION; }

uint32_t ps5mod_capabilities(void) { return PS5MOD_CAP_LOG | PS5MOD_CAP_NOTIFY | PS5MOD_CAP_AOB | PS5MOD_CAP_PAD; }

int ps5mod_check_abi(uint32_t wanted) {
    if ((wanted >> 16) != PS5MOD_ABI_MAJOR) return PS5MOD_E_UNSUPPORTED;
    if ((wanted & 0xFFFFu) > PS5MOD_ABI_MINOR) return PS5MOD_E_UNSUPPORTED;
    return PS5MOD_OK;
}

int ps5mod_log_open(const char* name) {
    if (!pm_valid_name(name)) return PS5MOD_E_INVALID;
    if (g_fd >= 0) { close(g_fd); g_fd = -1; }
    if (pm_log_path(name, g_path, sizeof(g_path)) == 0) return PS5MOD_E_INVALID;
    mkdir("/data/ps5_mod_env", 0755);
    mkdir("/data/ps5_mod_env/plugin_logs", 0755);
    g_fd = open(g_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_fd < 0) return PS5MOD_E_IO;
    size_t n = pm_strlen(name);
    for (size_t i = 0; i < n; ++i) g_name[i] = name[i];
    g_name[n] = 0;
    return PS5MOD_OK;
}

int ps5mod_log(const char* level, const char* message) {
    char line[PS5MOD_MAX_MSG + 64];
    if (g_fd < 0) return PS5MOD_E_INVALID;
    if (!message) return PS5MOD_E_INVALID;
    size_t n = pm_format_line(level, g_name, message, line, sizeof(line));
    return write(g_fd, line, n) == (ssize_t)n ? PS5MOD_OK : PS5MOD_E_IO;
}

int ps5mod_log_hex(const char* level, const char* label, uint64_t value) {
    char buf[PS5MOD_MAX_MSG];
    size_t o = 0;
    for (size_t i = 0; label && label[i] && o < 400; ++i) buf[o++] = label[i];
    buf[o++] = '='; buf[o++] = '0'; buf[o++] = 'x';
    for (int sh = 60; sh >= 0; sh -= 4) buf[o++] = "0123456789abcdef"[(value >> sh) & 0xF];
    buf[o] = 0;
    return ps5mod_log(level, buf);
}

void ps5mod_log_close(void) {
    if (g_fd >= 0) { close(g_fd); g_fd = -1; }
}

int ps5mod_notify(const char* message) {
    if (!message) return PS5MOD_E_INVALID;
    size_t n = pm_strlen(message);
    if (n >= sizeof(g_req.message)) n = sizeof(g_req.message) - 1;
    for (size_t i = 0; i < n; ++i) g_req.message[i] = message[i];
    g_req.message[n] = 0;
    return sceKernelSendNotificationRequest(0, &g_req, sizeof(g_req), 0) == 0 ? PS5MOD_OK : PS5MOD_E_IO;
}

int ps5mod_aob_find(const void* base, size_t len, const char* pattern, size_t* out_offset) {
    return pm_aob_find((const uint8_t*)base, len, pattern, out_offset);
}

int ps5mod_pad_read_virtual(ps5mod_pad_state* out) {
    char buf[128];
    if (!out) return PS5MOD_E_INVALID;
    int fd = open("/data/ps5_mod_env/vpad_state.ipc", O_RDONLY);
    if (fd < 0) return PS5MOD_E_IO;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return PS5MOD_E_IO;
    buf[n] = 0;
    return pm_parse_pad(buf, out);
}

int ps5mod_hook_ret_int(uint64_t image_rva, int64_t value, ps5mod_hook* out) {
    (void)image_rva; (void)value; (void)out;
    return PS5MOD_E_UNSUPPORTED; /* design only, see docs/SDK_DESIGN.md */
}

int ps5mod_hook_remove(ps5mod_hook* hook) {
    (void)hook;
    return PS5MOD_E_UNSUPPORTED;
}
