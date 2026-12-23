/* dmread: reads a small block (at most 4096 bytes) of the game's own address space from INSIDE the game, for pages the
 * daemon's kernel copy refuses (direct-memory / DEVICE mappings). Read-only: it never writes game memory.
 *
 * Protocol (files under /data/ps5_mod_env/plugin_logs/):
 *   dmread.req   text "<id> <hex addr> <decimal len>\n", written by the host AFTER it checked the VM map (page readable,
 *                inside ONE mapping, len <= 4096).
 *   dmread.bin   the bytes (written first), then
 *   dmread.done  "OK <id> <addr> <len>\n" or "ERR <id> <reason>\n" (written last: the host waits for this file).
 * The plugin is injected ONCE per game run. Its thread polls for dmread.req every 100 ms, deletes the request, serves
 * it, and keeps polling; dmread.ready holds the game's pid while it runs, dmread.stop ends the thread.
 * The read runs in its own thread so a stalled page never blocks the injector; the host gives up after its timeout
 * and does NOT retry (a stalled game thread stays stalled until the game is closed).
 */
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#include "ps5mod.h"

#define DM_DIR "/data/ps5_mod_env/plugin_logs"
#define DM_MAX 4096

static unsigned char g_buf[DM_MAX];

static uint64_t g_id;   /* request id: the host matches it, so a stale answer or request can never be mistaken for a new one */

static uint64_t parse_dec(const char* b, size_t* i, int* ok) {
    uint64_t v = 0;
    int d = 0;
    for (; b[*i] >= '0' && b[*i] <= '9'; ++*i) { v = v * 10 + (uint64_t)(b[*i] - '0'); ++d; }
    while (b[*i] == ' ') ++*i;
    *ok = d > 0;
    return v;
}

static int parse_req(uint64_t* addr, uint64_t* len) {
    char b[96];
    int fd = open(DM_DIR "/dmread.req", O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n <= 0) return -1;
    b[n] = 0;
    size_t i = 0;
    uint64_t a = 0, l = 0;
    int digits = 0;
    g_id = parse_dec(b, &i, &digits);   /* "<id> <hex addr> <len>" */
    if (!digits) return -1;
    if (b[i] == '0' && (b[i + 1] == 'x' || b[i + 1] == 'X')) i += 2;
    for (; b[i]; ++i) {
        char c = b[i];
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) break;
        a = (a << 4) | (uint64_t)v;
        ++digits;
    }
    if (!digits) return -1;
    while (b[i] == ' ') ++i;
    digits = 0;
    for (; b[i] >= '0' && b[i] <= '9'; ++i) { l = l * 10 + (uint64_t)(b[i] - '0'); ++digits; }
    if (!digits) return -1;
    *addr = a;
    *len = l;
    return 0;
}

static void put_done(const char* text) {
    int fd = open(DM_DIR "/dmread.done", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    size_t n = 0;
    while (text[n]) ++n;
    (void)!write(fd, text, n);
    close(fd);
}

static void put_u64(char* out, size_t* pos, uint64_t v, int hex);

static void put_err(const char* why) {
    char msg[120];
    size_t pos = 0;
    msg[pos++] = 'E'; msg[pos++] = 'R'; msg[pos++] = 'R'; msg[pos++] = ' ';
    put_u64(msg, &pos, g_id, 0);
    msg[pos++] = ' ';
    while (*why && pos < sizeof(msg) - 2) msg[pos++] = *why++;
    msg[pos++] = '\n';
    msg[pos] = 0;
    put_done(msg);
}

static void put_u64(char* out, size_t* pos, uint64_t v, int hex) {
    char t[20];
    int n = 0;
    uint64_t base = hex ? 16 : 10;
    if (v == 0) t[n++] = '0';
    while (v) { uint64_t d = v % base; t[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= base; }
    while (n) out[(*pos)++] = t[--n];
}

static void serve_one(void) {
    uint64_t addr = 0, len = 0;
    int pr = parse_req(&addr, &len);
    unlink(DM_DIR "/dmread.req");   /* one request = one read, never served twice */
    if (pr != 0) { put_err("bad request file"); return; }
    if (len == 0 || len > DM_MAX) { put_err("length must be 1..4096"); return; }
    if (addr + len < addr) { put_err("address overflow"); return; }
    ps5mod_log_hex("INFO", "reading from inside the game, addr", addr);
    const volatile unsigned char* p = (const volatile unsigned char*)(uintptr_t)addr;
    for (uint64_t i = 0; i < len; ++i) g_buf[i] = p[i];   /* a stall would hang HERE, in this thread only */
    int fd = open(DM_DIR "/dmread.bin", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) { put_err("cannot write dmread.bin"); return; }
    ssize_t w = write(fd, g_buf, (size_t)len);
    close(fd);
    if (w != (ssize_t)len) { put_err("short write"); return; }
    char msg[80];
    size_t pos = 0;
    msg[pos++] = 'O'; msg[pos++] = 'K'; msg[pos++] = ' ';
    put_u64(msg, &pos, g_id, 0);
    msg[pos++] = ' ';
    put_u64(msg, &pos, addr, 1);
    msg[pos++] = ' ';
    put_u64(msg, &pos, len, 0);
    msg[pos++] = '\n';
    msg[pos] = 0;
    put_done(msg);
    ps5mod_log("INFO", "read done");
}

static int file_exists(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

static void* worker(void* arg) {
    (void)arg;
    char pidtxt[24];
    size_t pos = 0;
    put_u64(pidtxt, &pos, (uint64_t)getpid(), 0);
    pidtxt[pos++] = '\n';
    int fd = open(DM_DIR "/dmread.ready", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) { (void)!write(fd, pidtxt, pos); close(fd); }
    for (;;) {
        if (file_exists(DM_DIR "/dmread.stop")) break;
        if (file_exists(DM_DIR "/dmread.req")) serve_one();
        usleep(100000);
    }
    unlink(DM_DIR "/dmread.ready");
    unlink(DM_DIR "/dmread.stop");
    ps5mod_log("INFO", "stopped");
    return NULL;
}

int module_start(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    ps5mod_log_open("dmread");
    unlink(DM_DIR "/dmread.done");
    unlink(DM_DIR "/dmread.stop");
    unlink(DM_DIR "/dmread.req");   /* a request left over from an earlier run must not be served */
    pthread_t th;
    if (pthread_create(&th, NULL, worker, NULL) != 0) put_err("pthread_create failed");
    return 0;
}

int module_stop(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    ps5mod_log_close();
    return 0;
}
