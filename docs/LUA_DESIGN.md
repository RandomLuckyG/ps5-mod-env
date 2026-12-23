# Lua scripting: design and experiment (nothing built)

**Postponed by the owner (2026-12-22).** Nothing is built or vendored until the owner reopens this.

Status: **design only.** No Lua source is vendored and no runtime exists. docs/PLAN_ARCHIVE.md asked for an owner decision at the start of
this stage; the autonomous run could not wait, so the recommended option below is recorded as the default and nothing is
built on it until the owner confirms.

## Where the runtime has to live

Plugins (SPRX) may import only libkernel (no libc, no malloc, no printf), and Lua 5.4 needs libc. So the interpreter cannot
run inside the game. It runs **in the daemon** (which has the full payload-SDK libc) and acts on the game remotely through
the existing memory engine. Consequences: every `mem.read` is a cross-process call (microseconds to milliseconds, not
nanoseconds), so scripts are for logic that runs a few times per frame at most; per-frame hot paths still need a plugin or hook.

## Proposed API (small on purpose)

| Lua | Maps to | Guards that stay in force |
|---|---|---|
| `mem.read(addr, len)`, `mem.rva(x)` | `MemEngine::read_mem` | device-memory guard, game-process lock |
| `mem.write(addr, bytes)` | `SafetyGuard`-checked write | first-write save backup, write whitelist, game-process lock |
| `log(level, text)`, `notify(text)` | `LogHub`, toast | none needed |
| `timer.after(ms, fn)`, `timer.every(ms, fn)` | one scheduler thread | max 32 timers, min period 16 ms |
| `pad.press(buttons, hold_ms)` | virtual pad | the pad must already be open |
| `hook.ret_int(addr, value)` | existing hook manager | hooks are removed when the script is unloaded |

Not provided: `io`, `os`, `package`, `require`, `load`/`dofile` of arbitrary files, `string.dump`, sockets, `debug`. Scripts are
read only from `/data/mods/<id>/scripts/` (a package asset, so install/rollback from stage 6 covers them).

## Limits

* Instruction budget per call (a count hook every 1,000 VM instructions; default 1,000,000 per callback, then the callback is
  aborted and the script is disabled with a log line).
* Memory cap through a custom allocator (default 4 MB per script) so a script cannot exhaust the daemon.
* Hot reload: file mtime check every 500 ms; on reload the old state is closed first (timers cancelled, hooks removed), a syntax
  error keeps the old version running.
* A script error never reaches the REST layer as a crash: every entry is run under `lua_pcall`.

## Risks

Runs inside the daemon, so a bug in the binding layer can take down the daemon (not only the script); the sandbox must be
tested like the ELF validator was (fuzzed scripts under ASan on the PC build with a fake memory backend). Writes through
`mem.write` are as dangerous as `/mem/write`; they keep every existing guard, but a script can issue them in a loop, so a
write-rate limit (default 100/s) is part of the API.

## Experiment (needs the owner; one offline game; after the decision above)

1. Build the daemon with the Lua runtime, API limited to `mem.read`, `log`, `timer.after`.
2. Script A: read one known address, log it. Hot-reload it twice with a changed address. Pass: logs show the three values,
   no leak growth in `/perf`.
3. Script B: infinite loop. Pass: aborted by the instruction budget, daemon alive, script disabled.
4. Only after 2 and 3 pass: add `mem.write` behind the stage-6 package flow.

## What can be done on a PC before any console run

A host build of the binding layer with a fake memory backend plus a script corpus (sandbox escapes, infinite loops, huge
allocations) under ASan/UBSan. This needs the Lua 5.4 source (MIT) vendored into the repository, which the owner has not
approved yet.
