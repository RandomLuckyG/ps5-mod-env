# TODO: open work only

Finished work is in CHANGELOG.md, PLAN.md and docs/FIXED_LIMITATIONS.md. Limits that remain are in LIMITATIONS.md.
Rules for console work: never write the console IP or PIN to a file; deploy exactly the ELF that was built and hashed for the release; one game at a time.

**After every addition, update the md files in the same piece of work; an item is not done before that:**
- `README.md` (what it does), `docs/API_REFERENCE.md` (endpoint and tool lists, a curl example), `CHANGELOG.md`, and `/ai/capabilities` for a new endpoint.
- `AI_AGENT_GUIDE.md`, `AGENTS.md` and `.claude/skills/ps5-mod-env/SKILL.md` when an agent should use it or behave differently. People's agents learn new rules from these files.
- `LIMITATIONS.md` (new limits, closed ones move to `docs/FIXED_LIMITATIONS.md`) and this file (delete what is done).
- Say what was tested on a console and what was not. Text about a feature goes to GitHub together with its code, not before.

## START HERE (when the owner says "continue the todo")
State on 2026-12-31, night. The work of the branch `daemon-macros-watch` is in **1.3.2 beta**: merged to `main` and released. Work on `main` from now on (the local `main` was old: `git fetch`, then check that it equals `origin/main`).

Two problems, each seen once, cause not proven:
1. **The whole console went down** while the published 1.3.1-beta (after 6 rounds of `compat_check` on Wukong) was being replaced by the published tester ELF. The time fits the exit of the old daemon, before the tester's own checks start (15 s after its start).
2. **The daemon lost its capabilities** during `compat_check` on a loading Wukong and reported the running game as `exit`.

The second one is not new: 1.1.1 had the same symptom after 64 MB scans (CHANGELOG); 4 MB stacks made it go away and the cause was not found.
One explanation fits both, unproven: two threads inside the SDK's kernel access at once (the module lookups of the watchdog took no lock). Published versions have that code. The fix: `src/kmem_lock.hpp` (one lock, authid and caps checked and put back, `/daemon/creds` counts repairs), and the daemon does not exit while a thread is inside a kernel access.
With the fix, after a fresh boot: 1 round on CUSA14233, 5 on PPSA23226 (2 at its menu), 3 replacements normal -> normal and tester -> normal, no crash, 0 repairs. Not tried again: the published files, and normal -> tester (nobody does that).
Build: `PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk-1442`, `MSYSTEM=UCRT64`, PATH with `/ucrt64/bin`, a clean `OBJ_DIR` (an old one mixes objects of both SDKs). Files before the version change: `build/final/ps5_mod_env.elf` SHA-256 `19544b25530a327c8d67e857b8c3383c7a12db3d765b3610b60d98a9ebcb163f`, `build/ftest/ps5_mod_env_tester.elf` SHA-256 `416931136bacb2fe3546fb1b9a393065641843e6776bd7d7eded99d2146a205a`. The released files are in `build/rel/` (hashes in the release).
Do not press Cross without a screenshot first: it started a new game in Storm Boy.

Waiting for a yes from the owner (ask together, at the end):
- [ ] GitHub topics `claude-code-plugin` and `claude-skills` (the others are set).
- [ ] `docs/webui-logs.png` shows a local user id of the console: blur it.
- [ ] `version` in `plugin.json` at the next release: without it every commit on `main` is an update; with it users get one only when the number goes up, so it must be raised in every release.
- [ ] Review of the whole code in a session of its own: first parts 1-3, then login, FTP, path checks and the bridge.

On a PC, no console needed:
- [ ] Ideas 1, 4, 5, 6 of the port project (below).

Passed on the console (13.60): `ps5_api`, `ps5_dlsym_batch`, `compat_check` on CUSA14233 and PPSA23226, `/console/status` (none, running, closed by the daemon, by hand, crash), `/fs` parts, `/watch` (match, exit, crash, timeout, busy, disconnect), `/pad/macro` (steps, cancel, busy, game closed or crashed in the middle), `require_game`, `install-daemon` (nothing running, game open, `--update`).

The check flow for a firmware that is not in the table (0b) passed too, with the fixed files: tester first, `E_CHECK_PENDING`, game, `E_GAME_RUNNING`, passed, normal ELF, no second check. So did `ps5_wait_event` and `ps5_pad_macro`.

Still open on the console:
- [ ] `wait_log` in a macro with a log that a game really writes (tested with a file written over FTP).
- [ ] 7. Ideas 2, 3 and 7 below: experiments.

## Parts 1-3: written, console-tested except for the open items above
- Part 1, `POST /pad/macro`, `GET /pad/macro/status?id=&wait=`, `POST /pad/macro/cancel`: steps `press`, `sleep`, `wait_log`, `shot`, `repeat`; a stored macro runs by name from `/data/ps5_mod_env/macros/<name>.json`. `wait_log` takes `"from": "previous_step"` for a line that is written while the button before it is still held. Code: `src/pad_macro_plan.hpp`, `src/pad_macro.cpp`.
  Done when: one call takes a freshly launched game through menu navigation and a level load, returns as soon as the log line appears, and stops with a clear error if the game crashes on the way.
- Part 2, `GET /watch`, `GET /fs` with `offset` / `length` / `tail`, `GET /console/status`. Code: `src/log_tail.hpp`, `src/file_follow.hpp`, `src/game_run.hpp`, `src/game_watch.hpp`, `src/handlers/observe.cpp`.
- Part 3, an agent that waits must notice a crash: `status` in `ps5_snapshot`, `require_game` for `/pad/inject` and `/pad/combo` (opt-in, so existing clients keep working).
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
- [ ] Watch the issues for reports of a console crash with 1.3.2 beta, and for `"repairs"` above 0 in `GET /daemon/creds`.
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
