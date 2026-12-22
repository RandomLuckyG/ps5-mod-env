/* Capability probe: THE experiment that decides what the SDK may promise. Load it into a small offline game and
 * read /data/ps5_mod_env/plugin_logs/probe.log with GET /fs. Every step logs PASS/FAIL, nothing else is touched.
 *   1. file log from inside the game process (open/write under /data)
 *   2. notification (sceKernelSendNotificationRequest from the plugin)
 *   3. virtual pad state file (needs POST /pad/open + /pad/combo before loading, otherwise EXPECTED FAIL)
 *   4. pattern search in the plugin's own readable memory
 * Hooks are NOT probed here: that experiment needs the daemon part described in docs/SDK_DESIGN.md.
 * Run in a game on a console (2026-12-22): steps 1-4 PASS (the notification call returned OK; whether it showed on screen was not observed). */
#include "ps5mod.h"

static const unsigned char kData[] = {0x10, 0x20, 0x30, 0x40, 0x50};

static void result(const char* step, int ok) {
    ps5mod_log(ok ? "PASS" : "FAIL", step);
}

int module_start(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    if (ps5mod_log_open("probe") != PS5MOD_OK) return -1; /* step 1 failed: nothing else can be reported */
    result("1 file log", 1);
    result("2 notification", ps5mod_notify("ps5mod probe running") == PS5MOD_OK);
    ps5mod_pad_state pad;
    int pr = ps5mod_pad_read_virtual(&pad);
    result("3 virtual pad file", pr == PS5MOD_OK);
    if (pr == PS5MOD_OK) ps5mod_log_hex("INFO", "pad.buttons", pad.buttons);
    size_t off = 99;
    result("4 pattern search", ps5mod_aob_find(kData, sizeof(kData), "20 ?? 40", &off) == PS5MOD_OK && off == 1);
    ps5mod_log_hex("INFO", "abi", ps5mod_abi_version());
    ps5mod_log_hex("INFO", "caps", ps5mod_capabilities());
    ps5mod_log("INFO", "probe finished");
    return 0;
}

int module_stop(size_t argc, const void* argv) {
    (void)argc; (void)argv;
    ps5mod_log_close();
    return 0;
}
