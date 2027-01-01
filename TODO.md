# TODO: open work only

Finished work is in CHANGELOG.md, PLAN.md and docs/FIXED_LIMITATIONS.md. Limits that remain are in LIMITATIONS.md.
Rules for console work: never write the console IP or PIN to a file; deploy exactly the ELF that was built and hashed for the release; one game at a time.

**After every addition, update the md files in the same piece of work; an item is not done before that:**
- `README.md` (what it does), `docs/API_REFERENCE.md` (endpoint and tool lists, a curl example), `CHANGELOG.md`, and `/ai/capabilities` for a new endpoint.
- `AI_AGENT_GUIDE.md`, `AGENTS.md` and `.claude/skills/ps5-mod-env/SKILL.md` when an agent should use it or behave differently. People's agents learn new rules from these files.
- `LIMITATIONS.md` (new limits, closed ones move to `docs/FIXED_LIMITATIONS.md`) and this file (delete what is done).
- Say what was tested on a console and what was not. Text about a feature goes to GitHub together with its code, not before.
- **The newest ps5-payload-sdk, always.** Before every release build: `python tools/sdk_check.py --sdk <folder>`; `old` means build the newest source first (CONTRIBUTING.md).

- The README stays short (what it is, install, main limits); the rest goes to `docs/`. Do not move anything to the GitHub wiki: it is a separate repository and AI agents that scan the project would not see it.

## START HERE (when the owner says "continue the todo")
State on 2027-01-01: **1.3.3 beta is finished on the branch `fixes-1.3.3` and not released**; the owner decides when. `main` and the last release are 1.3.2 beta. Release: merge, tag `v1.3.3-beta`, both ELF files (`build/r133/`, built from this source) and their SHA-256, the date in the CHANGELOG, this line.
Build: MSYS2, `PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk-1442` (source ca939c8), `MSYSTEM=UCRT64`, PATH with `/ucrt64/bin`, a clean `OBJ_DIR`.
Look at a screenshot before every Cross: it once started a new game in Storm Boy.

Two problems of 1.3.1, each seen once, cause not proven: the whole console went down while a daemon was being replaced, and a daemon lost its capabilities. 1.3.2 puts all kernel access behind one lock and does not exit inside it; neither was seen again.

**Ready for the release of 1.3.3?** (2027-01-01; delete this list after the release)
- [x] ps5-payload-sdk is the newest source (`tools/sdk_check.py`)
- [x] Both ELF files were built a second time from a clean folder: the same code, only the 16 bytes of the build id differ
- [x] Normal ELF on the console: `compat_check` without a failure on a PS4 and a PS5 title
- [x] All tests on the PC (`tests/run_all.py`), the sanitizer run, ruff
- [x] Tester ELF on the console with a PS4 game: 24 of 24
- [x] Release notes (`RELEASE_NOTES.md`) and `SHA256SUMS.txt` in `build/r133/`
- [ ] Yes from the owner, then: date in the CHANGELOG, merge to `main`, CI green, tag and release

Waiting for a yes from the owner (ask together, at the end):
- [ ] `version` in `plugin.json`: without it every commit on `main` is an update; with it users get one only when the number goes up, so it must be raised in every release.

Code review (2027-01-01): read completely: pad, macros, `/watch`, login, HTTP and binary server, FTP, path checks, settings, all request handlers, the bridge's tools and server loop. What it found is in the CHANGELOG under 1.3.3.

## The agent can do these alone
- [ ] Not read line by line yet: `mem_engine.cpp` (hooks, debugger), `injector.cpp`, `plugin_service.cpp`, `vfs_apply.cpp`, `webui.hpp`.
- [ ] One recorded demo on an offline game, driven by the agent: find a value, patch it, XML patch that works.
- [ ] A thread that really runs inside the bytes of a hook at the moment of the write (the retry path of the stopped-thread write) has no console test; the bookkeeping is unit-tested and 30 cycles on private pages passed.

