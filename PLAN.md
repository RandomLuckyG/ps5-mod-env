# PLAN: where the project stands

Short and current. The old stage-by-stage log and the console session records are in [docs/PLAN_ARCHIVE.md](docs/PLAN_ARCHIVE.md).

## State (v1.2.0, 2026-12-23)

- All planned stages (0 to 8) and the two limitation rounds are done and released. Version 1.3.2 beta is the latest release, 1.3.3 beta is finished and waits for its release; a tester ELF for other firmwares is part of it.
- Everything was verified on one console, firmware 13.60 only. Other firmwares: [docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md).
- Open work: [TODO.md](TODO.md). Open limits: [LIMITATIONS.md](LIMITATIONS.md). What changed: [CHANGELOG.md](CHANGELOG.md). Evidence for fixed limits: [docs/FIXED_LIMITATIONS.md](docs/FIXED_LIMITATIONS.md).
- Not built on purpose: Lua scripting (design only, [docs/LUA_DESIGN.md](docs/LUA_DESIGN.md)).

## Rules for any further work

- One branch per task, small commits, a test with each fix. No push, merge, tag or release without the owner's approval.
- Never claim something works on a PS5 unless it was really run on a console. Failed experiments are reported, not hidden.
- Keep the PIN, the per-client lockout, the write whitelist, the game-process lock and the device-memory guard. Keep the REST API backward compatible (new fields and endpoints only).
- Console work: one game at a time; never write the console address or PIN to a file, a commit or a log; deploy exactly the ELF that was built and hashed.
- The README claims only what was verified.
