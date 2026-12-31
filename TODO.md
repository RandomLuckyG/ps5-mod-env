# TODO: open work only

Finished work is in CHANGELOG.md, PLAN.md and docs/FIXED_LIMITATIONS.md. Limits that remain are in LIMITATIONS.md.
Rules for console work: never write the console IP or PIN to a file; deploy exactly the ELF that was built and hashed for the release; one game at a time.

**After every addition, update the md files in the same piece of work; an item is not done before that:**
- `README.md` (what it does), `docs/API_REFERENCE.md` (endpoint and tool lists, a curl example), `CHANGELOG.md`, and `/ai/capabilities` for a new endpoint.
- `AI_AGENT_GUIDE.md`, `AGENTS.md` and `.claude/skills/ps5-mod-env/SKILL.md` when an agent should use it or behave differently. People's agents learn new rules from these files.
- `LIMITATIONS.md` (new limits, closed ones move to `docs/FIXED_LIMITATIONS.md`) and this file (delete what is done).
- Say what was tested on a console and what was not. Text about a feature goes to GitHub together with its code, not before.

## START HERE (when the owner says "continue the todo")
State on 2026-12-31. Work on the branch **`daemon-macros-watch`** (on GitHub too). It holds everything: the plugin work that is already on `main`, and the code for parts 1-3 below. That code is unit-tested on a PC and builds, but **none of it has run on a console yet**. The local `main` is older and has diverged from GitHub: do not work on it and do not push it.

What to do when the owner says "continue":
1. `git status` and `git switch daemon-macros-watch`. Ask once for the console's address, the PIN and which game to use.
2. The ELF to test is `build/branch-test/ps5_mod_env.elf` (normal build, not in git), SHA-256 `5c04c713b5d2bf93a25f614df0494035850507d54d8b003394b9b248ae9305ed`. Check the hash. Missing, or `src/` changed since: `make TARGET_DIR=build/branch-test TARGET=build/branch-test/ps5_mod_env.elf TARGET_DBG=build/branch-test/ps5_mod_env.debug.elf OBJ_DIR=build/obj-branch`, and write the new hash here.
3. Close the game, then send it: `python host/ps5_ai_bridge.py --host <PS5_IP> send-payload build/branch-test/ps5_mod_env.elf --port 9021`. Not with `install-daemon`: that sends the official release. Both say version 1.3.0; only the new build answers `GET /console/status`.
4. Run the console list below: 1 to 6 first (the new code), then 0a to 0c and 0, which need no new daemon. Item 0 replaces the test build with the release, so it comes last. Note pass or fail for each one here.
5. Fix what fails, test again, write the documentation (below), then report to the owner. **Merge to `main` only after the owner says so.**

The owner gave the go-ahead to test everything here on the console; what is known to hang it stays off limits (kernel reads of DEVICE pages, live scans of code over 32 MB, several memory operations at once).

Waiting for a yes from the owner (ask together, at the end):
- [ ] Release notes of v1.3.1-beta: a line that the ELF files are GPL-3.0-or-later, with a link to `THIRD_PARTY_NOTICES.md`.
- [ ] GitHub topics `claude-code-plugin` and `claude-skills` (the others are set).
- [ ] `docs/webui-logs.png` shows a local user id of the console: blur it.
- [ ] `version` in `plugin.json` at the next release: without it every commit on `main` is an update; with it users get one only when the number goes up, so it must be raised in every release.
- [ ] Review of the whole code in a session of its own: first parts 1-3, then login, FTP, path checks and the bridge.

On a PC, no console needed:
- [ ] Ideas 1, 4, 5, 6 of the port project (below).
- [ ] MCP tools: `ps5_wait_event` (`GET /watch`), `ps5_pad_macro` (run, status, cancel), `require_game` for `ps5_pad_send` and `ps5_pad_and_see`, part of a file. The HTTP timeout of the client must be longer than the wait. Then point the waiting rules in `AI_AGENT_GUIDE.md`, `AGENTS.md` and the skill to `ps5_wait_event` (they name `ps5_wait_until` for the published version).
- [ ] `docs/API_REFERENCE.md` section with a curl example for `/watch`, `/fs?offset=` / `tail=`, `/console/status`, `/pad/macro`; endpoint list, `/ai/capabilities`, CHANGELOG.

