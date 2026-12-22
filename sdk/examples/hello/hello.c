/* Hello-world plugin: logs, shows a notification, searches a pattern in its own memory and reports the SDK
 * capabilities. Build: make -C sdk examples ; load: POST /sprx/inject {"path": "/data/mods/<TitleID>/hello.sprx"}
 * Verified in a game on a console (2026-12-22): log file, AOB search and the refused hook all behaved as logged. */
#include "ps5mod.h"

static const unsigned char kMarker[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x11, 0x22};

int module_start(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    if (ps5mod_check_abi(PS5MOD_ABI_VERSION) != PS5MOD_OK) return -1;
    if (ps5mod_log_open("hello") != PS5MOD_OK) return -2;
    ps5mod_log("INFO", "hello plugin started");
    ps5mod_log_hex("INFO", "abi", ps5mod_abi_version());
    ps5mod_log_hex("INFO", "caps", ps5mod_capabilities());

    size_t off = 0;
    int r = ps5mod_aob_find(kMarker, sizeof(kMarker), "BE EF ?? 22", &off);
    ps5mod_log_hex("INFO", "aob_result", (uint64_t)(int64_t)r);
    ps5mod_log_hex("INFO", "aob_offset", off);

    ps5mod_hook h;
    ps5mod_log_hex("INFO", "hook_result(expect -3)", (uint64_t)(int64_t)ps5mod_hook_ret_int(0x1000, 1, &h));

    ps5mod_notify("ps5mod hello plugin loaded");
    return 0;
}

int module_stop(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    ps5mod_log("INFO", "hello plugin stopped");
    ps5mod_log_close();
    return 0;
}