## Needs the owner at the console
Why not tested yet: each of these needs a hand on the real controller, on the network, or a game to play.
- [ ] Controller: PS pressed in the middle of a macro (LIMITATIONS 16). Without a macro it passed.
- [ ] `wait_log` in a macro with a log that a game really writes (tested with a file written over FTP).
- [ ] Network watch, long outage: switch the console's network off for about two minutes with the daemon running, then back on (LIMITATIONS 9). Switching to another network already worked (2026-12-23).

## Waits for other people or files that are not here
Why not yet: one console, one firmware, no second version of the same game and no PS3 or Xbox 360 game here. The full list with reasons: LIMITATIONS.md, "Not tested yet, and why".
- [ ] `ps5_guest_ram` with real save states of a PS1, PSP and N64 game, and one cheat made with it switched on in an emulator on the console. Reading the emulator's memory live is given up: it is DEVICE memory (seen in RetroArch), such reads have hung the console.
- [ ] `ps5_port_check` against a real PS3 and Xbox 360 game. Real homebrew for PS1, PS2, PSP, N64 and a PS3 package are recognized (2027-01-01).
- [ ] Stabilisation release: stop adding features for a while, run the tester ELF with 3-5 outside testers on other firmwares and games (the owner organizes the testers), fix what they find, then release.
- [ ] 3-5 outside testers with other firmwares and games (all verification is firmware 13.60, one console).
- [ ] Patch porting on a real pair of dumps (two versions of one title; today only synthetic data).
- [ ] Watch the issues for reports of a console crash with 1.3.2 and 1.3.3 beta, and for `"repairs"` above 0 in `GET /daemon/creds`.

## Ideas for later, no release needs them
- [ ] **Frame times from outside**, e.g. `GET /perf/frames?seconds=60`. First experiment: one remote call of `sceVideoOutGetFlipStatus` in the game, twice, and compare the counters (worst case: the game crashes).
- [ ] **A quick JPEG screenshot without the Create button.** Not through kernel reads of the framebuffer (DEVICE memory, has hung the console). First: only list which screenshot functions the system libraries export, without calling them.
- [ ] Memory tools for a port that runs as a plain payload (today `CUSA` / `PPSA` game processes only). Needs its own safety design.
- [ ] General detour from a plugin hook (LIMITATIONS 2); needs its own design and approval.
- [ ] Hook installed before the game's first file access (suspended start), if the loader ever allows it (LIMITATIONS 4).
- [ ] Screenshot converter inside the daemon (idea from the owner): `/capture` returns JPEG XR (4K, HDR); today a PC-side helper (Windows WIC) converts it. Decoding in the daemon needs a decoder library and 30+ MB per frame; only worth it if the PC helper becomes a problem.
- [ ] Lua scripting (postponed, `docs/LUA_DESIGN.md`).

## Last, not urgent: tests that can take the console down
Decision of the owner (2027-01-01): these wait until everything else is done. Only with the owner's yes, the kernel log recorder on, and nothing else running.
- [ ] Plugin hooks: install 64 hooks on Stormboy and remove them (LIMITATIONS 3). *Why not yet:* 128 writes into the code of a running game, and nobody needs 64 hooks today.
- [ ] Snapshot scan with a cap larger than 64 MB. *Why not yet:* hundreds of MB through the kernel path that stalled before.
- [ ] A daemon killed in the middle of a large mod copy. *Why not yet:* the console went down once while a daemon was replaced; the recovery is unit-tested.
- [ ] Anything that reads DEVICE memory (`allow_device`), also faster bulk reads (LIMITATIONS 5) and reading an emulator's memory live. *Why not yet:* such reads have hung the console.

## Unexplained, watch for it
- A compat_check run failed once at `watchpoint/set` (E_NET); three later runs passed.
- Early daemon requests can fail when the live suite starts within seconds of a deploy (the daemon answers `/health` before system queries work); passed on repeat.
- Old daemon copies stayed alive until a reboot in early sessions; the takeover logic now stops an old instance, but a clean check after several redeploys in a row was not recorded.
- 1 MB client-thread stacks broke the daemon after the second 64 MB scan (fixed by 4 MB stacks; exact cause unknown).
