/* Pure helpers of the SDK: no system calls, valid C and C++ (so the PC unit tests can include it). */
#ifndef PS5MOD_CORE_H
#define PS5MOD_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "ps5mod.h"

#define PS5MOD_LOG_DIR "/data/ps5_mod_env/plugin_logs/"
#define PS5MOD_MAX_MSG 480

/* ABI compatibility rule (see ps5mod.h): major 0 = experimental = exact match only. */
static inline int pm_check_abi(uint32_t wanted, uint32_t major, uint32_t minor) {
    if ((wanted >> 16) != major) return PS5MOD_E_UNSUPPORTED;
    if (major == 0) return (wanted & 0xFFFFu) == minor ? PS5MOD_OK : PS5MOD_E_UNSUPPORTED;
    return (wanted & 0xFFFFu) <= minor ? PS5MOD_OK : PS5MOD_E_UNSUPPORTED;
}

static inline size_t pm_strlen(const char* s) { size_t n = 0; while (s && s[n]) ++n; return n; }

/* name: 1..32 chars of [A-Za-z0-9_-] */
static inline int pm_valid_name(const char* name) {
    size_t n = pm_strlen(name);
    if (n == 0 || n > 32) return 0;
    for (size_t i = 0; i < n; ++i) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return 1;
}

/* Writes PS5MOD_LOG_DIR + name + ".log" into out; returns length or 0 when it does not fit / name invalid. */
static inline size_t pm_log_path(const char* name, char* out, size_t cap) {
    if (!pm_valid_name(name)) return 0;
    size_t d = pm_strlen(PS5MOD_LOG_DIR), n = pm_strlen(name), total = d + n + 4;
    if (total + 1 > cap) return 0;
    for (size_t i = 0; i < d; ++i) out[i] = PS5MOD_LOG_DIR[i];
    for (size_t i = 0; i < n; ++i) out[d + i] = name[i];
    out[d + n] = '.'; out[d + n + 1] = 'l'; out[d + n + 2] = 'o'; out[d + n + 3] = 'g'; out[total] = 0;
    return total;
}

/* "<level> [<name>] <message>\n" (message cut at PS5MOD_MAX_MSG, control characters become '.').
 * Returns the number of bytes written (never more than cap); output is not NUL-terminated. */
static inline size_t pm_format_line(const char* level, const char* name, const char* msg, char* out, size_t cap) {
    size_t o = 0;
#define PM_PUT(ch) do { if (o < cap) out[o++] = (ch); } while (0)
    const char* lv = (level && level[0]) ? level : "INFO";
    for (size_t i = 0; lv[i] && i < 8; ++i) PM_PUT(lv[i]);
    PM_PUT(' '); PM_PUT('[');
    for (size_t i = 0; name && name[i] && i < 32; ++i) PM_PUT(name[i]);
    PM_PUT(']'); PM_PUT(' ');
    size_t n = pm_strlen(msg);
    if (n > PS5MOD_MAX_MSG) n = PS5MOD_MAX_MSG;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)msg[i];
        PM_PUT((c < 0x20 || c == 0x7F) ? '.' : (char)c);
    }
    if (o >= cap && cap > 0) o = cap - 1;
    PM_PUT('\n');
#undef PM_PUT
    return o;
}

static inline int pm_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

#define PM_MAX_PATTERN 64
/* Parses "48 8B ?? 05" into bytes/mask (mask 0 = wildcard). Returns the length, or 0 on error. */
static inline size_t pm_parse_pattern(const char* s, uint8_t* pat, uint8_t* mask) {
    size_t n = 0, i = 0;
    if (!s) return 0;
    while (s[i]) {
        while (s[i] == ' ' || s[i] == '\t') ++i;
        if (!s[i]) break;
        size_t j = i;
        while (s[j] && s[j] != ' ' && s[j] != '\t') ++j;
        size_t tl = j - i;
        if (n >= PM_MAX_PATTERN) return 0;
        if ((tl == 1 && (s[i] == '?' || s[i] == '*')) || (tl == 2 && s[i] == '?' && s[i + 1] == '?')) {
            pat[n] = 0; mask[n] = 0;
        } else if (tl == 2) {
            int hi = pm_hexval(s[i]), lo = pm_hexval(s[i + 1]);
            if (hi < 0 || lo < 0) return 0;
            pat[n] = (uint8_t)((hi << 4) | lo); mask[n] = 1;
        } else {
            return 0;
        }
        ++n;
        i = j;
    }
    return n;
}

