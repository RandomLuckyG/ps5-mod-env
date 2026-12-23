#include "ps5mod_core.h"

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static std::string line(const char* lv, const char* nm, const char* msg, size_t cap = 600) {
    std::vector<char> b(cap + 1, '#');
    size_t n = pm_format_line(lv, nm, msg, b.data(), cap);
    CHECK(n <= cap);
    return std::string(b.data(), n);
}

int main() {
    // names and paths
    CHECK(pm_valid_name("hello") && pm_valid_name("a-b_C9"));
    CHECK(!pm_valid_name("") && !pm_valid_name(nullptr) && !pm_valid_name("../x") && !pm_valid_name("a b") &&
          !pm_valid_name("a/b") && !pm_valid_name(std::string(33, 'a').c_str()));
    CHECK(pm_valid_name(std::string(32, 'a').c_str()));
    char path[96];
    CHECK(pm_log_path("hello", path, sizeof path) > 0 && strcmp(path, "/data/ps5_mod_env/plugin_logs/hello.log") == 0);
    CHECK(pm_log_path("../evil", path, sizeof path) == 0);
    char tiny[10];
    CHECK(pm_log_path("hello", tiny, sizeof tiny) == 0);
    // exact fit and one-short fit
    size_t need = strlen("/data/ps5_mod_env/plugin_logs/hello.log");
    std::vector<char> fit(need + 1), nofit(need);
    CHECK(pm_log_path("hello", fit.data(), fit.size()) == need);
    CHECK(pm_log_path("hello", nofit.data(), nofit.size()) == 0);

    // log line
    CHECK(line("INFO", "x", "hi") == "INFO [x] hi\n");
    CHECK(line(nullptr, "x", "hi") == "INFO [x] hi\n");
    CHECK(line("INFO", "x", "a\nb\x01") == "INFO [x] a.b.\n");  // no log injection
    std::string big(2000, 'z');
    std::string l = line("WARN", "x", big.c_str());
    CHECK(l.size() == strlen("WARN [x] ") + PS5MOD_MAX_MSG + 1 && l.back() == '\n');
    for (size_t cap = 0; cap < 24; ++cap) {  // tiny buffers must never overflow (ASan checks the heap vector)
        std::vector<char> b(cap ? cap : 1);
        size_t n = pm_format_line("INFO", "name", "message", b.data(), cap);
        CHECK(n <= cap);
    }

    // pattern parsing
    uint8_t p[PM_MAX_PATTERN], m[PM_MAX_PATTERN];
    CHECK(pm_parse_pattern("48 8B ?? 05", p, m) == 4 && p[0] == 0x48 && p[1] == 0x8B && !m[2] && m[3] && p[3] == 5);
    CHECK(pm_parse_pattern("  aa   bb ", p, m) == 2 && p[0] == 0xAA);
    CHECK(pm_parse_pattern("? * ??", p, m) == 3 && !m[0] && !m[1] && !m[2]);
    CHECK(pm_parse_pattern("", p, m) == 0 && pm_parse_pattern("4", p, m) == 0 && pm_parse_pattern("GG", p, m) == 0 &&
          pm_parse_pattern("123", p, m) == 0 && pm_parse_pattern(nullptr, p, m) == 0);
    std::string tooLong;
    for (int i = 0; i < PM_MAX_PATTERN + 1; ++i) tooLong += "00 ";
    CHECK(pm_parse_pattern(tooLong.c_str(), p, m) == 0);
    std::string exactly;
    for (int i = 0; i < PM_MAX_PATTERN; ++i) exactly += "00 ";
    CHECK(pm_parse_pattern(exactly.c_str(), p, m) == PM_MAX_PATTERN);

    // search
    const uint8_t mem[] = {0x00, 0x48, 0x8B, 0x45, 0x05, 0x48, 0x8B, 0x00, 0x05};
    size_t off = 77;
    CHECK(pm_aob_find(mem, sizeof mem, "48 8B ?? 05", &off) == PS5MOD_OK && off == 1);
    CHECK(pm_aob_find(mem, sizeof mem, "05", &off) == PS5MOD_OK && off == 4);
    CHECK(pm_aob_find(mem, sizeof mem, "?? ?? ?? ?? ?? ?? ?? ?? ??", &off) == PS5MOD_OK && off == 0);  // len == pattern
    CHECK(pm_aob_find(mem, sizeof mem, "?? ?? ?? ?? ?? ?? ?? ?? ?? ??", &off) == PS5MOD_E_NOT_FOUND);
    CHECK(pm_aob_find(mem, sizeof mem, "DE AD", &off) == PS5MOD_E_NOT_FOUND);
    CHECK(pm_aob_find(mem, 0, "00", &off) == PS5MOD_E_NOT_FOUND);
    CHECK(pm_aob_find(mem, sizeof mem, "zz", &off) == PS5MOD_E_INVALID);
    CHECK(pm_aob_find(nullptr, 4, "00", &off) == PS5MOD_E_INVALID);
    CHECK(pm_aob_find(mem, sizeof mem, nullptr, &off) == PS5MOD_E_INVALID);
    CHECK(pm_aob_find(mem, sizeof mem, "00", nullptr) == PS5MOD_E_INVALID);
    // match must not read past the end of the heap buffer (ASan)
    std::vector<uint8_t> heap(16, 0xAB);
    CHECK(pm_aob_find(heap.data(), heap.size(), "AB AB AB AB AB AB AB AB AB AB AB AB AB AB AB AB", &off) == PS5MOD_OK);
    heap.pop_back();
    heap.shrink_to_fit();
    CHECK(pm_aob_find(heap.data(), heap.size(), "AB AB AB AB AB AB AB AB AB AB AB AB AB AB AB AB", &off) ==
          PS5MOD_E_NOT_FOUND);

    // pad file
    ps5mod_pad_state st;
    CHECK(pm_parse_pad("100 4096 128 129 130 131 7 8 250\n", &st) == PS5MOD_OK);
    CHECK(st.user_id == 100 && st.buttons == 4096 && st.lx == 128 && st.ly == 129 && st.rx == 130 && st.ry == 131 &&
          st.l2 == 7 && st.r2 == 8 && st.hold_ms == 250);
    CHECK(pm_parse_pad("-1 0 0 0 0 0 0 0 0", &st) == PS5MOD_OK && st.user_id == -1);
    CHECK(pm_parse_pad("", &st) == PS5MOD_OK && st.buttons == 0);  // garbage in -> zeros, never uninitialised
    CHECK(pm_parse_pad(nullptr, &st) == PS5MOD_E_INVALID && pm_parse_pad("1", nullptr) == PS5MOD_E_INVALID);

    // ABI sanity
    CHECK(PS5MOD_ABI_VERSION == ((PS5MOD_ABI_MAJOR << 16) | PS5MOD_ABI_MINOR));
    CHECK(sizeof(ps5mod_pad_state) == 20);
    CHECK(PS5MOD_ABI_MAJOR == 0 && PS5MOD_ABI_MINOR == 1);            // experimental
    CHECK(pm_check_abi(PS5MOD_ABI_VERSION, PS5MOD_ABI_MAJOR, PS5MOD_ABI_MINOR) == PS5MOD_OK);
    CHECK(pm_check_abi(0x00000001, 0, 2) == PS5MOD_E_UNSUPPORTED);     // 0.x: exact match only (older plugin refused)
    CHECK(pm_check_abi(0x00000003, 0, 2) == PS5MOD_E_UNSUPPORTED);     // newer plugin refused
    CHECK(pm_check_abi(0x00010000, 0, 1) == PS5MOD_E_UNSUPPORTED);     // other major
    CHECK(pm_check_abi(0x00010001, 1, 3) == PS5MOD_OK);                // from 1.0: older minor works
    CHECK(pm_check_abi(0x00010004, 1, 3) == PS5MOD_E_UNSUPPORTED);


    // ---- daemon-mediated hooks: request/answer files ----
    {
        char b[160];
        CHECK(pm_hook_path(321, 7, "req", b, sizeof(b)) > 0 && strcmp(b, "/data/ps5_mod_env/plugin_requests/321-7.req") == 0);
        CHECK(pm_hook_path(4294967295u, 4294967295u, "res", b, sizeof(b)) > 0 && strcmp(b, "/data/ps5_mod_env/plugin_requests/4294967295-4294967295.res") == 0);
        CHECK(pm_hook_path(1, 1, "req", b, 20) == 0);                       // does not fit: refused, never truncated
        size_t n = pm_format_hook_ret_int(0x1234, -1, b, sizeof(b));
        CHECK(n == 42 && memcmp(b, "ret_int 0000000000001234 ffffffffffffffff\n", n) == 0);   // length returned, no NUL added
        CHECK(pm_format_hook_ret_int(0x1234, 5, b, 20) == 0);               // too small
        CHECK(pm_format_hook_remove(42, b, sizeof(b)) == 10 && memcmp(b, "remove 42\n", 10) == 0);
        CHECK(pm_format_hook_remove(0, b, sizeof(b)) == 9 && memcmp(b, "remove 0\n", 9) == 0);
        uint32_t id = 0;
        CHECK(pm_parse_hook_result("OK 17\n", 6, &id) == PS5MOD_OK && id == 17);
        CHECK(pm_parse_hook_result("OK 17", 5, &id) == PS5MOD_E_NOT_FOUND);  // no newline yet: not complete
        CHECK(pm_parse_hook_result("OK \n", 4, &id) == PS5MOD_E_IO);
        CHECK(pm_parse_hook_result("OK 99999999999\n", 15, &id) == PS5MOD_E_IO);
        CHECK(pm_parse_hook_result("ERR disabled\n", 13, &id) == PS5MOD_E_UNSUPPORTED);
        CHECK(pm_parse_hook_result("ERR invalid\n", 12, &id) == PS5MOD_E_INVALID);
        CHECK(pm_parse_hook_result("ERR refused\n", 12, &id) == PS5MOD_E_IO);
        CHECK(pm_parse_hook_result("garbage\n", 8, &id) == PS5MOD_E_IO);
        CHECK(pm_parse_hook_result("", 0, &id) == PS5MOD_E_NOT_FOUND);
    }

    printf("%d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
