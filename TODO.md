# TODO: open work only

Finished work is in CHANGELOG.md, PLAN.md and docs/FIXED_LIMITATIONS.md. Limits that remain are in LIMITATIONS.md.
Rules for console work: never write the console IP or PIN to a file; deploy exactly the ELF that was built and hashed for the release; one game at a time.

## First priority: pad macros with waits (`POST /pad/macro`), feature request from another project
Problem: automated in-game tests are driven from the PC, one HTTP call per button press, with fixed sleeps. Timing depends on the network, every wait is sized for the worst case (about 100 s for a level that may load in 20 s), and when the game crashes the script keeps pressing buttons on the home screen.
Builds on: `/pad/open`, `/pad/inject` (`buttons`, `hold_ms`, `lx`, `ly`, `rx`, `ry`), `/pad/close`, `/capture?trigger=1`, `/fs?path=`, `/console/launch`, `/console/kill`, `/console/crash`.
- [ ] A macro is a list of steps the daemon runs itself: `press` (`buttons`, `hold_ms`, sticks optional; same as `/pad/inject`), `sleep` (`ms`), `wait_log` (`path`, `match`, `timeout_ms`: wait until a NEW line containing `match` appears in the file), `shot` (`name`: capture the screen and keep it for the result), `repeat` (`times`, `steps`). Request body: `{"title_id": "...", "steps": [...]}`.
- [ ] `wait_log` matches only lines written after the step started and copes with the file being truncated or recreated at game launch.
- [ ] Abort the macro if the title exits or crashes; report it with the crash information.
- [ ] Always close the virtual pad at the end, also on error, timeout or cancel.
- [ ] Asynchronous: return a job id, with endpoints for status (current step) and cancel. One macro at a time; a second request gets a clear "busy" error.
- [ ] The result lists each step with start time, duration and outcome, plus the screenshots.
- [ ] Optional: save a macro by name and run it by name.
- Done when: one call takes a freshly launched game through menu navigation and a level load, returns as soon as the log line appears, and stops with a clear error if the game crashes on the way.
- Constraints for the build: PIN, write whitelist and game-process lock stay; new endpoints only (API backward compatibility); add the routes to `tests/routes.manifest` and the OpenAPI file; unit-test the pure parts (step validation, log-tail matching with truncation); console test only with the owner's go-ahead, one game at a time.

## First priority, part 2: observing a running game from a client (feature request from another project)
First check what already exists and document in the README what is already supported; implement and document only what is missing. Known so far: `GET /proc/active` (running game), `GET /console/crash` (last crash report), `GET /logs?since_id=&source=&filter=&tail=` (the daemon's own log hub), `GET /fs` (whole files; no `offset`/`tail` found in the source, verify before implementing).
- [ ] Wait for an event: long-poll `GET /watch?path=<log file>&pattern=<regex>&timeout=<sec>`. Returns as soon as a NEW line matches, or the game process exits or crashes, or the timeout passes. The response says which of the three happened, with the matching line or the exit reason. Why: a client now downloads the whole log every few seconds to notice a crash. The macro step `wait_log` (above) should reuse the same log-tail code.
- [ ] Partial file reads: `GET /fs` with `offset=<byte>` or `tail=<lines>`, also returning the file size, so a client can follow a log without fetching all of it.
- [ ] Status: one endpoint returning the running title ID, pid, uptime and the last exit or crash of the previous run if known. Why: a client must tell "game is loading" from "game is gone". Check first whether `/proc/active` can be extended (new fields only).
- [ ] Requirements: same API key auth as the other endpoints; a waiting request must not block other requests (pad input, file reads) and must be cancelled cleanly when the client disconnects (a long-poll must not hold the daemon's global kernel-memory lock, and must have a hard maximum timeout). README section with a curl example for each.

## First priority, part 3: an agent that waits must notice a crash
Problem: an AI agent works on a game, waits (a sleep, or its turn simply ends), and meanwhile the game crashes. Nothing wakes the agent: a daemon cannot push into an AI session, the agent only learns something when it calls a tool. So the waiting has to happen inside a tool call that returns on a crash, and the agent must re-check before it continues.
- [ ] Rule for agents (written now in `AGENTS.md` and `AI_AGENT_GUIDE.md`, using `ps5_snapshot` and `GET /console/crash`): never wait with a plain sleep; after every wait check that the game still runs and that there was no new crash before the next action.
- [ ] MCP tool (for example `ps5_wait_event`) wrapping `GET /watch` (part 2): waits for a log line, a crash, an exit or a timeout and returns which one happened. Update the rule above to use it once it exists.
- [ ] Pad input with no running game answers a clear error (`E_NO_ACTIVE_GAME`) instead of pressing buttons on the home screen. Check the current behaviour first (new behaviour only if it does not break the existing API).
- [ ] Optional: a `game_alive` / `last_crash_id` field in the answers agents call most (`/health` or `ps5_snapshot`), so a crash is noticed on the very next call.

## Needs the owner at the console
- [ ] Network watch, long outage: switch the console's network off for about two minutes with the daemon running, then back on (LIMITATIONS 9). Switching to another network already worked (2026-12-23).
- [ ] Plugin hooks: install 64 hooks on Stormboy and remove them (LIMITATIONS 3).

## Hardening (from an outside review, 2026-12-23; needs the console)
- [ ] A thread that really runs inside the bytes of a hook at the moment of the write (the retry path of the stopped-thread write) has no console test; the bookkeeping is unit-tested and 30 cycles on private pages passed.

## Release readiness (from the same review)
- [ ] Stabilisation release: stop adding features for a while, run the tester ELF with 3-5 outside testers on other firmwares and games (the owner organizes the testers), fix what they find, then release.
- [ ] Shorten the README further (what it is, a short demo, install, main limits) and keep the rest in `docs/`. Do not move anything to the GitHub wiki: it is a separate repository and AI agents that scan the project would not see it.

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
