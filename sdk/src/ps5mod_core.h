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

#endif