/* Returns PS5MOD_OK / PS5MOD_E_NOT_FOUND / PS5MOD_E_INVALID. */
static inline int pm_aob_find(const uint8_t* base, size_t len, const char* pattern, size_t* out_offset) {
    uint8_t pat[PM_MAX_PATTERN], mask[PM_MAX_PATTERN];
    if (!base || !pattern || !out_offset) return PS5MOD_E_INVALID;
    size_t pl = pm_parse_pattern(pattern, pat, mask);
    if (pl == 0) return PS5MOD_E_INVALID;
    if (len < pl) return PS5MOD_E_NOT_FOUND;
    for (size_t i = 0; i + pl <= len; ++i) {
        size_t j = 0;
        while (j < pl && (!mask[j] || base[i + j] == pat[j])) ++j;
        if (j == pl) { *out_offset = i; return PS5MOD_OK; }
    }
    return PS5MOD_E_NOT_FOUND;
}

static inline uint32_t pm_parse_u32(const char** pp) {
    const char* p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    int neg = 0;
    if (*p == '-') { neg = 1; ++p; }
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10u + (uint32_t)(*p - '0'); ++p; }
    *pp = p;
    return neg ? (uint32_t)(0u - v) : v;
}

/* "user_id buttons lx ly rx ry l2 r2 hold_ms" as written by the daemon. */
static inline int pm_parse_pad(const char* text, ps5mod_pad_state* out) {
    if (!text || !out) return PS5MOD_E_INVALID;
    const char* p = text;
    ps5mod_pad_state st;
    st.user_id = (int32_t)pm_parse_u32(&p);
    st.buttons = pm_parse_u32(&p);
    st.lx = (uint8_t)pm_parse_u32(&p); st.ly = (uint8_t)pm_parse_u32(&p);
    st.rx = (uint8_t)pm_parse_u32(&p); st.ry = (uint8_t)pm_parse_u32(&p);
    st.l2 = (uint8_t)pm_parse_u32(&p); st.r2 = (uint8_t)pm_parse_u32(&p);
    st.reserved = 0;
    st.hold_ms = pm_parse_u32(&p);
    *out = st;
    return PS5MOD_OK;
}


/* ---- daemon-mediated hooks (docs/SDK_DESIGN.md) ----
 * The plugin writes /data/ps5_mod_env/plugin_requests/<pid>-<seq>.req (one line, ends with a newline); the daemon
 * (only while config.json has "plugin_hooks": true) answers with <pid>-<seq>.res: "OK <id>\n" or "ERR <word>\n". */
#define PS5MOD_REQ_DIR "/data/ps5_mod_env/plugin_requests/"

static inline size_t pm_put_dec(char* o, size_t cap, size_t pos, uint64_t v) {
    char tmp[20]; size_t n = 0;
    do { tmp[n++] = (char)('0' + (v % 10)); v /= 10; } while (v && n < sizeof(tmp));
    if (pos + n > cap) return 0;
    for (size_t i = 0; i < n; ++i) o[pos + i] = tmp[n - 1 - i];
    return pos + n;
}

static inline size_t pm_put_str(char* o, size_t cap, size_t pos, const char* s) {
    size_t n = pm_strlen(s);
    if (pos == 0 && n == 0) return 0;
    if (pos + n > cap) return 0;
    for (size_t i = 0; i < n; ++i) o[pos + i] = s[i];
    return pos + n;
}

