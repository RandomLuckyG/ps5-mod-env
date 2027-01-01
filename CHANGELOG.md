# Changelog

All notable changes to this project. Format follows [Keep a Changelog](https://keepachangelog.com/);
versions follow [SemVer](https://semver.org/).

## [Unreleased]

## [1.3.3] - 2027-01-01 (beta)

Tested on firmware 13.60 only, one console, with a PS4 and a PS5 title. Built with the newest ps5-payload-sdk source (ca939c8, 2026-12-27).

### Added
- **One virtual controller that stays connected.** `/pad/open` gives back the pad that is open, also when several clients ask at once; screenshots, presses and macros use it and leave it connected. `takeover` announces itself on the TV and disconnects the user's pad; the user takes it back with PS. `POST /pad/reset` disconnects twice and opens again. An optional `owner` keeps two clients apart.
- `ps5_game_restart` (MCP): keeps the crash report, closes the game, launches it again, watches it and takes a screenshot.
- `ps5_klog_record` (MCP) and `klog-record` (CLI): the console's log on the PC, so that the last lines survive when the whole console goes down. It starts by itself before risky tools, and a long wait ends early when the console is gone.
- `E_CONSOLE_UNREACHABLE` after three requests without an answer: what is down, and the last log lines.
- `POST /crash/logs`: files that are copied with a crash and before the next launch.
- For ports: `ps5_port_check` (recognizes PS1, PS2, PS3, PS4, Xbox 360, N64, PC and other programs, disc images and source code; says what they need and how they are modded), `ps5_sync_folder` (copies only changed files, both directions), `ps5_perf_record` (memory and temperature over time), `docs/PORTING.md`, and four pages in the skill: each old console in depth, the PS5 as the target (memory, Vulkan, speed, 60 fps), mods (which kind, tools for each engine, what goes wrong) and ports (the tools for each console, libraries for the PS5, 60 fps and frame generation, how the agent looks up what is missing).
- For old games: `emulators.md` in the skill (which emulator for which console, folders, settings, what to do when a game is slow, patch formats, links to look further), and `ps5_guest_ram` (MCP): finds a value by comparing save states on the PC and writes the code for PCSX2, PPSSPP or RetroArch. It does not touch the console.
- `GET /logs` with `after` and `wait_ms` waits for the next line. `ps5_klog_record` uses it: lines are on the PC at once instead of up to a second later.
- `POST /console/refresh_home`: restarts the home screen, for example for a new icon.
- `ps5_send_payload` takes a file on the PC and returns what the payload prints (`output_seconds`).
- Screenshots: `fresh`, `age_s`, and `changed_percent` compared with the one before.
- **WebUI:**
  - A drawn controller: press its buttons, drag the sticks, or use the keyboard. It floats on every page, so you can play while you scan.
  - Home: all games with icons and search, temperature and memory over time, firmware, running time, whether ASLR is on.
  - Scanner: an unknown start value, six more number types, "Who writes it?" for a result, and saving a result.
  - Memory: a list of saved values for each game, read live, with export and import.
  - New page Code: function hooks, watching an address, modules and threads.
  - New page Files: browse, view, upload, download, delete.
  - Console: a message on the TV, controller macros, reconnecting the controller, reloading the home screen. Logs: earlier crash reports, problems only, save to a file.
- Agents know when to show a message on the TV (`ps5_console_control`, action `toast`).
- Start messages: one with the version, ports and author, then the address of the WebUI with the PIN, shown three times so that there is time to read it.
- `GET /apps/list`: PS4 titles now have their name and version (before: only the title id).
- **ASLR and kstuff:** the firmware check says whether ASLR is on for the game, and the knowledge pages explain which kstuff turns it off on firmware 14.xx, how to recognize the problem, and how to write code that does not depend on it. The daemon itself works with ASLR on by design (it reads the real address); not tested, no such console here.
- `tools/sdk_check.py` compares the installed ps5-payload-sdk with the newest source. The build stops when the SDK has no offsets for firmware 14.42.
- Skill and agent guide: rules for the controller, an unreachable console, the kernel log, and for working without overthinking or repeating tests.

### Changed
- Crash reports: `klog_before` (lines before the crash, without memory statistics) and `saved_logs`.
- `/console/launch` names the state when the console refuses. Unknown endpoints answer with similar names and the daemon's version.
- A macro step can hold a button for 60 s (before: 3 s), and a macro no longer closes a pad that was open before it.

### Fixed
- Closing a game through the daemon wrote a crash report and switched the automatic loading of patches and plugins off.
- A screenshot without a new picture returned an old one without saying so (`ps5_grab_screenshot`). It is now `E_NO_NEW_CAPTURE`.
- The skill's daily look at GitHub compared only three files. It now covers every knowledge page and finds new ones.
- **Reading an address where nothing is mapped answered with success and zeros.** It is now an error, and so is a write there. `/mem/read_struct` answers `null` for such a field and counts them in `unreadable`.
- **A typing mistake in `orig_hex` switched off the check of the original bytes** of a patch. It is now refused (400). The same for a wrong byte in an `/scan/aob` pattern (it was left out), for text in `args` of `/exec/call` (it was called with 0; `"0x1F00"` now works), and for an empty `/mem/freeze`.
- Letters outside of ASCII in paths and text that came as JSON became `?`. Text from game memory that is not UTF-8, and NaN in `/watchpoint/set`, made the answer invalid JSON.
- `ps5_ftp_transfer`: a failed download destroyed the file on the PC, and an incomplete copy was reported as done. The MCP server answers `ping`, stays silent for notifications, and reads UTF-8 on Windows.
- The daemon's settings file could be lost when the console went down while it was written (then a new PIN). It is now written next to the old one and swapped.
- FTP: a data connection is accepted only from the address that logged in, a failed `REST` or `ALLO` no longer affects later commands, and a download of something that is not a file is refused (also in `GET /fs`).
- `ps5_game_restart` reported the end of titles that start themselves again while loading.
- `/pad/diag` left its virtual device connected, and a client that gave up during a slow open got a second controller.
- **XML patches assumed the game at `0x400000` when its real address was not known.** With ASLR on that is the wrong place. Now nothing is written (`E_NO_IMAGE_BASE`); the same for every call with `is_rva`.
- Hooks: a mode with a typing mistake, a target or detour that is not code, and a hook over another active hook are refused (`E_HOOK_EXISTS`). A refused hook no longer leaves a code page in the game.
- Watchpoints: `exec` watches now work with any `size`; a wrong access, size or alignment is refused; `E_PTRACE_DBREGS` when no thread took it. Breakpoints only on code, and the answer says honestly whether the original byte is back (`E_BP_RESTORE`). Both wait 120 seconds at most.
- Scans: an unknown type or mode, and `changed` without an earlier scan, are refused. A refinement that found nothing stays empty.
- A rollback that failed keeps the patch in the list. Unknown patch names and a wrong `Original` in an XML file are reported. The list of chosen patches is written in one step.
- File redirects (`vfs_apply`): a game thread that opened a file in the moment of the installation could jump to address 0. It now waits.
- The WebUI said "no screenshot" when the newest picture was in HDR, which browsers cannot show. It now says so and offers the file. Its memory requests go one after the other.
- `/console/toast` without a text said that it was sent; now `E_INVALID_ARG`.
- A plugin file that lies directly in `/data/mods` was listed as a broken mod package.
- Freezes and hooks of a game that ended are dropped; half-written plugin requests are answered and removed.

## [1.3.2] - 2026-12-31 (beta)

Built with the newer ps5-payload-sdk, like 1.3.1 beta. Tested on firmware 13.60 only, one console, with a PS4 and a PS5 title.

### Added
- `POST /pad/macro` (with `status` and `cancel`): a list of button presses, waits, log lines and screenshots that runs on the console and stops when the game ends or crashes.
- `GET /watch`: waits for a log line, the end of the game or a crash. `GET /console/status`: what runs and how the last game ended. `GET /fs` with `offset`/`length` or `tail`: part of a log.
- `require_game` for `/pad/inject` and `/pad/combo`: press nothing when no game runs.
- MCP tools `ps5_wait_event` and `ps5_pad_macro`; `require_game` for `ps5_pad_send` and `ps5_pad_and_see`.
- Claude Code plugin (`.claude-plugin/`): the MCP tools and a skill with the agent rules, installed from this repository. The skill looks for new rules once a day.
- MCP annotations (`title`, `readOnlyHint`, `destructiveHint`) on all 56 tools. Tools that read game memory, scan or use the debugger are never marked read-only, so that a client does not run them in parallel.
- `THIRD_PARTY_NOTICES.md` and the GPL text: the release ELF files contain parts of the GPL-licensed ps5-payload-sdk and are distributed under GPL-3.0-or-later. The source stays MIT.
- `PRIVACY.md`: what is stored, sent and fetched, and how to delete it. The plugin has an icon, links for support, documentation and privacy, and the list of internet hosts it reaches.
- `install-daemon` (CLI) and `ps5_install_daemon` (MCP): download the newest release, check its SHA-256 and send the right ELF. A firmware in `docs/compatibility.json` gets the normal build; any other one gets the tester build, and the normal build after one complete pass.
- Skill rewritten: a start table, playbooks and a troubleshooting table that also work when only the skill folder is copied, and a script for the daily look for new rules.
- Skill: prepares a report about a new bug or a new firmware result, without personal details, and publishes it only after the user says yes. It is built only from the console's log and from recorded answers of the daemon (`~/.ps5-mod-env/calls.jsonl`, on the PC only), and a failure has to happen twice. The offers can be turned off (`report.py off`).
- `ps5_api` (MCP): any REST endpoint without a tool of its own, such as `/console/crash` and `/scan/value`.
- README: setup for Codex and Gemini CLI, download count.
- `PS5MOD_PROFILES` and `PS5MOD_CACHE` move the bridge's profile and download folders.

### Changed
- Skill: the daily look for news no longer makes the agent follow downloaded rules. The text is information for the user; new rules count only after an update. It also gives the complete update commands for the plugin.
- README: example requests, a short plugin section and one table of what the plugin runs, fetches and stores. Playbooks, API reference, usage, hardware results and reports moved to `docs/`.
- One version number everywhere (`pyproject.toml`, `ps5mod`, MCP `serverInfo`, `openapi.json`, README), with a test.

### Fixed
- The daemon could lose its capabilities during memory access and then reported a running game as ended (seen once). It now checks and restores them, and the module lookups use the same lock as memory reads. It also no longer exits while a request is inside a kernel access.
- `POST /scan/value` with the value as a JSON number (`"value": 100`) searched for 0 without an error; only the text form (`"100"`) worked.
- `ps5_dlsym_batch` (MCP) failed on every call with a `TypeError` before it reached the console.
- The call record (`calls.jsonl`) no longer keeps short texts with a 6-digit number: reading `pin.log` through `ps5_api` would have stored the PIN there.
- `ps5_gen_header` and `ps5_export_ct` no longer create the profiles folder.
- MCP bridge: a tool that failed (console off, file missing) ended the whole server and the agent lost all tools. It now returns an error.

## [1.3.0] - 2026-12-28

### Tester flow (the tester ELF in the 1.3.0 release was rebuilt with this)
- The firmware check tells the tester what to do from the toasts alone: `Part 1 of 2 OK ... NOW START ANY GAME`, then `ALL TESTS PASSED`, a failure toast (first two failed checks, `+N more`, the issues address) or `INCOMPLETE, NOT A PASS`. The log's `RESULT:` line matches these states and never says "all passed" when the game part did not run. The wording is in pure functions (`toast_text`, `result_line`) with unit tests for every state. Checks, timing, log path and API fields are unchanged.
- Issue form for firmware reports (`.github/ISSUE_TEMPLATE/firmware_report.yml`) and a firmware table in the README (13.60 verified, every other firmware not tested).

### Verified
On a console, firmware 13.60 only, with a PS4 title: crash details of a faulting call, batch symbol lookup (10 symbols), `chmod` over REST and FTP, `app_ver`, and the system loader's error for `"manual_map": false`. The tester ELF's firmware check: 24 passed, 0 failed. Other firmwares are untested.

### Added
- `E_REMOTE_CALL` returns the signal, fault address, registers and instruction bytes in `data`.
- `POST /proc/dlsym/batch`: many symbols over several modules in one request.
- `POST /fs/chmod` and FTP `SITE CHMOD`.
- `app_ver` for PS4 titles (`param.sfo`).

### Changed
- `POST /sprx/inject` with an explicit `"manual_map": false` no longer falls back to the manual mapper: it returns `E_LOAD_MODULE` with the system loader's code. Omit the field for the old behaviour.

## [1.2.0] - 2026-12-23

### Verified
- PKG install of a large PS5 (PPSA) package from USB works: installed through `POST /pkg/install`, the game starts (confirmed by the owner on the console; firmware 13.60).

### Security and stability (after the first 1.2.0 build; console-tested on Stormboy, firmware 13.60)
- Requests: before login the daemon reads at most 16 KB of headers and the header block must arrive within 15 s (`431` / `408` otherwise). Before, a client that never finished its headers could make the daemon buffer up to 32 MB per connection.
- Hooks: a detour on code the decoder does not know is refused (`E_HOOK_UNKNOWN_PROLOGUE`) unless `allow_unknown_prologue: true` is sent (the VFS hook keeps the old behaviour). A failed hook removal no longer leaves the hook marked inactive, so it can be retried.
- Hooks: installing and removing a hook now stops the game's threads (ptrace) while the 10-14 bytes are written, and waits when a thread sits inside those bytes (up to 25 tries); if the threads cannot be stopped it falls back to the old plain write and logs a warning. Console probe `host/tests/hook_safety_probe.py`: 30 install/remove cycles on private pages, an unknown prologue refused and accepted with the flag, a removal that fails leaves the hook listed and retryable: 16/16. The plugin hook probe (13/13), `compat_check` (19/20, 1 skipped by design), the firmware check (24/24) and the WebUI test (22/22) pass with it. What no test could show: a thread that really runs inside the patched bytes at that moment.
- Local PKG URL: the token is now 128 random bits (was time + counter).
- Console-tested after these changes: moving the console to another network (the daemon reopened its servers by itself, HTTP and FTP answered at the new address), the tester build's defaults (VFS and plugin hooks on when `config.json` has no such keys, firmware check 15/15 without a game).

### Added
- Firmware check that runs on the console itself and writes `/data/ps5_mod_env/firmware_check.txt` (24 checks, each failure with its likely cause). Endpoints `POST /tester/run` and `GET /tester/report`, WebUI card "Firmware check" on the Logs page. Console-tested on 13.60 only.
- Tester build (`make tester` gives `dist/ps5_mod_env_tester.elf`): opt-in features on by default and the check runs by itself after start and after a game starts. `/health` reports the build as `flavor`.
- `docs/FIRMWARE_COMPATIBILITY.md`: what depends on the firmware, how to run the tester, how to read the log.
- **WebUI:** cards for file redirects (VFS status, Apply, Remove the hook), plugin hooks (state, Remove all) and the last crash report; new screenshots; `host/tests/webui_check.mjs` drives headless Chrome through login, a wrong PIN and all six pages against a console (22 checks passed on Stormboy and Wukong).
- **Plugin hooks (opt-in, `"plugin_hooks": true`):** `ps5mod_hook_ret_int` / `ps5mod_hook_remove` now work through the daemon (request files, per-plugin limit of 64, only for plugins the daemon injected, only inside the game image, hooks dropped when the game exits); `GET /plugin_hooks/status`, `POST /plugin_hooks/clear`; `PS5MOD_CAP_HOOKS` is set. Console-tested on Stormboy (16 checks).

### Fixed (2026-12-23)
- Direct memory: `read_direct_range` for up to 1 MiB (4 KB requests, checked against the VM map first, stops at the first failure). Console-tested on Wukong (64 KB, repeat identical) plus the host timeout path.
- Image cache: the dump records the volatile (writable, non-executable) ranges, the cache hash covers only the stable part, scans return code hits by default (`--include-data` for snapshot hits). Console-tested on Stormboy and Wukong (two dumps each: stable hash equal, 8/8 hits verified live).
- A zombie process no longer counts as alive or as the active game; `/console/kill` verifies that the process left, escalates to SIGKILL and reports an error instead of claiming success; the plugin loader waits up to 5 s for a freshly launched game and says the process state in `E_LOADER_NOT_READY`. Console-tested on Stormboy (kill/launch/inject cycles).

### Added (Part 2; verified on a console unless stated)
- **Crash reports from the kernel's own crash dump:** signal or exception, fault address, registers, backtrace and modules, without any plugin (SIGILL and an execute-only violation verified on Stormboy). `GET /console/crash` has `signal`, `fault_addr`, `fault_module`.
- **Small reads of direct (DEVICE) memory from inside the game:** `ps5mod.dmread` + `sdk/experiments/dmread` (up to 4 KB per request).
- **VFS redirects, off by default** (`config.json` `"vfs_apply": true`): hook on libkernel `open`, applied to the redirects of enabled mod packages; `GET /vfs/status`, `POST /vfs/apply`, `POST /vfs/unapply`.
- **Challenge login everywhere:** large request bodies, the binary stream and FTP; optional `auth_secret`, `require_challenge`, `ftp_require_challenge` in `config.json`.
- **Image cache** for large executable images (`ps5mod.imagecache`).
- **Network watch (verified on Stormboy: after a network change the daemon logged "reopening the servers", showed a toast with its address, and HTTP, FTP and the binary port all answered without a redeploy):** the daemon re-opens its listening sockets when the console changes network, loses it and gets it back, or stops answering on its own port.

### Fixed
- **Hooks on execute-only code** (libkernel text) killed the game with `SYSTEM_XO_VIOLATION`: the jump now uses `mov r11, imm64; jmp r11` there.
- A new daemon instance could not replace an old one that refused the exit request (strict login mode); now loopback may use the PIN and a daemon that still answers is stopped by force.

### Fixed (not yet run on a console)
- Memory read/write fallbacks now restore the page protection exactly as it was. Before, the read fallback for execute-only pages left `PROT_READ` set, and the write fallback restored `orig | PROT_READ`.

### Documentation
- `AI_AGENT_GUIDE.md` starts with the safety rules (memory tools one at a time) instead of "full freedom to run tools in parallel".
- README: removed "crash-proof"; mod packages and hands-free screenshots are described as what was actually verified on Stormboy.

## [1.1.1] - 2026-12-23

The first 1.1.1 beta (2026-12-22) was replaced by this build, which adds the stability changes below (no new features). Console results for this exact build are in `docs/PLAN_ARCHIVE.md` (Part 1 section).

### Fixed
- **1 MB client-thread stacks broke the daemon on a console.** A build with 1 MB stacks lost its system access (it listed only its own process, could not open directories, reported "0 MB free" and "no active game") after the second 64 MB snapshot scan, 3 runs out of 3 on Stormboy (firmware 13.60); the same scans passed 5 of 5 on the first 1.1.1 beta and with the platform default stack. With 4 MB client stacks 5 scans in a row passed. The exact cause was not found; the stack size was the only difference in the bisect, so 4 MB is the tested value and a test now refuses a smaller one.

### Changed
- Snapshot scans (`mode=unknown`): the default disk cap is **64 MB** (was 512 MB; only 64 MB was ever run on a console). `snapshot_cap_mb` still raises it (hard max 2 GB).
- `POST /scan/value` accepts `time_limit_s` (default 60 s, max 600 s). A scan that runs out of time stops and reports `stop_reason` (`cap`, `time_limit` or `cancelled`) and what it has.
- `POST /scan/reset` cancels a running scan. A second scan while one runs is refused at once (`409 E_SCAN_BUSY`) instead of waiting; status reads (`/scan/status`) never wait for a running scan. Progress is logged every 5 s (source `scan`).
- Every daemon thread now has an explicit stack size (4 MB for HTTP, binary and FTP client threads, 512 KB for background threads; see the stack finding under Fixed); the 32 KB copy buffer of the save backup is on the heap.
- Save backup: a backup whose files are identical to the newest earlier backup is not kept; the earlier backup's folder is returned and `unchanged: true` is set. Only the copy made in that call is removed; existing backups are never deleted.

### Fixed (since the first beta)
- `RangeSet` lookup in `src/scan_snapshot.hpp` mixed `uint64_t` and `unsigned long long` in a `std::pair`; it compiled on Windows and failed on Linux CI.
- Documentation: lines that still said "not verified" for things that were verified on Stormboy (see the notes below).

### Known limits
- A kernel memory read that blocks forever cannot be interrupted from user space. The time limit and cancel take effect between chunks; a blocked read keeps the global kernel-memory lock, so every other memory access waits behind it. The one early stall seen in 1.1.1 did not repeat and its cause is unknown.
- Suggested (not implemented, nothing is deleted automatically): keep the newest N backups per title (for example 10) and offer an explicit, owner-confirmed cleanup call.

### Earlier 1.1.1 beta (2026-12-22)

Console verification of this release (Stormboy, firmware 13.60) is recorded step by step in `docs/PLAN_ARCHIVE.md`; what is still unverified is listed in the README ("Still to verify on a console").

### Fixed (verified on a console, 2026-12-22)
- FTP: transfer buffers moved to the heap and the client threads get an explicit 1 MB stack; the rewritten loops had killed the daemon at the first data connection.
- Hooks: the trampoline now displaces whole instructions (14 bytes can cut one in half) and refuses RIP-relative or relative-branch prologues (`E_HOOK_UNSAFE_PROLOGUE`).
- Screenshots: a screenshot the daemon itself created is deleted after it was read (with its `.meta`/`.dat`); older screenshots are never touched.
- The daemon creates `/data/ps5_mod_env/plugin_logs` at start (a game process cannot create it).
- Crash mapper: without a fault address it reports the signal and what was active (co-occurrence only).
- Optional `backup_root` config (only below `/data/ps5_mod_env/`) to exercise the failure path of the automatic save backup.

### Added
- Host-side C++ unit tests (`tests/cpp/`) for the JSON parser, hex/base64 helpers and the filesystem write whitelist; no PS5 SDK required.
- `tests/run_all.py` runs every offline test; `tests/test_repo_consistency.py` keeps versions, ports and source lists in sync.
- GitHub Actions CI (Python tests on Linux/Windows, C++ host tests, lint).
- `SECURITY.md`, `CONTRIBUTING.md`, `.clang-format`, `.editorconfig`, `pyproject.toml` (ruff config).

### Fixed (stage 1)
- JSON: a non-empty request body that is not valid JSON now returns `400 E_BAD_JSON` (error offset in the hint) instead of being treated as `{}`. Empty bodies and `/fs` are unchanged. **Console:** the live suite passed with it; no separate bad-JSON call was recorded.
- FTP: `STOR` writes `<file>.part.<token>`, checks free space and the `ALLO` size, fsyncs and renames; any failure returns 426/451/452/550, removes the partial file and keeps the old one. `RETR` read/send errors return 426 instead of 226. Stale `.part` files (>1 h) are removed when the directory is next written and at the first FTP connection after start. `REST` resume still writes in place. Limit: without `ALLO`, a clean early close cannot be told from a finished upload. **Verified on Stormboy (2026-12-22):** `ftp_integrity_live.py --yes` passed (complete upload, reset and early close keep the old file, no `.part` left).

- Plugin loader: `manual_map_elf` now parses the plugin through `src/elf_validate.hpp` (header, program headers, PT_LOAD ranges incl. `p_filesz > p_memsz` and overflow, dynamic and relocation tables, symbol/string indexes, section headers) **before** allocating in the game, and releases the game allocation when loading fails before `module_start` runs (never after). Tested with a malformed-ELF corpus, every truncation and a 40,000-iteration mutation fuzz under ASan/UBSan. **Verified on Stormboy:** two corrupt plugins were rejected with `E_ELF_INVALID`; `hello.sprx` loaded.

- Scans: `mode=unknown` now snapshots all scannable memory into a temp file under `/data/ps5_mod_env/scan/` (disk cap 512 MB by default via `snapshot_cap_mb`, hard max 2 GB, 256 MB of free space always kept), refines it in chunks against live memory, and switches to the in-memory list once <= 500,000 candidates remain. Exact/range scans keep the 500,000-candidate list. `/scan/value` now reports `truncated`, `engine`, `scanned_bytes`, `scannable_bytes`, `cap_bytes`. The file is deleted on reset, a new scan, shutdown and at the next start. Device-memory guard unchanged. **Verified on Stormboy only up to a 64 MB cap** (the 512 MB default was never run; this build lowers it to 64 MB).

- Save backup: the automatic first-write backup no longer reports success when it failed. A failed backup is retried (every 60 s at most) instead of being marked done, copy errors (disk full) count as failures, "no save data" is not a failure, and every successful write/patch/inject response carries `backup_warning` while the title is not covered. The write still proceeds (the backup is a safety net, not a gate). **Verified on Stormboy:** the automatic backup was created and the failure path produced the warning (via `backup_root`).

### Added (stage 4)
- `sdk/`: plugin SDK 0.1, experimental (C ABI, file log, notification, pattern search, virtual-pad read; hooks declared but unsupported), `hello` example and `probe` experiment plugin. Pure logic unit-tested on PC; **verified on Stormboy:** `hello` and `probe` ran inside the game (file log, AOB search, pad file). Not verified: whether the notification is visible.
- `host/ps5mod/` Python package (`PS5Client`, `verify_sprx`, `convert_screenshot`); the CLI/MCP bridge re-exports it unchanged.
- `docs/openapi.json` generated from the daemon sources with a drift test; `docs/SDK_DESIGN.md`.

### Added (stage 5)
- `python -m ps5mod.port`: host-side patch porting between two versions of an executable (masked signatures, string cross-references, anchor votes) with per-line confidence and evidence; unresolved lines are never guessed and partially ported blocks keep the old `AppVer`. Tested on synthetic images only; **still not verified on real game dumps**.

### Added (stage 6)
- Mod packages: `mod.json` manifest, `GET /mods/list`, `GET /mods/journal`, `POST /mods/validate|enable|disable|recover`, WebUI card, journaled install with full rollback, conflict and dependency checks, recovery of interrupted installs at start. Logic tested on a PC with fault injection at every file operation; **verified on Stormboy:** enable over an existing file, byte-exact disable, recovery of an interrupted install and of an interrupted disable. VFS redirects are recorded only (experiment documented in `docs/VFS_EXPERIMENT.md`).

### Added (stage 7)
- `python -m ps5mod.agent`: scripted, resumable research runner (limits, kill file, JSONL log, cleanup on every exit). Tested with a fake client only; **never run against a console**.

### Added (stage 8)
- `python -m ps5mod.crash`: maps a crash report to module, symbol and ranked suspect mods with evidence (verified on one real crash: it reports the signal and what was active; the console gives no fault address, so there is no address-based ranking there). `docs/LUA_DESIGN.md`: Lua runtime design and experiment (nothing built).

### Security
- HTTP: request bodies over 64 KB are now read only after the PIN in `X-API-Key` is verified. Before, an unauthenticated client could make the daemon buffer up to 32 MB per connection (16 connections) before getting a 401. Built with ps5-payload-sdk and verified on a console: an unauthenticated 10 MB `PUT` is rejected instantly with 401.

### Changed (security)
- PIN lockout is now per client IP (`src/attempt_limiter.hpp`, unit-tested; lock and unlock verified on a console) with a global ceiling of 30 wrong PINs / 10 min. Before, anyone on the LAN could keep the owner permanently locked out.

### Fixed
- Host bridge: a wrong PIN on the binary stream now raises a clear "PS5 rejected the API key" error instead of a bare `EOFError`.

### Changed (stage 3)
- `NetServer::dispatch()` (1,400 lines) is split into one handler file per area under `src/handlers/` (`ai`, `fs`, `logs`, `proc`, `mem`, `scan`, `hooks`, `debug`, `watch`, `exec`, `sprx`, `patch`, `vfs_save`, `console`, `selftest`, plus `util`). The code was moved verbatim (only `return resp;` became `return true;`), the route order is unchanged and `tests/routes.manifest` (95 routes, generated by `tests/gen_routes.py`) is identical before and after; a test also checks every endpoint in the README exists. `net_server.cpp` went from 2,085 to 643 lines. **Verified on Stormboy:** the live suite and `compat_check.py` pass on the refactored daemon.

### Changed (stage 2)
- XML patch parsing and AOB pattern parsing/matching moved verbatim from `injector.cpp`/`mem_engine.cpp` into `src/patch_parse.hpp` (new `xml_split_blocks`, `aob_match_at`), covered by `tests/cpp/test_patch_parse.cpp` incl. every truncation and 20,000 random mutations under ASan/UBSan. `tests/run_all.py` now runs every `tests/cpp/test_*.cpp`; `tests/run_sanitized.py` runs them under ASan+UBSan. The daemon runs on Stormboy with this code (live suite passed).

### Changed
- Path whitelist logic moved from `safety.cpp` into the dependency-free `src/path_policy.hpp` (behaviour unchanged).

## [1.1.0] - 2026-12-20
- WebUI: virtual controller, screenshot button, XML patch picker; AI tools and guide.
- Hardened scans and ptrace, `mask_jump32` near-cave, documented plugin RWX arena.
- Verified PS4/PS5 compatibility, real XML patch engine, working virtual pad.

## [1.0.0] - 2026-12-19
- New WebUI; per-console 6-digit PIN with lockout on HTTP, binary stream and FTP.
- Path traversal rejected in save and XML patch Title IDs; whole-eboot dump; remote call, debugger detach, plugin injection and game launch fixes.
