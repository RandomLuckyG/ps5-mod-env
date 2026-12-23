# TODO: open work only

Finished work is in CHANGELOG.md, PLAN.md and docs/FIXED_LIMITATIONS.md. Limits that remain are in LIMITATIONS.md.
Rules for console work: never write the console IP or PIN to a file; deploy exactly the ELF that was built and hashed for the release; one game at a time.

## Needs the owner at the console
- [ ] Network watch: switch the console's network off for about two minutes with the daemon running, then back on (LIMITATIONS 9).
- [ ] Plugin hooks: install 64 hooks on Stormboy and remove them (LIMITATIONS 3).

## Hardening (from an outside review, 2026-12-23; needs the console)
- [ ] Hook install writes 10-14 bytes while the game runs: a thread executing that code at that moment can crash the game. Fix: suspend the game's threads (or the process) around the write, resume after. Needs careful console tests, one game at a time.
- [ ] Console-test the refused unknown prologue and the retry after a failed hook removal (the header limits were tested on the console: 40 KB of headers got `431`, a 20-second slow drip was closed, normal requests unchanged).
- [ ] Hook removal and install need an end-to-end test with a real failing write (today only the bookkeeping is unit-tested).

## Release readiness (from the same review)
- [ ] Stabilisation release: stop adding features for a while, run the tester ELF with 3-5 outside testers on other firmwares and games, fix what they find, then release.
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