On the console, in this order (deploy the build, one game at a time):
- [ ] 0a. `ps5_api` on the console: `GET /console/crash`, `GET /perf`, one `POST /scan/value` and a log through `GET /fs`.
- [ ] 0b. The check flow on 13.60 with the firmware taken out of a local copy of the table: tester ELF, start a game, call again (`E_GAME_RUNNING`, passed), close it, call again: the normal ELF runs. Then once more: no check.
- Releases are built with the new SDK only (decided 2026-12-31).
- [ ] 0c. `ps5_dlsym_batch` (it never worked through MCP before the fix): two symbols of `libkernel.sprx`.
- [ ] 0. `install-daemon` (published 2026-12-31, never run against a console): first with no daemon running, then `--update` with a game open (must refuse) and with none. Then remove "not run against a console yet" from CHANGELOG and the release notes.
- [ ] 1. `compat_check` and the firmware check still pass (the watchdog changed: a single failed game lookup no longer counts as an exit).
- [ ] 2. `/console/status`: no game, game running, closed by the daemon, closed by hand, crash.
- [ ] 3. `/fs?offset=` and `tail=` on a growing log; `/dev/klog` must be refused.
- [ ] 4. `/watch`: match, exit, crash, timeout; the client disconnects; other requests keep working while 4 wait; the fifth gets `E_BUSY`.
- [ ] 5. `/pad/macro`: menu navigation with `wait_log` and `shot`; cancel; the game is closed in the middle (no press may reach the home screen); a second macro gets `E_BUSY`; the pad is closed at the end every time.
- [ ] 6. `require_game: true` with no game: `E_NO_ACTIVE_GAME`, nothing pressed.
- [ ] 7. Ideas 2, 3 and 7 below: experiments.

## Parts 1-3: written, not console-tested
- Part 1, `POST /pad/macro`, `GET /pad/macro/status?id=&wait=`, `POST /pad/macro/cancel`: steps `press`, `sleep`, `wait_log`, `shot`, `repeat`; a stored macro runs by name from `/data/ps5_mod_env/macros/<name>.json`. `wait_log` takes `"from": "previous_step"` for a line that is written while the button before it is still held. Code: `src/pad_macro_plan.hpp`, `src/pad_macro.cpp`.
  Done when: one call takes a freshly launched game through menu navigation and a level load, returns as soon as the log line appears, and stops with a clear error if the game crashes on the way.
- Part 2, `GET /watch`, `GET /fs` with `offset` / `length` / `tail`, `GET /console/status`. Code: `src/log_tail.hpp`, `src/file_follow.hpp`, `src/game_run.hpp`, `src/game_watch.hpp`, `src/handlers/observe.cpp`.
- Part 3, an agent that waits must notice a crash: `status` in `ps5_snapshot`, `require_game` for `/pad/inject` and `/pad/combo` (opt-in, so existing clients keep working). MCP tool still missing (above).
- Limits built in: at most 4 waiting requests of the 16 connections, 5 minutes each; regular files only; before every macro press the game must still be alive; no PS button in macros; 20 screenshots per macro and the last 5 macros kept.

