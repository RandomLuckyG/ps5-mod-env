/* hooktest: console experiment for daemon-mediated plugin hooks (limitation 5). It does nothing by itself: a thread
 * executes one command at a time from /data/ps5_mod_env/plugin_logs/hooktest.cmd and writes the answer to hooktest.out.
 *   cmd file:  "<n> install <rva hex> <value hex>\n"  |  "<n> remove <id>\n"  |  "<n> stop\n"
 *   out file:  "<n> <rc> <id>\n"  (rc is the ps5mod return code: 0 = OK, -3 = hooks disabled, -1 = refused, -2 = no answer)
 * The calls run in this thread, never in module_start, so the injector's remote call is not held up while the daemon
 * applies the request. */
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#include "ps5mod.h"

#define HT_DIR "/data/ps5_mod_env/plugin_logs"

static uint64_t parse_num(const char* b, size_t* i, int hex) {
    uint64_t v = 0;
    while (b[*i] == ' ') ++*i;
    if (hex && b[*i] == '0' && (b[*i + 1] == 'x' || b[*i + 1] == 'X')) *i += 2;
    for (;; ++*i) {
        char c = b[*i];
        int d = (c >= '0' && c <= '9') ? c - '0' : (hex && c >= 'a' && c <= 'f') ? c - 'a' + 10 : (hex && c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) break;
        v = v * (hex ? 16 : 10) + (uint64_t)d;
    }
    return v;
}

static void put_dec(char* o, size_t* p, int64_t v) {
    char t[24]; int n = 0;
    if (v < 0) { o[(*p)++] = '-'; v = -v; }
    if (v == 0) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) o[(*p)++] = t[--n];
}

static void answer(uint64_t n, int rc, uint32_t id) {
    char b[64]; size_t p = 0;
    put_dec(b, &p, (int64_t)n); b[p++] = ' ';
    put_dec(b, &p, rc); b[p++] = ' ';
    put_dec(b, &p, id); b[p++] = '\n';
    unlink(HT_DIR "/hooktest.out");   /* the host may have created it (root-owned): replace it, do not open it */
    int fd = open(HT_DIR "/hooktest.out", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    (void)!write(fd, b, p);
    close(fd);
}

static int exists(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

static void* worker(void* arg) {
    (void)arg;
    for (;;) {
        char b[96];
        int fd = open(HT_DIR "/hooktest.cmd", O_RDONLY);
        if (fd < 0) { usleep(100000); continue; }
        ssize_t n = read(fd, b, sizeof(b) - 1);
        close(fd);
        if (n <= 0 || b[n - 1] != '\n') { usleep(100000); continue; }
        b[n] = 0;
        unlink(HT_DIR "/hooktest.cmd");
        size_t i = 0;
        uint64_t seq = parse_num(b, &i, 0);
        while (b[i] == ' ') ++i;
        if (b[i] == 's') { answer(seq, 0, 0); ps5mod_log("INFO", "stopped"); return NULL; }
        ps5mod_hook h = {0, 0};
        int rc;
        if (b[i] == 'i') {
            i += 7;   /* "install" */
            uint64_t rva = parse_num(b, &i, 1);
            uint64_t val = parse_num(b, &i, 1);
            rc = ps5mod_hook_ret_int(rva, (int64_t)val, &h);
            ps5mod_log_hex("INFO", "install rc", (uint64_t)(int64_t)rc);
        } else {
            i += 6;   /* "remove" */
            h.id = (uint32_t)parse_num(b, &i, 0);
            uint32_t was = h.id;
            rc = ps5mod_hook_remove(&h);
            h.id = was;
            ps5mod_log_hex("INFO", "remove rc", (uint64_t)(int64_t)rc);
        }
        answer(seq, rc, h.id);
    }
}

int module_start(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    ps5mod_log_open("hooktest");
    ps5mod_log_hex("INFO", "caps", ps5mod_capabilities());
    unlink(HT_DIR "/hooktest.cmd");
    unlink(HT_DIR "/hooktest.out");
    pthread_t th;
    if (pthread_create(&th, NULL, worker, NULL) != 0) ps5mod_log("ERROR", "pthread_create failed");
    (void)exists;
    return 0;
}

int module_stop(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    ps5mod_log_close();
    return 0;
}
