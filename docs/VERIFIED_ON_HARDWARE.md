# Verified on hardware (firmware 13.60)

What was really run on a console, and with which title. Open limits: [LIMITATIONS.md](../LIMITATIONS.md).

**Other firmwares:** only 13.60 has been tested. A tester build (`make tester`, `dist/ps5_mod_env_tester.elf`) runs a quick check on the console and saves a log you can send back; see [docs/FIRMWARE_COMPATIBILITY.md](FIRMWARE_COMPATIBILITY.md).

Tested on firmware 13.60: process/module/memory maps, read/write/freeze, value, AOB and pointer scans, private executable pages and remote calls, hardware watchpoints, breakpoints, single-step, patch probe/rollback, XML patch loading, hooks, plugin injection, suspend/resume/restart, save backup and restore, sending payloads, console reboot and shutdown, the virtual controller (including hands-free screenshots), FTP, WebUI and the MCP bridge. A **PS4 PKG (base + update) was installed from the host** with `ps5_pkg_install` and then launched.

## Title compatibility (CUSA = PS4, PPSA = PS5)

`host/tests/compat_check.py` runs 20 checks against whatever game is running (`python host/tests/compat_check.py --host <ip> --api-key <pin>`). Results on real hardware:

| Title | Type | Result |
|---|---|---|
| Stormboy (CUSA14233) | PS4 | 19/19 run, all pass |
| Black Myth: Wukong (PPSA23226) | PS5 | 19/19 run, all pass |
| Marvel's Wolverine (PPSA03671) | PS5 | 19/19 run, all pass |
| Grand Theft Auto VI (PPSA38500, 01.002.001) | PS5 | 19/19 run, all pass |

The 20th check (full eboot dump over :9501) was verified once on each title and works, but it is skipped by default because it moves 250-550 MB and needs a stable connection (`--full-dump` runs it; use a wired link or a strong signal). Checks: vmmap, modules, memory read, AOB, value and pointer scans, struct dissect, `dlsym`, threads, code cave, write + call, hook, patch probe, watchpoint, backtrace, open files, capture, save backup, perf. PS4 saves live in `savedata/<CUSA>` and PS5 saves in `savedata_prospero/<PPSA>`; backup and restore handle both. Also verified: the automatic XML patch load when a game starts (`auto_load_patches`, GTA VI), XML `mask` and `mask_jump32` lines (Stormboy; the jump page is allocated within 2 GB of the patch site), a plugin that runs code from a static array inside its own image (Stormboy), and the virtual controller's Create press for screenshots both in a game and on the home screen. A large PS5 (PPSA) PKG was installed from a USB drive through `POST /pkg/install` and the game starts (confirmed by the owner on the console). XML `mask` / `mask_jump32` lines search the live image, so on an executable image over 32 MB they report "pattern not found" by design (see the scan limitation in [LIMITATIONS.md](../LIMITATIONS.md#details-for-everyday-use)).

Verified on a console (Stormboy, firmware 13.60, 2026-12-22): mod packages (enable over an existing file, byte-exact disable, recovery of an interrupted install at start); atomic FTP uploads (complete, reset and early-close cases); the disk-backed `unknown` scan with a 64 MB cap (larger caps not tried); SDK 0.1 plugins `hello` and `probe` running inside the game (file log, AOB search, pad file; in-process hooks are refused by design); the automatic save backup and its failure warning; a counter hook and a path-swap detour on libkernel `open` (survivable). Redirects were verified later, see the VFS bullet in [LIMITATIONS.md](../LIMITATIONS.md#details-for-everyday-use).

**1.3.3 beta, final build (2027-01-01, firmware 13.60):** tester build 24 of 24 with Stormboy; `compat_check` 19 of 19 on Stormboy and Wukong. Refused as they should be: a misaligned watchpoint, a wrong hook mode, a hook on data or over another hook, a breakpoint on data, a wrong scan type; watchpoints for write and exec, a hook and its removal, and a breakpoint whose byte came back passed on a private page. The WebUI was walked through with a real browser (`host/tests/webui_check.mjs`) and its new controls were used on the running game. An agent made, applied, measured and undid an XML patch alone ([modding.md](../.claude/skills/ps5-mod-env/references/modding.md), "One complete example"). Checked one by one: reads and writes at an unmapped address are refused, a field that cannot be read is `null`, wrong hex in patches, patterns and freezes is refused, `GET /logs` with `wait_ms` answers at once, FTP upload, download, continue at an offset and a refused folder, a file name with other letters, the message of a plugin is visible on the screen, an image dump in the first second of Stormboy. Not tested: see LIMITATIONS.md, "Not tested yet, and why".