## Ideas from a port project (skate. PS4 title on PS5, firmware 13.60, 2026-12-31)
Check first what already exists; new behaviour only if the API stays backward compatible.
- [ ] 1. **Keep the game's log with the crash report.** A client registers files to watch; on crash, exit and before the next launch the daemon copies them next to the report. Why: the plugin's log is rewritten at every launch, so a crash's log is lost unless read before starting the game again. Risk: low (limit size, number of files and kept copies).
- [ ] 2. **Virtual pad opened after the game started.** Seen: the game ignored the presses, and the physical controller stopped working while the pad was open (cause not investigated). Open it as part of `/console/launch`, or answer a clear warning that the game does not read it. Risk: low; needs the console. It matters for part 1: a macro opens the pad while the game already runs.
- [ ] 3. **Frame times from outside** (if feasible), e.g. `GET /perf/frames?seconds=60`: flip-interval histogram and the time of each slow frame. `/perf` has temperatures and memory only. Why: measuring stutters meant building a logger into the plugin. Risk: unknown, never tried. First experiment: one remote call of `sceVideoOutGetFlipStatus` in the game, twice, and compare the counters (worst case: the game crashes).
- [ ] 4. **GPU crash reports.** For `GPU_FAULT_PAGE_FAULT_ASYNC`: no address, registers or backtrace, and `klog_tail_50` is mostly memory statistics (`[SceShellCore] FMEM` lines, one per process). Filter that noise and keep more lines from before the exception. The port project has a real report to test with. Risk: low.
- [ ] 5. **`/payload/send` from the PC.** Accept the ELF's bytes (today: a path on the console only) and return the first seconds of the payload's output. Risk: low.
- [ ] 6. **`/console/launch` states.** While the title is already coming up it returns a raw code (seen `0x80940010` and `0x8094000c`); answer a named state such as "already launching" or "already running" (new field, keep `E_CONSOLE_OP`). Risk: low.
- [ ] 7. **A quick JPEG screenshot without the Create button.** `/capture/live` presses Create and returns HDR JPEG XR. In this project screenshots ended up coming from a third-party stream shown in OBS. Risk: unknown. Not through kernel reads of the framebuffer (DEVICE memory, has hung the console). First experiment: only list which screenshot functions the system libraries export, without calling them.

## Needs the owner at the console
- [ ] Network watch, long outage: switch the console's network off for about two minutes with the daemon running, then back on (LIMITATIONS 9). Switching to another network already worked (2026-12-23).
- [ ] Plugin hooks: install 64 hooks on Stormboy and remove them (LIMITATIONS 3).

## Hardening (from an outside review, 2026-12-23; needs the console)
- [ ] A thread that really runs inside the bytes of a hook at the moment of the write (the retry path of the stopped-thread write) has no console test; the bookkeeping is unit-tested and 30 cycles on private pages passed.

## Release readiness (from the same review)
- [ ] Stabilisation release: stop adding features for a while, run the tester ELF with 3-5 outside testers on other firmwares and games (the owner organizes the testers), fix what they find, then release.
- The README stays short (what it is, install, main limits); the rest goes to `docs/`. Do not move anything to the GitHub wiki: it is a separate repository and AI agents that scan the project would not see it.

## Feature work
- [ ] General detour from a plugin hook (LIMITATIONS 2); needs its own design and approval.
- [ ] Faster bulk direct-memory reads: one larger request per page (LIMITATIONS 5).
- [ ] Hook installed before the game's first file access (suspended start), if the loader ever allows it (LIMITATIONS 4).
- [ ] Screenshot converter inside the daemon (idea from the owner): `/capture` returns JPEG XR (4K, HDR); today a PC-side helper (Windows WIC) converts it. Decoding in the daemon needs a decoder library and 30+ MB per frame; only worth it if the PC helper becomes a problem.
- [ ] Lua scripting (postponed, `docs/LUA_DESIGN.md`).

## Testing still missing
- [ ] 3-5 outside testers with other firmwares and games (all verification is firmware 13.60, one console).
- [ ] One recorded demo on an offline game, driven by the agent: find a value, patch it, XML patch that works.
- [ ] Patch porting on a real pair of dumps (two versions of one title; today only synthetic data).
- [ ] Snapshot scan with a cap larger than 64 MB; a daemon killed in the middle of a large mod copy; whether a plugin's on-screen notification is visible.
- [ ] Image cache: a dump taken while the game is loading (LIMITATIONS 7).

## Unexplained, watch for it
- A compat_check run failed once at `watchpoint/set` (E_NET); three later runs passed.
- Early daemon requests can fail when the live suite starts within seconds of a deploy (the daemon answers `/health` before system queries work); passed on repeat.
- Old daemon copies stayed alive until a reboot in early sessions; the takeover logic now stops an old instance, but a clean check after several redeploys in a row was not recorded.
- 1 MB client-thread stacks broke the daemon after the second 64 MB scan (fixed by 4 MB stacks; exact cause unknown).
