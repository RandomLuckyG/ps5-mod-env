# TODO: open work only

Finished work is in CHANGELOG.md, PLAN.md and docs/FIXED_LIMITATIONS.md. Limits that remain are in LIMITATIONS.md.
Rules for console work: never write the console IP or PIN to a file; deploy exactly the ELF that was built and hashed for the release; one game at a time.

**After every addition, update the md files in the same piece of work; an item is not done before that:**
- `README.md` (what it does), `docs/API_REFERENCE.md` (endpoint and tool lists, a curl example), `CHANGELOG.md`, and `/ai/capabilities` for a new endpoint.
- `AI_AGENT_GUIDE.md`, `AGENTS.md` and `.claude/skills/ps5-mod-env/SKILL.md` when an agent should use it or behave differently. People's agents learn new rules from these files.
- `LIMITATIONS.md` (new limits, closed ones move to `docs/FIXED_LIMITATIONS.md`) and this file (delete what is done).
- Say what was tested on a console and what was not. Text about a feature goes to GitHub together with its code, not before.
- **The newest ps5-payload-sdk, always.** Before every release build: `python tools/sdk_check.py --sdk <folder>`; `old` means build the newest source first (CONTRIBUTING.md).

## START HERE (when the owner says "continue the todo")
State on 2027-01-01: **1.3.3 beta is finished on the branch `fixes-1.3.3` and not released**; the owner decides when. `main` and the last release are 1.3.2 beta. Release: merge, tag `v1.3.3-beta`, both ELF files (`build/r133/`, built from this source) and their SHA-256, the date in the CHANGELOG, this line.
Build: MSYS2, `PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk-1442` (source ca939c8), `MSYSTEM=UCRT64`, PATH with `/ucrt64/bin`, a clean `OBJ_DIR`.
Look at a screenshot before every Cross: it once started a new game in Storm Boy.

Two problems of 1.3.1, each seen once, cause not proven: the whole console went down while a daemon was being replaced, and a daemon lost its capabilities. 1.3.2 puts all kernel access behind one lock and does not exit inside it; neither was seen again.

Waiting for a yes from the owner (ask together, at the end):
- [ ] `version` in `plugin.json`: without it every commit on `main` is an update; with it users get one only when the number goes up, so it must be raised in every release.
- [ ] Review of the whole code in a session of its own: first `pad_session` / `console_io`, macros and `/watch`, then login, FTP, path checks and the bridge.

Experiments:
- [ ] **Frame times from outside**, e.g. `GET /perf/frames?seconds=60`. First experiment: one remote call of `sceVideoOutGetFlipStatus` in the game, twice, and compare the counters (worst case: the game crashes).
- [ ] **A quick JPEG screenshot without the Create button.** Not through kernel reads of the framebuffer (DEVICE memory, has hung the console). First: only list which screenshot functions the system libraries export, without calling them.
- [ ] **Kernel log as a stream** instead of asking once a second: the very last lines before a panic can be missing today.

For ports and mods of older games:
- [ ] **Memory of the old console inside an emulator:** find the block by itself (PS1 2 MB, PS2 32 MB ...) and accept addresses of the old console in `ps5_mem_read`, `ps5_mem_write` and scans, with big-endian numbers for PS3, Xbox 360 and N64. Needs a game in an emulator on the console to test with.
- [ ] `ps5_port_check` against real games of each console: today it is tested with made-up files and two real folders (PC game, source code).
- [ ] Memory tools for a port that runs as a plain payload (today `CUSA` / `PPSA` game processes only). Needs its own safety design.

## Needs the owner at the console
- [ ] Controller: PS pressed in the middle of a macro, and a pad on a USB cable (LIMITATIONS 16). Without a macro it passed.
- [ ] `wait_log` in a macro with a log that a game really writes (tested with a file written over FTP).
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
- [ ] Watch the issues for reports of a console crash with 1.3.2 and 1.3.3 beta, and for `"repairs"` above 0 in `GET /daemon/creds`.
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