static inline size_t pm_put_hex(char* o, size_t cap, size_t pos, uint64_t v) {   /* always 16 digits */
    if (pos + 16 > cap) return 0;
    for (int i = 0; i < 16; ++i) o[pos + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 0xF];
    return pos + 16;
}

/* PS5MOD_REQ_DIR "<pid>-<seq>.<ext>"; returns the length or 0 when it does not fit. ext is "req" or "res". */
static inline size_t pm_hook_path(uint32_t pid, uint32_t seq, const char* ext, char* out, size_t cap) {
    size_t p = pm_put_str(out, cap, 0, PS5MOD_REQ_DIR);
    if (!p) return 0;
    if (!(p = pm_put_dec(out, cap, p, pid))) return 0;
    if (!(p = pm_put_str(out, cap, p, "-"))) return 0;
    if (!(p = pm_put_dec(out, cap, p, seq))) return 0;
    if (!(p = pm_put_str(out, cap, p, "."))) return 0;
    if (!(p = pm_put_str(out, cap, p, ext))) return 0;
    if (p + 1 > cap) return 0;
    out[p] = 0;
    return p;
}

/* "ret_int <rva hex16> <value hex16>\n" */
static inline size_t pm_format_hook_ret_int(uint64_t rva, int64_t value, char* out, size_t cap) {
    size_t p = pm_put_str(out, cap, 0, "ret_int ");
    if (!p || !(p = pm_put_hex(out, cap, p, rva)) || !(p = pm_put_str(out, cap, p, " "))) return 0;
    if (!(p = pm_put_hex(out, cap, p, (uint64_t)value)) || !(p = pm_put_str(out, cap, p, "\n"))) return 0;
    return p;
}

/* "remove <id>\n" */
static inline size_t pm_format_hook_remove(uint32_t id, char* out, size_t cap) {
    size_t p = pm_put_str(out, cap, 0, "remove ");
    if (!p || !(p = pm_put_dec(out, cap, p, id)) || !(p = pm_put_str(out, cap, p, "\n"))) return 0;
    return p;
}

/* Parses the daemon's answer. PS5MOD_OK (and *id) for "OK <id>"; otherwise a negative code:
 *   "ERR disabled" -> PS5MOD_E_UNSUPPORTED (the operator has not enabled plugin hooks), "ERR invalid" -> PS5MOD_E_INVALID,
 *   anything else (refused, failed, unknown) -> PS5MOD_E_IO. Text that is not an answer yet -> PS5MOD_E_NOT_FOUND. */
static inline int pm_parse_hook_result(const char* text, size_t n, uint32_t* id) {
    if (n < 3 || text[n - 1] != '\n') return PS5MOD_E_NOT_FOUND;
    if (text[0] == 'O' && text[1] == 'K' && text[2] == ' ') {
        uint64_t v = 0; size_t i = 3, digits = 0;
        for (; i < n && text[i] >= '0' && text[i] <= '9' && digits < 10; ++i, ++digits) v = v * 10 + (uint64_t)(text[i] - '0');
        if (digits == 0 || v > 0xFFFFFFFFull) return PS5MOD_E_IO;
        if (id) *id = (uint32_t)v;
        return PS5MOD_OK;
    }
    if (n >= 4 && text[0] == 'E' && text[1] == 'R' && text[2] == 'R' && text[3] == ' ') {
        const char* w = text + 4; size_t wn = n - 5;   /* without the newline */
        if (wn == 8 && w[0] == 'd' && w[1] == 'i' && w[2] == 's') return PS5MOD_E_UNSUPPORTED;
        if (wn == 7 && w[0] == 'i' && w[1] == 'n' && w[2] == 'v') return PS5MOD_E_INVALID;
        return PS5MOD_E_IO;
    }
    return PS5MOD_E_IO;
}

#endif
