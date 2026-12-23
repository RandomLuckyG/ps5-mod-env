# PLAN ARCHIVE (development log, finished)

> This is the old working log of stages 0-8 and of the console sessions up to v1.2.0. It is kept as evidence and is not kept up to date. Current state: [../PLAN.md](../PLAN.md), [../TODO.md](../TODO.md), [../LIMITATIONS.md](../LIMITATIONS.md), [../CHANGELOG.md](../CHANGELOG.md). The experiment pages `VFS_EXPERIMENT.md` and `CONSOLE_EXPERIMENTS.md` were removed after their experiments finished; they are in the git history.

Living document. A new session should read this file first, then `git log` and `git status`.
Update the **Status** table and the **Log** at the end after every stage.

## Ground rules (from the project owner)

- One stage at a time, thin end-to-end version first. After each stage: short summary plus a
  checklist of what the owner must test on the console. Continue only after the owner reports.
- One branch per stage (`stage-N-<name>`), small commits, tests with each commit.
  **No push, no release without asking.**
- Never claim something works on a PS5 unless the owner (or I, on the console, with the owner's
  go-ahead) actually ran it. Failed experiments are reported, never faked or stubbed.
- Keep: PIN, per-client lockout, write whitelist, game-process lock, device-memory guard.
  Keep the REST API backward compatible (new fields and endpoints only).
- No features outside the stage list; suggestions go in "Suggestions" below.
- README claims only what was verified. Chat in Hebrew, code/comments/docs in English.

## Status (updated at the v1.1.1 release, 2026-12-22)

## CURRENT PROCESS (updated 2026-12-23, after Part 1)

**Part 1 is DONE and published.** `main` `ff95d02` = tested source; release `v1.1.1` (pre-release, replaced the old beta) carries `ps5_mod_env.elf`, SHA-256 `f6d7745d8f1f72222589f7474a12141165409034e5efc3e4b59e726b3971ccd5` (built from `ea7e9c0`, copy in `../ps5-mod-env-artifacts/`). Console results and open points are in TODO.md ("Part 1 console results, final"). The console found a real bug on the way: 1 MB request-thread stacks broke the daemon after the second 64 MB scan (3 of 3 runs); 4 MB passed 5 of 5.

Where things stand:
- Branch `review-fixes` (pushed, draft PR) now contains `main`. It adds: challenge-response login (`GET /auth/challenge`), `LIMITATIONS.md`, the console session runner (`host/tests/console_session.py`), `docs/CONSOLE_EXPERIMENTS.md`, `docs/TESTING_GUIDE.md`, the page-protection restore fix, the agent safety rules and the "one game at a time" rule. Its code is NOT console-tested; each item stays "not verified" until its experiment passes.
- Outside testers: wait until the docs (testing guide, safety rules) are on `main`. Owner decision: at the latest in the middle of the Part 2 tests.

Next steps, in order (Part 2, Gate 2 = the owner approves exact steps, risk and undo before each console experiment; Stormboy first; only ONE game running at a time):
1. Experiment 6 (login check + page-protection restore) with an ELF built from `review-fixes`.
2. Then 4, 3, 1, 2 as written in `docs/CONSOLE_EXPERIMENTS.md`; 5 (SDK hooks) only after the owner approves the permission design.
3. Meanwhile on the PC: host-side dump cache + scan (limitation 1), signal-handler plugin (4), in-game read plugin (3), VFS hook design (2).
4. Merge `review-fixes` by PR with green CI after the experiments (or the docs-only part earlier if testers are needed sooner).

> **Status note (v1.1.1 docs pass):** every "NOT VERIFIED ON CONSOLE" marker in the stage sections below was written before the console sessions. The console sections further down ("Console session ...") and "Final state at v1.1.1" are the current truth: the live suite, `compat_check`, FTP integrity, mod packages, the 64 MB snapshot scan, plugins `hello`/`probe`, the save backup and its warning, and the crash mapper were all run on Stormboy. Still unverified: see the list in "Final state".

All stages are merged into `main` and released as **v1.1.1**. The list of what is still unverified is at the end of this file ("Final state").

| Stage | Name | State |
|---|---|---|
| 0 | Foundation | **released in v1.1.1** (merged to `main`); live contract tests and PIN lockout PASSED on console |
| 1 | Fix bugs | **done on PC** (branch `stage-1-fixes`); API contract, compat_check and FTP integrity PASSED on console |
| 2 | Real tests | **released in v1.1.1**; host tests and sanitizers on PC (nothing console-specific) |
| 3 | Structure (split dispatch) | **released in v1.1.1**; live contract suite and `compat_check` (19 PASS + 1 SKIP) PASSED on console |
| 4 | SDK (v0.1 experimental) + Python package + OpenAPI | **released in v1.1.1**; `hello` and `probe` plugins PASSED inside the game (plugin hooks: daemon-mediated `ret_int` built later, proven 2026-12-23) |
| 5 | Patch porting (host) | **released in v1.1.1**; synthetic pairs only, **no real dump pair tried** |
| 6 | Mod packages (VFS: experiment only) | **released in v1.1.1**; `/mods/*`, pre-existing-file restore and interrupted install/disable recovery PASSED; VFS not applied |
| 7 | Research agent | **released in v1.1.1**; fake-client tests only, **never run against the console** |
| 8 | Lua (postponed, design only) + crash diagnosis | **released in v1.1.1**; crash mapper run on one real crash (no fault address available, lists what was active) |

### Stage 0: foundation (committed on `stage-0-foundation`, not pushed)

Verified here (PC): C++ host tests (JSON/hex/base64, path policy, attempt limiter), Python mock
suite, repo-consistency tests, `ruff`. Verified on the console (<PS5_IP>, firmware not
recorded: owner left it blank): daemon builds with the SDK without warnings; `test_api_contract.py --live` 11 passed /
2 skipped; unauthenticated 10 MB `PUT` rejected with 401 before the body is read; authenticated
300 KB `PUT` works; 5 wrong PINs lock the client, the correct PIN works again after ~60 s.
**Not verified:** per-IP isolation (needs a second host); the GitHub Actions workflow has never run
(needs a push); `compat_check.py` (needs a running game). *Later: CI ran on GitHub (first Linux run failed on a type mix in `scan_snapshot.hpp`, fixed in 1.1.1); `compat_check.py` passed on Stormboy; per-IP isolation is still untested.*
Files: `.github/workflows/ci.yml`, `src/path_policy.hpp`, `src/attempt_limiter.hpp`, `tests/`,
`SECURITY.md`, `CONTRIBUTING.md`, `CHANGELOG.md`, `.clang-format`, `.editorconfig`,
`pyproject.toml`, edits in `net_server.*`, `safety.*`, `ftp_server.cpp`, `ps5_ai_bridge.py`, README.

## Verification of the reported issues (against the code, not the report)

| # | Claim | Verdict | Notes |
|---|---|---|---|
| 1 | FTP STOR/RETR reply 226 even on failure | **Correct** | `ftp_server.cpp` ~422 and ~455 send `226` unconditionally; `wok`/`rok` are only passed to `xfer_end`. STOR opens the final path with `O_TRUNC` and writes in place, so a dropped upload destroys the old file. Extra findings: RETR ignores `read()` errors (`n<0` ends the loop like EOF); STOR cannot tell a client abort from a clean EOF (stream mode) except through the `ALLO` size hint the host client already sends; `REST` resume must keep writing in place. |
| 2 | `scan_value` "unknown" stops at 500,000 candidates (~2 MB of u32) | **Correct, with two corrections** | `kCacheCap = 500000` (`mem_engine.cpp` ~898). 2 MB is the *address coverage* (500k x 4 B); RAM cost is much higher because each `ScanResult` holds a `std::vector` (roughly 100 B per candidate, ~50 MB at the cap). The cut is silent (no flag), and it is in address order, so later regions are never scanned. Refinement does one `read_mem` per candidate (slow for large sets). |
| 3 | `manual_map_elf` does not validate offsets/sizes/indexes | **Correct, and worse** | Unchecked: `e_phoff`/`e_phnum`/`e_phentsize` vs file size; `p_vaddr+p_memsz` overflow; `p_filesz > p_memsz` (the `memcpy` into `image` can write past the buffer, only `p_offset+p_filesz` is checked and that can wrap); dynamic-table size; `rela` `tbl_vaddr+tbl_sz` wrap; `syms[rsym]` index and `symtab_off` not bounded by `image.size()` (OOB read); `strtab_off+st_name` not bounded or NUL-terminated (OOB read / unterminated `std::string`); `r_offset+8` wraps; section-header offset math can wrap. Also: the private RWX region is allocated in the game *before* parsing is finished and is never freed on failure (leak). |
| 4 | `dispatch` does not return 400 on malformed JSON | **Correct** | `net_server.cpp` ~641: `parse_json(req.body, jbody)`, result ignored; 136 handler uses of `jbody` then see an empty object. Only `/fs` is exempt (raw body). Compatibility: reject only when the body is non-empty and not valid JSON; keep accepting empty bodies. |
| - | "Offline tests never run the C++ code" | **Outdated** | Stage 0 added host C++ tests for JSON, hex/base64, path policy, attempt limiter. XML, AOB and ELF parsing are still embedded in daemon files (XML lives as `static` functions in `injector.cpp`). |
| - | "VFS redirects are only stored" | **Correct** | `vfs_save.cpp` stores entries; nothing outside `net_server.cpp` reads them. README already says so. |
| - | No Lua runtime, no SDK headers, `PS5Client` not packaged | **Correct** | Confirmed by search. |

## Stages

Each stage lists: deliverables, risks, and the **smallest experiment** that proves the riskiest
part before the full implementation.

### Stage 1 - Fix bugs (branch `stage-1-fixes`, approved)

Order (owner decision): **1.1 JSON 400, 1.2 FTP, 1.3 ELF, 1.4 snapshot scan, 1.5 save-backup warning.**
One commit or more per fix, each with tests. The ELF corpus runs under ASan/UBSan **(MSYS2 CLANG64, see
"Sanitizer toolchain") before any console test** of that fix. Every deploy and every live test needs the owner's explicit OK first
(owner backs up saves before).

**1.1 400 on malformed JSON.** If the body is non-empty and not valid JSON for a JSON endpoint,
return `400 E_BAD_JSON` with the parse position. `/fs` (raw body) stays exempt; empty body stays
accepted. First check that every bundled client (WebUI, bridge, `compat_check.py`) sends valid JSON.
- Tests: host test for the parser's error position; mock-suite test for 400; live: `curl -d garbage` -> 400, live suite unchanged.

**1.2 FTP integrity.**
- STOR writes to a unique `<name>.part.<random>` in the target directory, `fsync`, verifies the size
  against the `ALLO` hint when one was sent, then `rename()`s. On any error: unlink the `.part`,
  keep the old file, reply `426`/`451`/`452`/`552` as appropriate, never `226`.
- Check free space (`statvfs`) against `ALLO` before starting; reply `452` when it does not fit;
  handle `ENOSPC` during the write.
- Stale `.part.*` files older than a threshold are removed at startup and when the same directory is
  next written (never outside the write whitelist).
- `REST` > 0 resumes in place (documented exception, no `.part`).
- RETR: detect `read()` errors and `send()` errors, reply `426`.
- Extract the transfer loops into functions on plain fds. Tests use **loopback TCP sockets** (works on
  Windows/MSYS2 and Linux), not `socketpair`.
- Tests: (a) **with ALLO**, control connection kept open to read the final reply: success -> 226 and
  file complete; drop mid-upload -> non-2xx reply, old file intact, no `.part` left; (b) **without
  ALLO**: a drop is indistinguishable from EOF; test it separately and document the limit
  (a shortened file can replace the old one); (c) disk full; (d) stale `.part` cleanup.
- Console experiment: `ftplib` upload 50 MB, kill the data socket at 50 %.

**1.3 ELF validation.** New `src/elf_validate.hpp` (pure, no SDK): header, phdr table, every
`PT_LOAD` (overflow-safe, `filesz <= memsz`, inside file, inside the 16 MB cap), dynamic table,
relocation tables, symbol and string indexes (NUL-terminated), section headers. `manual_map_elf`
validates **before** allocating in the game and builds `image` only from validated ranges.
- Cleanup rule (owner decision): if anything fails **before `module_start` runs** (unresolved import,
  write error, bad entry), free the game allocation (remote `munmap`). **After `module_start` has
  run, never free it** (the plugin may have threads or hooks pointing into it).
- Tests: crafted-malformed-ELF corpus plus random mutation of a good plugin; run under **ASan +
  UBSan (CLANG64)** during this fix, before any console test. The validator tests define the ELF
  structs themselves (`elf_validate.hpp` carries its own `Elf64_*` definitions) and must not include
  `<elf.h>`, which Windows does not have. Console: hello plugin still loads, a
  corrupt copy is rejected with `E_ELF_INVALID` and the game's memory map is unchanged.

**1.4 Snapshot scan with disk spill.**
- `unknown` scans snapshot all scannable regions into a temp file under `/data/ps5_mod_env/scan/`
  (RAM use stays at a few chunk buffers). Refinements compare the file against live memory **in
  chunks**, keeping a candidate bitset or list capped separately.
- Before starting: check free space (`statvfs`) and apply a **disk cap** (default 512 MB, configurable,
  hard maximum). If the cap is reached, stop, keep what was written and report truncation.
- The file is deleted on `scan_reset`, on a new scan for another pid/type, at daemon exit, and
  **on next startup** (stale files).
- Response always carries `truncated`, `scanned_bytes`, `scannable_bytes`, `cap_bytes`,
  `candidates`. Device-memory guard and `include_device` semantics unchanged; `max_results` keeps
  working; the old 500,000 cap on exact/range scans stays as a documented separate limit unless the
  owner asks to change it.
- Risks: writing hundreds of MB to the console disk while a game runs (I/O stalls, SSD wear);
  scans of big regions have hung the daemon before (README). Defaults stay conservative.
- Experiment (needs owner OK): small title, `unknown` scan with a 64 MB cap, then 512 MB; watch
  `/perf` and the game; confirm numbers, truncation and cleanup; verify file removal after reset
  and after a daemon restart.

**1.5 Save-backup warning.** `SafetyGuard::ensure_first_write_backup` returns `true` even when the
backup failed, marks the title as backed up (so it is never retried) and its callers
(`injector.cpp` ~317, `mem_engine.cpp` ~689) ignore the result. Fix: return the real result, do not
mark failed titles as done, and return a visible `backup_warning` field in the response of the
first write / patch / injection (the write still proceeds, since `auto_save_backup` is a safety
net, not a gate; the owner can say if it must block instead).
- Tests: host-testable policy split (decision logic separate from the filesystem); live: force a
  failure (read-only target) and check the warning appears.

### Stage 2 - Real tests (branch `stage-2-tests`)

- Move XML patch parsing (`xml_*` in `injector.cpp`), AOB pattern parsing/matching, ELF validation
  and path/JSON (already done) into headers that compile on a PC; test them with ASan + UBSan.
- GitHub Actions: C++ host tests with sanitizers, Python tests, `ruff`.
- Risks: (a) ASan/UBSan do not work with the UCRT64 toolchain on this machine (missing runtime libs) but do with CLANG64; owner decision: **no push, no WSL; sanitizers run in MSYS2 CLANG64** (see "Sanitizer toolchain"); the Linux sanitizer CI job is kept in `ci.yml` for later;
  (b) refactors move code the console runs, so each move needs the live suite afterwards.
- Experiment: do one parser (XML) end to end, run the 33-patch VI-Patch XML through both the old
  and the extracted code and compare results byte for byte.

### Stage 3 - Structure (branch `stage-3-structure`)

- Split `dispatch()` into one file per area (`handlers/fs.cpp`, `mem.cpp`, `scan.cpp`, `debug.cpp`,
  `patch.cpp`, `sprx.cpp`, `console.cpp`, `vfs.cpp`, ...) behind a route table.
- Backward compatibility guard: generate a route manifest (method + path + auth rule) from the
  current code *before* the split, commit it as `tests/routes.manifest`, and assert the same
  manifest after the split plus the full live suite.
- Risk: mechanical but large; subtle behavior drift (order of checks, early returns).
- Experiment: move only `/fs` and `/logs` first, diff the manifest, run live suite.

### Stage 4 - SDK (branch `stage-4-sdk`)

- `sdk/include/ps5mod.h` with `PS5MOD_ABI_VERSION`, static lib (logging via the existing UDP
  `:9502` ingest, notifications, pad input, AOB scan, hooks), plugin build template, hello world.
- `host/ps5mod/` installable Python package (`pyproject.toml`), CLI + MCP use it; OpenAPI 3 spec
  for the REST API, generated from the route manifest and checked against the mock in tests.
- Risks (the main ones in the whole plan):
  - Plugins may only import `libkernel` symbols (NID auditor) and `mmap(PROT_EXEC)` gives
    non-executable pages (README). In-process inline hooks therefore cannot patch game `.text`
    (execute-only). Hooks in the SDK most likely have to ask the daemon (`/hook/install`) over
    localhost. That needs a plugin-to-daemon auth design (PIN must not be baked into plugins).
  - In-process AOB scan can only read readable pages.
  - Pad input from a plugin has to go through `scePad*` hooks, which depends on the hook point above.
- Experiment (before writing the library): hello-world plugin that (1) logs through UDP, (2) shows
  a notification, (3) asks the daemon for a `ret_int` hook on one known function and (4) reads pad
  state. Report which of the four work.

### Stage 5 - Patch porting, host side (branch `stage-5-port`)

- `host/ps5mod/port/`: input = old eboot dump, new eboot dump, XML patch. For each patch:
  masked signature of the old site (relocation-aware mask), string/call xrefs, function similarity
  (normalized instruction hashing), then unique-match in the new dump. Output new XML plus a
  report with confidence, evidence and "not relocated" entries. Never guess silently: below a
  threshold the patch is listed as unresolved.
- Risks: needs two real versions of the same title (owner must provide dumps; 250-550 MB each);
  false positives are worse than misses; compiler changes between versions.
- Experiment: synthetic pair (small x86-64 binary built twice with changes) with known ground
  truth for precision/recall, then one real title/two versions with 3 hand-verified patches.

### Stage 6 - Mod packages and real VFS (branch `stage-6-packages`)

- Manifest (`mod.json`): title ID, game versions, patches, plugin, files, dependencies.
  install / enable / disable / conflict detection (overlapping patch ranges, same VFS path, same
  hook) / full rollback via a journal, in REST and WebUI. Files stay inside the write whitelist.
- VFS redirects that actually redirect: needs an `open()` interception inside the game.
- Risks: the interception is the riskiest item in the plan (hook point in libkernel, which calls
  go through it: `open`, `openat`, `stat`, `fopen`->`open`, async I/O variants; threading; game
  anti-tamper; can crash the game). Rollback must always be able to restore the original state.
- Experiment: redirect one known file read for one offline game using the existing hook mechanism
  and a tiny plugin; verify with the file-access log (`/proc/files`) and by changing the content.
  If this fails, packages ship without VFS and README says so.

### Stage 7 - Research agent (branch `stage-7-agent`)

- Host-side resumable loop over virtual pad, screenshots, value/AOB scans, watchpoints, patch
  probes. State file per run, JSONL experiment log, hard step/time limits, restore on failure
  (patch rollback, pad close, freeze clear). Uses only existing endpoints; all guards stay.
- Risks: pad assignment screen, game stalls during scans, non-determinism; the agent must never
  loop on writes to memory. A model-in-the-loop part depends on an external LLM; the first version
  is a scripted deterministic runner with the same logging and limits (the LLM driver is a thin
  layer on top, only if the owner wants it).
- Experiment: one scripted task ("find the value that changes when pressing X") on a game the
  owner chooses, supervised, with kill switch.

### Stage 8 - Lua and crash diagnosis (branch `stage-8-lua`)

- Lua 5.4 runtime with hot reload and a small safe API (memory read/write via daemon guards, log,
  notify, timers, pad, hooks). No `io`/`os`/`load` from files outside the mods directory;
  instruction-count and memory limits.
- Crash mapper: from `/data/ps5_mod_env/crashes/*.json` map fault address to module (vmmap),
  symbol (profile symbols / exports), and rank the likely mod (patches/hooks/plugins whose address
  ranges or install time match). Output evidence, not a verdict.
- Risks: Lua needs libc, but plugins (SPRX) may not import libc, so the runtime must live in the
  daemon (full SDK libc) and act on the game remotely: slower, and every call crosses the process
  boundary. Decision needed from the owner at the start of the stage.
- Experiment: tiny Lua script that reads one address and logs it, hot-reloaded twice; crash
  mapping: induce a crash with a deliberately bad patch and check the report names that patch.

## Autonomous run (owner message, 2026-12-22): rules in force

Work through the stages without waiting for approval; one local branch per stage created from the
previous one; PC tests + sanitizers + PS5 ELF build must pass before moving on; **never touch the
console** (no deploy, no connection): everything that needs it is marked NOT VERIFIED ON CONSOLE and
risky features stay off by default; features that depend on an unproven console experiment get a
design + experiment only. Never: push, release, merge to main, rewrite history, delete outside the repo,
remove PIN / write whitelist / game-process lock / device-memory guard, or break the API.

## Stage 1 result (branch `stage-1-fixes`)

Done: 1.1 JSON 400, 1.2 FTP atomic uploads, 1.3 ELF validation, 1.4 disk-backed snapshot scan,
1.5 backup warning. All with host tests (also under ASan/UBSan in CLANG64); the daemon builds with the SDK.

Decisions made autonomously:
- 1.1: whitespace-only bodies count as empty. Reject only bodies that are non-empty and invalid JSON.
- 1.2: `ALLO` is a *reservation* (RFC 959): an upload **shorter** than `ALLO` is rejected (426), a longer one
  is accepted. REST resume keeps writing in place. Stale `.part.*` older than 1 h are removed when the
  directory is next written and at the first FTP connection after start (only in `/data/ps5_mod_env`,
  `/data/user/patches/xml_*`, `/data/mods`, non-recursive).
- 1.3: validator rejects non-x86-64 and big-endian ELF, symbol relocations without DT_SYMTAB/DT_STRTAB, and
  relocation targets outside the image (these were silently skipped before). Unknown relocation types are
  still ignored and counted. The game allocation is freed (remote `munmap`) on every failure before
  `module_start`; if `module_start` was called (even if it returned an error) or the call itself failed,
  it is never freed.
- 1.4: snapshot cap default 512 MB (`snapshot_cap_mb`, hard max 2 GB, 256 MB free space always reserved);
  the candidate bitmap stays in RAM (1 bit per element); at <= 500,000 survivors the scan continues as an
  in-memory list and the file is deleted. Exact/range first scans keep the 500,000 list cap but now report
  `truncated`. Old `decode_vt` in `mem_engine.cpp` is left as is (a second copy lives in the header).
- 1.5: the write still proceeds when the backup failed (safety net, not a gate); retry at most every 60 s;
  "no save files" is not a failure; copy errors are. Warning appears as `backup_warning` in the response.

NOT VERIFIED ON CONSOLE (stage 1), safest first:
1. Build + deploy + `python host/tests/test_api_contract.py --live ...` still 11 pass (new test_13 checks 400).
2. `curl -d 'garbage'` to any POST endpoint -> 400 `E_BAD_JSON`; empty body still works; WebUI tabs still work.
3. `python host/tests/ftp_integrity_live.py --host <PS5_IP> --pin <PIN> --yes` (writes only in `/data/ps5_mod_env/_ftp_test`).
4. Load a known-good plugin (hello world) and a corrupted copy: good loads, corrupt gets `E_ELF_INVALID`/`E_ELF_SIZE`.
   Then an import that does not exist: `E_UNRESOLVED_IMPORT` and the game's VM map shows no leftover RWX region.
5. `python host/tests/scan_snapshot_live.py --host <PS5_IP> --pin <PIN> --cap-mb 64 --yes` on a small title
   (back up saves first). Then 512 MB. Watch `/perf` and the game; check `/data/ps5_mod_env/scan/` is empty after reset and after a daemon restart.
6. Backup warning: with a game running, first write after making the backup fail (e.g. fill the disk or
   remove write permission) returns `backup_warning`.

## Stage 2 result (branch `stage-2-tests`)

Done: `src/patch_parse.hpp` (AOB parse/match, XML helpers, `xml_split_blocks`) moved verbatim out of
`injector.cpp`/`mem_engine.cpp`; `tests/cpp/test_patch_parse.cpp` (56 checks + truncation/mutation fuzz);
all host tests (`tests/cpp/*`) run under ASan+UBSan via `python tests/run_sanitized.py` (MSYS2 CLANG64) and
normally via `python tests/run_all.py`; CI runs both (never executed: no push). ELF + path + JSON + FTP policy +
scan snapshot + attempt limiter + backup policy were already extracted in stages 0-1.
Decisions: the old-vs-new byte-for-byte XML comparison was dropped because the code was moved verbatim and the
old copy no longer exists next to the new one; the 33-patch VI-Patch file is not in the repo (no real data).
NOT VERIFIED ON CONSOLE: load an XML patch (`POST /patch/load_xml`) on a title and confirm the same patches
are listed/applied as before (`GET /patch/xml_list`), and an AOB scan (`POST /scan/aob`) still finds a known pattern.

## Stage 3 result (branch `stage-3-structure`)

Done: `dispatch()` split into `src/handlers/*.cpp` behind `handle_<area>(req, jbody, resp)` functions called in the
original order; shared helpers in `handlers/util.cpp`; Makefile/CMake updated (objects in `build/obj/handlers/`);
`tests/routes.manifest` generated *before* the split and identical after; `tests/test_routes_manifest.py` guards
manifest vs sources vs README. The SDK build is clean (no warnings).
Decision: pure move, no behaviour change, no cleanup of the handlers' internals (that would not be verifiable here).
NOT VERIFIED ON CONSOLE: the full live suite (`python host/tests/test_api_contract.py --live ...`), the WebUI tabs, and
one request per area (e.g. `/ai/snapshot`, `/fs`, `/proc/list`, `/mem/read`, `/scan/value`, `/hook/list`, `/debug/regs`,
`/watchpoint/set`, `/exec/call`, `/sprx/list`, `/patch/list`, `/save/list`, `/perf`, `/selftest/run`).

## Stage 4 result (branch `stage-4-sdk`)

Done:
- `sdk/`: versioned C ABI (`ps5mod.h`, version 0.1 EXPERIMENTAL: exact-match compatibility only), static library `libps5mod.a`, `hello` example, `probe` experiment plugin,
  Makefile for the PS5 payload SDK. Builds clean; both `.sprx` pass the host NID auditor
  (imports: `open close read write mkdir sceKernelSendNotificationRequest`).
- Pure logic (log line, log path, pattern parse/search, pad file parse) in `sdk/src/ps5mod_core.h`, tested on PC with
  65 checks (`tests/cpp/test_sdk_core.cpp`), also under ASan/UBSan.
- `host/ps5mod/` Python package (`PS5Client`, `verify_sprx`, `convert_screenshot`); `ps5_ai_bridge.py` re-exports them,
  so the CLI, MCP server and existing tests are unchanged. `pyproject.toml` can build it.
- `docs/openapi.json` generated from the daemon sources (`tests/gen_openapi.py`), drift-checked by `tests/test_openapi.py`.
- `docs/SDK_DESIGN.md`: constraints, daemon-mediated hook design and authentication model, console probe experiment.
Decisions:
- Hooks are **design only**: `ps5mod_hook_*` return `PS5MOD_E_UNSUPPORTED`, `PS5MOD_CAP_HOOKS` is never set. Owner decision 4
  asked for the auth design before stage-4 code; the autonomous-run rule replaced stopping, so the design is written
  (docs/SDK_DESIGN.md) and no hook code exists. Please review it before stage 4 gets a daemon part.
- No allocation / printf in the plugin library (libkernel-only imports), one log file at a time.
- OpenAPI lists the fields a handler reads inside its own route block (not the pid helper); no invented descriptions.
NOT VERIFIED ON CONSOLE: file log from inside a game, notification from a plugin, virtual-pad file read, whether the
`.sprx` loads at all. Console test: run `sdk/experiments/probe` as described in `docs/SDK_DESIGN.md`.

## Stage 5 result (branch `stage-5-port`)

Done: `host/ps5mod/port/` (`python -m ps5mod.port OLD NEW PATCH.xml --new-app-ver V -o OUT.xml --report R.json`).
- Evidence ladder per patch line: masked signature (rel32 and RIP-relative disp32 wildcarded) grown from the patch bytes to
  +-96 bytes while it stays unique at the same place; string cross-reference vote (LEA to a printable string near the site);
  anchor vote (distinct fixed byte runs). Confidence is stated per line with the evidence list.
- Statuses: `relocated` (>= 0.8, written to the XML), `candidate` (below the threshold, review by hand, NOT written),
  `unresolved` (with reason: ambiguous copies, no evidence, conflicting evidence, bad line).
- Safety: a block with every line relocated gets the new `AppVer`; a block with any line not ported keeps the OLD `AppVer`
  (the daemon will not apply it to the new version) and the failed lines stay as comments. `mask`/`mask_jump32` lines are
  only checked (must match exactly once in the new image), never rewritten. Low-information windows (all NOP / zero padding)
  are never accepted.
- Synthetic ground truth (`host/tests/synth_image.py`, no real game data): on 3 seeds x 240 unchanged sites,
  relocated 210-223, **wrong 0**, candidate 6-24, unresolved 3-9; edited instructions are never relocated; identical
  copies are reported ambiguous. Speed: 0.06 s per site on a 40 MB image (anchor search), the string index is built lazily.
Decisions: no disassembler dependency (linear heuristic mask; a desync can only loosen a signature, and the patch bytes are
always compared exactly); function-similarity hashing was replaced by the anchor vote because it needs no instruction
decoder; call-xref evidence was not built (needs a reliable decoder). Dumps are assumed to start at the image base
(what `DUMP_EBOOT` returns); `--old-base/--new-base` cover other layouts.
NOT VERIFIED ON REAL DATA: no real old/new title dumps were available (owner has not provided any). Needed from the owner:
two versions of one title (dump each with `DUMP_EBOOT` or from the game files), plus 3 patches whose new addresses are known
from a published patch for the new version; then run the CLI and compare. Console part: none for the tool itself
(host only); applying a ported XML to the game is the usual `/patch/xml` flow and is NOT VERIFIED.

## Stage 6 result (branch `stage-6-packages`)

Done:
- `src/mod_package.hpp` (pure logic): manifest schema 1 with strict validation, write-whitelist check of every destination
  (plus never inside `/data/ps5_mod_env` or `/data/mods`), dependency and game-version checks, conflict detection (same
  destination, overlapping patch bytes with different values for the same title+AppVer, same VFS path), write-ahead journal,
  install/disable/recover with full rollback.
- `src/handlers/mods.cpp`: `GET /mods/list`, `GET /mods/journal`, `POST /mods/validate|enable|disable|recover`; the real
  file layer (atomic copy via `.part.<hex>` + fsync + rename); one operation at a time (mutex); interrupted installs are
  repaired at daemon start. WebUI "Mod packages" card. README, routes manifest and OpenAPI updated; `docs/MOD_PACKAGES.md`.
- Tests: `tests/cpp/test_mod_package.cpp` (2,097 checks, also under ASan/UBSan): validators, manifest errors, 4,000-iteration
  manifest fuzz, install/disable cycle, conflicts, dependencies, a failure injected at EVERY file operation (file system must
  equal the original), a crash at every step followed by recover, a crash during recovery, and double faults. The sweep found
  and fixed two real bugs (an orphan backup when a backup removal failed; a backup deleted before "restored" was persisted).
- VFS redirects: design + experiment only (`docs/VFS_EXPERIMENT.md`); nothing intercepts `open()`.
Decisions: enable/disable are the only states (enable = install through the journal, disable = full rollback); plugins are
never injected automatically and `vfs` entries are recorded only (both off by construction); `enable` needs `app_ver` to check
game versions (WebUI sends the running game's); unknown version only warns.
NOT VERIFIED ON CONSOLE: every `/mods/*` call, the POSIX file layer (copy/rename/fsync/list), start-up recovery, the WebUI card,
reading `/data/mods` after an FTP upload. Console tests: (1) `GET /mods/list` with an empty `/data/mods`; (2) upload a
tiny package that writes one file under `/data/mods_test_dest/`, `POST /mods/validate`, `enable`, check the file, `disable`, check
it is gone; (3) same with a pre-existing destination file (original must come back byte for byte); (4) kill the daemon
(or reboot) in the middle of enabling a package with a large file, restart, check `GET /mods/list` shows it not installed and
the original is intact.

## Stage 7 result (branch `stage-7-agent`)

Done: `host/ps5mod/agent/` scripted runner (`python -m ps5mod.agent`), `docs/AGENT.md`. Ops over existing endpoints only
(pad, screenshot, scan, scan_aob, read, watch, patch_probe, expect, wait, note); hard limits for steps, seconds and writes
(writes default 0 and need both `allow_writes` in the task and `--max-writes`); kill file; atomic `state.json` + `log.jsonl`;
cleanup on every exit path; resume from a restart point; an interrupted write step is never retried. 17 tests with a fake
client (`host/tests/test_agent.py`): endpoint sequence, early stop, limits, kill, failure, exception, cleanup failure,
resume, write budget persistence.
Decisions: no LLM driver (the plan said only if the owner wants it); no `mem/write` op at all (only `patch_probe`, which
reverts by itself and is rolled back at the end); freezes are not offered, so there is nothing to "clear" for them.
NOT VERIFIED ON CONSOLE: everything. Console test: the supervised experiment in `docs/AGENT.md` (read-only task, kill file ready).

## Stage 8 result (branch `stage-8-lua`)

Done:
- Crash diagnosis (`host/ps5mod/crash/`, `python -m ps5mod.crash crash.json --context ctx.json --symbols profile.json`):
  maps the daemon's crash report (fault rip/rva) to the module (vmmap), module offset, nearest symbol, region kind (anonymous
  executable memory = trampoline/cave/plugin), and a ranked list of suspects (plugin mapping, hook trampoline/target, active
  patch, enabled mod patch ranges, kernel-log mentions), each with its evidence. Output says "evidence only, not a diagnosis".
  `collect_context(client)` reads the context with GET requests while the game is still up. 10 tests on synthetic crash files.
- Lua: design and experiment only (`docs/LUA_DESIGN.md`). Runtime must live in the daemon; owner decision recorded as the
  recommended default (daemon-side, small API, instruction and memory limits); no Lua source vendored, nothing built.
Decisions: scores are heuristics, not probabilities (documented in the module); mods are matched through their journal ranges
(stage 6), because patch names in `/patch/list` do not say which mod installed them; install time is not used (journals carry
no timestamp).
NOT VERIFIED ON CONSOLE: collect_context against a live daemon, and a real crash report (the format was read from
`console_io.cpp`, not captured). Console test: with a deliberately bad patch (owner chosen, offline game, save backed up),
run `collect_context` first, let the game crash, then diagnose the newest `/data/ps5_mod_env/crashes/*.json`: the bad patch should
be the top suspect. Lua experiment: only after the owner approves vendoring Lua.

## Owner decisions (2026-12-22)

1. Stage 0 committed on `stage-0-foundation`, no push.
2. No push. WSL/Ubuntu is **not** to be installed; sanitizers run in MSYS2 CLANG64 (PC tests only,
   the PS5 build and its toolchain are not touched). Proof required first: done, see Log.
3. Firmware and test games were left blank by the owner: **unknown, ask before relying on them**.
   Ask before **every** deploy or live test; the owner backs up saves first.
4. Daemon-mediated hooks are an accepted direction. **The plugin-to-daemon auth design must be
   brought to the owner for approval before any stage 4 code.**
5. Only stages 0 and 1 are approved. Stop after each and wait for the owner's report.
6. No private IP or PIN may appear in any committed file (use `<PS5_IP>`, never the PIN).

## Sanitizer toolchain (MSYS2 CLANG64, PC tests only)

Installed 2026-12-22: `mingw-w64-clang-x86_64-clang` + `mingw-w64-clang-x86_64-compiler-rt`
(clang 23.1.8) in `C:\msys64\clang64`. The PS5 build still uses `/opt/ps5-payload-sdk` from the
MSYS2 shell and is unaffected.

Build/run (from a CLANG64 shell, or `MSYSTEM=CLANG64 C:\msys64\usr\bin\bash.exe -lc "..."`):

```bash
clang++ -std=c++17 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
        -fno-sanitize-recover=all -fno-omit-frame-pointer -Isrc tests/cpp/test_common.cpp -o build/san/t.exe && build/san/t.exe
```

Install notes (what happened here): the default MSYS2 mirrors redirected to hosts that did not resolve
and `pacman`'s own downloader ran at ~70 KB/s. Worked: a temporary `pacman.conf` (outside the repo)
with `Server = https://mirrors.dotsrc.org/msys2/mingw/clang64/` and
`XferCommand = /usr/bin/curl -L -C - -f --retry 3 -o %o %u`, used via `pacman --config <file> -S --needed ...`.
Note: that run also executed `pacman -Sy` against the clang64 and msys databases only.

## ## Suggestions (not in scope, not planned)

- Show the PIN notification first and repeat it (it was misread once); persistent notification-center
  entry needs an undocumented API, experiment only with approval.
- Split `ps5_ai_bridge.py` (1.5k lines) into modules, which stage 4 partly does anyway.
- TLS or an HMAC challenge for the HTTP/bin/FTP channels (traffic is plaintext today).

## Log

- 2026-12-22: PLAN.md written after reading `src/`, `host/`, `companion/`, README.
- 2026-12-22: owner approved stages 0 and 1; stage 0 committed on `stage-0-foundation` (local only).
  Stopped for the owner's stage 0 report.
- 2026-12-22: owner rejected WSL; installed MSYS2 CLANG64 clang + compiler-rt. **Proof passed**: a
  deliberate heap overflow is reported by ASan (`heap-buffer-overflow`, WRITE of size 4, 0 bytes after a
  16-byte region, with allocation stack) and a signed overflow by UBSan; the 3 existing host C++ test
  programs (129 checks) run clean under ASan+UBSan. Linux sanitizer job added to `ci.yml` (never run).
- 2026-12-22: owner mentioned a new console address in chat; it is intentionally not recorded here.
  Every deploy/live test still needs explicit OK.

## Ordered console checklist (safest first) - end of the autonomous run

Every item needs the owner's approval before it runs. Back up saves first; use an offline game.
1. Deploy the current ELF and run the live contract suite (stage 3 split, stage 1.1 JSON 400):
   `python host/ps5_ai_bridge.py --host <PS5_IP> send-payload dist/ps5_mod_env.elf --port 9021`, read the PIN on the console screen, then
   `python host/tests/test_api_contract.py --live --host <PS5_IP> --api-key <PIN>`
2. Right after test 1 (needs a game running): `python host/tests/compat_check.py --host <PS5_IP> --api-key <PIN> --json compat.json`
   (non-destructive; edits only touch a private trampoline page the daemon allocates).
3. `GET /mods/list` with an empty `/data/mods`; then a tiny package writing one file under `/data/` and a `validate`/`enable`/`disable` round trip (stage 6).
4. FTP: `host/tests/ftp_integrity_live.py --yes` (stage 1.2).
5. Pre-existing-file mod install: the original must come back byte for byte on `disable` (stage 6).
6. Save backup warning path: write to a title with no save data, then the low-disk case if practical (stage 1.5).
7. Scan snapshot: `host/tests/scan_snapshot_live.py` on a small game (stage 1.4, includes the refinement range guard).
8. Plugin loading with a corrupt ELF (rejected before mapping) and `sdk/build/hello.sprx` (stage 1.3 + 4).
9. `sdk/experiments/probe` inside a small offline game: file log, notification, pad file, pattern search (stage 4).
10. Supervised read-only research run, kill file ready (stage 7, `docs/AGENT.md`).
11. Interrupt a mod install and a mod disable on purpose (kill the daemon mid-copy of a large file) and check recovery at restart (stage 6).
12. Crash mapper with a deliberately bad patch in an offline game (stage 8).
13. Patch porting on a real old/new dump pair with 3 hand-verified patches (stage 5; host only, needs dumps).

Owner decisions (2026-12-22, after review):
- **Lua is postponed.** No Lua source is vendored and nothing is built until the owner reopens it (`docs/LUA_DESIGN.md`).
- **The VFS `open()` experiment waits until console tests 1-9 above pass** (`docs/VFS_EXPERIMENT.md`).
- Plugin-to-daemon hooks: built 2026-12-23 (opt-in), see the section at the end.
- The SDK is version 0.1 (experimental).

## Console session attempt (2026-12-22, owner-approved, run by the assistant)

Result: **stopped before any test; nothing was deployed or changed on the console.**
- Rollback ELF prepared: the v1.1.0 release was rebuilt from its tag (870,368 bytes, identical in size to `main`) and saved
  outside the repository for rollback.
- The console answered ping and `elfldr` (:9021) was open, but the daemon was NOT running (ports 9500, 9501 and 1337 refused). The
  approved order needs a running daemon to back up the Stormboy saves BEFORE deploying new code, so the session stopped at the
  precondition. No payload was sent, no retry, no reboot.
- To continue the owner must either start a daemon (any release) or approve deploying the current ELF without the prior backup.

## Symlink-aware write whitelist (PC only, not deployed)

`SafetyGuard::is_write_path_allowed` (used by PUT/POST/DELETE `/fs`, every FTP write command, VFS targets) now also resolves the path
(deepest existing ancestor via `realpath`) and requires the result to stay under a whitelisted root and out of system partitions.
Roots are resolved the same way, so a console where `/data` is itself a link keeps working. Tested with a fake resolver
(`tests/cpp/test_path_policy.cpp`). **NOT VERIFIED ON CONSOLE**: it depends on `realpath` behaviour of the real `/data` and `/mnt/usb0`; if
`/data` resolved somewhere unexpected every write would be refused, so test a plain `PUT /fs` into `/data` first after deploying. A symlink
leaf that points outside can no longer be deleted through the API (stricter than before).

## Console session, second attempt (owner approved deploying without a prior backup) - STOPPED

- Deployed the current ELF once; `/health` answered (version string 1.1.0, ports 9500/9501/1337). PIN accepted on the first authenticated call.
- `POST /save/backup` for CUSA14233 succeeded (backup dir under `/data/ps5_mod_env/backups/CUSA14233/<ts>`; `/save/list` also shows
  PPSA03671, PPSA23226, PPSA38500).
- Downloading that backup over FTP (login with the PIN as password; one extra anonymous login probe was rejected as a wrong PIN) failed on
  the first file (`sdimg_sce_sdmemory`, 0 bytes received): the control connection hit EOF, and afterwards ports 9500, 9501 and 1337 refused
  connections while ping and `elfldr` (:9021) still answered. The daemon is gone (crash or exit); the console itself is up.
- Per the session rules everything stopped there: tests 1-4 were NOT run, no retry, no redeploy, no reboot, Stormboy not launched.
- Open questions for the next session: did the daemon die because of the FTP RETR of a large save image (new `send_stream` path, stage 1.2),
  or because of the backup copy itself? The daemon log (klog / `/data/ps5_mod_env` logs) was not collected because the daemon is down.

## Console session, third attempt (owner approved a redo; save backups were not needed) - PASSED

Firmware `fw_version` 0x13600007 (as reported by `GET /perf`). Stormboy (CUSA14233, pid 119) was launched through `/console/launch` and was
still running after every test below.

1. `test_api_contract.py --live`: 14 tests, OK (2 skipped: the destructive and the mock-only ones). One deliberate wrong-PIN call was rejected.
2. `compat_check.py`: 19 PASS + dump-eboot SKIP = full pass.
3. `/mods/*`: list, validate, enable (file written, journal `enabled`), disable (file gone), list again - PASS. Test files stay in `/data/mods/ztest/`.
4. `ftp_integrity_live.py --yes`: first two runs (ELF with the stage-1 FTP rewrite) killed the whole daemon at the first data connection
   (`STOR` of an 11-byte file; earlier a `RETR`): the control connection hit EOF and ports 9500/9501/1337 closed while the console stayed up.
   Cause found by reading the diff: the rewritten transfer loops put a 32 KB array on the stack of a client thread started with the
   platform-default stack size, stacked on top of `handle_client`'s own 32 KB array. **This is a hypothesis that the fix confirmed, not a proven
   root cause** (no crash dump). Fix (commit `0587fd2`): heap buffers in `store_atomic` / `send_stream` / the REST path, and an explicit 1 MB
   FTP client-thread stack; host test `test_stack_use` fails without it. With the fixed ELF all checks passed (complete upload 226, reset and
   early close leave the old file intact, no `.part` left). The only WARN lines in the daemon log are the two expected aborted-upload messages.
- Screenshot clean-up (`ba73323`) is NOT VERIFIED ON CONSOLE: the deployed ELF contains it, but no `/capture` call was made.
- HTTP 1-3 tests ran on the ELF of the first deploy; the final ELF (fixed FTP) was deployed afterwards and only test 4 and `/health`,
  `/proc/active`, `/perf`, `/logs` were run on it.

### Console session, continued (owner: "run everything yourself") - PASSED

Deployed the ELF containing `ba73323`, `0587fd2` and `e7086b4` (1,067,128 bytes); Stormboy still running (pid 119).
- Checklist item 5 (mod over a pre-existing file): original 22 bytes with NUL and 0xFF; `enable` replaced it; `disable` restored it **byte for byte** (`cmp` identical). PASS.
- Screenshot clean-up: with the virtual pad open, `GET /capture?trigger=1` produced a fresh screenshot (`fresh:true`) and the screenshot folder was empty
  afterwards (image, `.meta` and `.dat` all gone). The `.meta`/`.dat` pair of an earlier capture (made with the previous ELF) is still in
  its folder; it is outside the write whitelist so it was left alone. PASS.
- Not run (not approved): items 6-9, 11-13 (snapshot scan, plugins, crash tests).
- Test files left on the console: `/data/mods/ztest`, `/data/mods/ztest5`, `/data/ztest_mod`, `/data/ztest5_mod` (all mods disabled).

### Console session, item 7 (snapshot scan, cap 64 MB on Stormboy) - STOPPED, FAILED

- First `unknown` scan: OK (engine `snapshot`, scanned 67,092,480 of 145,358,848 scannable bytes, truncated=true, 16,773,120 cached candidates, cap respected).
- The following `unchanged` refinement returned no usable answer; the test then also reported `snapshot.bin` (67 MB) still present after `/scan/reset`.
- Afterwards `/health`, ports 9500/9501/1337/9021 and ping answered, but every authenticated call (e.g. `GET /proc/active`) timed out after 20 s, also 90 s
  later: the daemon looks stuck inside the refinement (holding the scan or process lock). State of the game is unknown (it could not be queried).
- Per the session rules: no retry, no redeploy, no reboot. Items 6, 8, 9 were not run. Item 6 (backup-warning path) cannot be forced without breaking the disk.
- Open: why a chunked refinement over 16.7 M candidates blocks (candidate causes: a blocking kernel read in `read_mem` on an unreadable chunk, or lock held
  while reading; not yet reproduced on PC). The snapshot file under `/data/ps5_mod_env/scan/` stays until the next reset or daemon start.

### Console session, item 7 repeated after a console restart - PASSED

Console restarted by the owner, daemon redeployed (same ELF, 1,067,128 bytes), Stormboy launched through `/console/launch`.
`scan_snapshot_live.py --cap-mb 64 --yes`: first scan snapshot engine, 67,076,096 of 145,358,848 bytes scanned, truncated, 16,769,024 candidates;
`unchanged` refinement 16,765,276 (not larger); `snapshot.bin` gone after `/scan/reset`; ALL PASS; daemon and game still up afterwards.
The earlier failed run (refinement without an answer, daemon unresponsive) was NOT reproduced and its cause is unknown; do not treat the
refinement as proven for larger caps (512 MB not tried).
Still not run: items 6 (cannot be forced safely), 8, 9, 11-13.

### Console session, item 8 (plugin loading) - corrupt ELFs PASSED, hello.sprx FAILED at module_start

- Corrupt copies of `hello.sprx` (`e_phoff` far outside the file; file cut in half) sent with `manual_map:true`: both rejected with `E_ELF_INVALID`
  ("Program header table is outside the file" / "K_PT_LOAD data is outside the file"); the game's VMA count was 346 before and after. PASS.
- `hello.sprx` (manual map): the image was mapped and `module_start` ran but returned -2 -> `E_MODULE_START`; VMA count 346 -> 347 (by design the
  mapping is not freed after `module_start` has run). `/sprx/list` is empty, game and daemon still up.
- Cause (from the SDK source, NOT proven on the console): `ps5mod_log_open` returned an error. `/data/ps5_mod_env/plugin_logs/` does not exist after
  the run, so the `mkdir`/`open` made from inside the game process did not succeed. Likely the game's sandbox; to be tested by creating the directory
  from the daemon and checking whether the game process may write to it. Until then the SDK file log must be treated as NOT WORKING in a game.
- Side observation: the first write to the game triggered the automatic save backup (`/data/ps5_mod_env/backups/CUSA14233/<ts>`) and no `backup_warning` was returned.
- Session stopped at the first failure; item 9 (probe) not run, and no retry.

### Console session, item 8 repeated with `plugin_logs` created by the daemon - PASSED

The daemon now creates `/data/ps5_mod_env/plugin_logs` (mode 0777) at start. After redeploying, `hello.sprx` (manual map) loaded
(`healthy_500ms`, later `HEALTHY` at +3000 ms, listed by `/sprx/list`), and its log `/data/ps5_mod_env/plugin_logs/hello.log` was written from
inside the game process: `hello plugin started`, `abi=0x1`, `caps=0xf`, `aob_result=0` with `aob_offset=2` (the `BE EF ?? 22` pattern found at the right
offset), and `hook_result(expect -3)=0xfffffffffffffffd` (the in-process hook is refused as designed). So the earlier failure was only the missing
directory: the game process may write files into a directory the daemon creates, but it could not create it. Whether the on-screen notification
appeared was not observed. The plugin is still loaded in the running game (never unloaded). Item 9 (`probe`) not run.

### Console session, item 9 (`sdk/experiments/probe` inside Stormboy) - PASSED

Virtual pad opened and a neutral state (no buttons) injected so the state file exists; `probe.sprx` manual-mapped (`healthy_500ms`, `HEALTHY` listed
with hello). `probe.log`: `1 file log` PASS, `2 notification` PASS (the call returned OK; whether it was visible on screen was not observed),
`3 virtual pad file` PASS (`pad.buttons=0`), `4 pattern search` PASS, `abi=0x1`, `caps=0xf`, `probe finished`. Game and daemon still up; pad closed.
Both plugins stay loaded until the game is closed.

Status of the console checklist: 1-5, 7, 8, 9 PASSED. Item 6 (backup-warning failure path) was not forced (only the success path was seen:
an automatic backup was made on the first write, no warning). Items 11-13 not run. Because item 6 is open, the gate for the VFS experiment
("tests 1-9 pass") is met except for that one; the owner decides whether to treat it as met.

### Console session, item 6 (backup-warning failure path) - PASSED

Method: new optional config key `backup_root` (only paths inside `/data/ps5_mod_env/` are accepted, commit `5c5c447`), pointed below a regular file,
so the copy fails without touching real data or the disk. `config.json` was backed up before the edit and restored byte for byte afterwards;
the blocker file was deleted; the daemon was redeployed with the normal config.
- First write (`POST /mem/write` into the daemon's private cave): HTTP ok, plus `backup_warning`: "The automatic save backup for CUSA14233 FAILED
  (4 save file(s) could not be copied ...; 0 were copied). The change went ahead without a backup; back up your saves manually."; log line WARN in `safety`.
- Second write: warning "failed earlier ... retrying in 60 s. This change is NOT covered by a fresh backup." (the failed title is not marked as done).
- The real backups folder of CUSA14233 stayed at 14 entries during the test; with the normal config the next first write created a normal backup (15), no warning.
- `exec/alloc_cave` alone does not trigger a backup (it is not a write to game memory).
Checklist status: 1-9 all PASSED on the console; 11-13 not run. The VFS-experiment gate ("tests 1-9 pass") is met.

### VFS experiment, steps 3-4 (counter-only hook on libkernel `open`) - INSTALL SAFE, NO CALLS SEEN (inconclusive)

Owner approved running it on Stormboy. Findings:
- `open` resolved with `POST /proc/dlsym` (libkernel.sprx). Its first 20 bytes are `push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0xd8`.
  **The daemon's `detour` hook copies 14 bytes into its trampoline, which cuts the `sub rsp` instruction in half**: jumping back to `open+14` would
  crash the game. So a hook on `open` must not use the daemon trampoline; the experiment used its own detour in a private RWX cave: save rax, `lock inc` a counter
  in the same cave, restore rax, run the 20 original bytes whole, jump to `open+20`.
  (Generic fix to consider: make `install_hook` refuse or relocate when the stolen bytes end mid-instruction; not done.)
- Installed through `/hook/install` (mode detour): the game ran about 5.5 minutes with the hook in place (state RUN/SLEEP, no crash or hang); the counter stayed at 0
  the whole time and `/proc/files` showed only the game's `global-metadata.dat`. Removed with `/hook/remove`; the 20 bytes read back identical to the original.
- Conclusion: installing a correctly built hook on libkernel `open` is survivable, but nothing shows the game calls THIS `open` while idle in a menu, so step 4's
  pass criterion (counter increases) is NOT met and step 5 (redirect) was not attempted. Needs the owner to make the game load data (enter a level) with the hook
  installed, or a different entry point (`openat`, `fopen`, `sceKernelOpen`) may be what the game uses.

### VFS experiment, step 4 repeated while the owner loaded data in the game - PASSED (counter only)

Same counter-only detour (own cave, 20 original bytes executed whole, jump to `open+20`), installed again; the owner loaded data in Stormboy.
The counter went 0 -> 12 (15 s) -> 24 (70 s) -> 30 (95 s) and the game kept running; the hook was removed by hand at the owner's request and the 20 bytes read
back identical. So the game does call libkernel `open` while loading, and a correctly built hook on it is survivable. Step 5 (replacing the path pointer) was
NOT attempted; next gate: the owner's decision. The generic `install_hook` flaw (14 stolen bytes may cut an instruction) is still open.

### `install_hook` instruction-boundary fix (`682605b`) - VERIFIED ON CONSOLE

New `src/x86_prologue.hpp` (small x86-64 length decoder, unit-tested incl. the real libkernel `open` prologue): the trampoline now displaces whole
instructions and jumps back to `va + displaced`; RIP-relative operands and relative jumps/calls in the displaced bytes are refused (`E_HOOK_UNSAFE_PROLOGUE`);
unknown instructions keep the old 14-byte behaviour with a WARN in the daemon log.
Console check on Stormboy (libkernel `open`): the daemon's trampoline held the 20 original bytes + `jmp open+20` (byte-exact), and with the detour
forwarding into that trampoline, 12 real `open` calls ran through it while the owner loaded data; the old manual path got 0 hits; game and daemon stayed up;
the hook was removed and the original 20 bytes were back. This was a counter-only hook; the path-swap step of the VFS experiment (step 5) is still not run.

### VFS experiment, step 5 (path swap inside libkernel `open`) - FIRED ONCE, GAME STAYED UP (partly proven)

Recorded paths first (recorder detour, no behaviour change): while loading, the game called `open` with `/app0/Media/level2.resG` and `/app0/Media/sharedassets2.resource`.
Redirect run: a detour in a private cave compares the path argument (rdi) with `/app0/Media/sharedassets2.resource` and, on equality, replaces rdi with
`/data/ps5_mod_env/_vfs_test/sharedassets2.resource` (a byte-identical copy of the patch0 file, 4,603,808 bytes, `cmp` verified on the console), runs the 20 displaced
bytes whole and continues in `open`. First run (owner not loading anything): 0 hits. Second run, owner restarted the level: **1 redirected open** at about 75 s;
the game kept running; the hook was removed and the 20 original bytes were back.
NOT proven: that the game read the copy (a mapped/kept-open file would show in `/proc/files`; it did not), and that a CHANGED file is read (the copy was identical on purpose,
so a wrong guess about patch0 vs base could not be tested safely). What is proven: a hook that swaps the path pointer inside the game's `open` is survivable on this title.
Test copy on the console deleted; the PC copy of the game file stays in the owner's backup folder outside the repo. The VFS feature is NOT built or enabled; `/vfs/*` remains "recorded only".

### Console session, item 11 (crash recovery of a mod install) - PASSED in the deterministic form

Killing the daemon at the exact moment of a copy cannot be timed reliably from outside, so the crash was reproduced from its on-disk result: a mod (`ztest11`) was enabled over
an existing file, then its journal was edited back to state `installing` (the file stays replaced, the journal says the install was interrupted), and the daemon was redeployed.
At start `mods_recover_at_start` logged `recover: recovered`; the original file content was back byte for byte, the journal was gone and `/mods/list` showed `not_installed`.
Not covered: a real kill in the middle of a large copy (the PC fault-injection tests cover every step), and the disable-interruption (`rolling_back`) case on the console.
Test mods (`ztest`, `ztest5`, `ztest11`) and their files were deleted from the console afterwards.
Item 12 (a deliberately bad patch that crashes the game) was NOT run: it needs an explicit go. Item 13 needs two real dumps.

### Console session, item 12 (bad hook crashes the game; crash mapper) - RAN, FOUND A LIMIT

A deliberately bad hook (`bad_hook_test12` on libkernel `open`, its trampoline page holding `ud2`) was armed; on the next `open` Stormboy died with SIGILL.
The daemon survived and wrote `/data/ps5_mod_env/crashes/crash_<ts>_CUSA14233.json`.
Finding: on this firmware the kernel log tail only says `# signal: 4 (SIGILL)`; the report has **no fault address and no registers** (`fault_rip` 0x0), so the mapper
could not point at the hook by address (the test goal "the report names that hook" was NOT met by address evidence).
Change (this commit): when the report has no address, `diagnose` now returns the signal and lists everything that was active (hooks, patches, plugins, enabled mods) at
confidence 0.20 with the evidence "co-occurrence only, not evidence of cause"; with an address nothing changes. Replaying the real crash file with the context taken
before the crash now yields exactly one suspect, `hook 1 bad_hook_test12` (0.20). Unit tests added. To get real address evidence the daemon would have to catch the signal
while the process still exists (ptrace/exception handler); not done.
After the crash the game is not running; the hook entry of the dead process stays in the daemon's list (harmless).

### Open items re-checked (2026-12-22, after the report)

- Interrupted `disable` (state `rolling_back`, first file already restored, second still replaced): after a daemon restart `recover: recovered`, both files back to their
  originals, journal gone, `not_installed`. PASS on the console (deterministic form, like item 11). Test files deleted afterwards, including `_plugin_test`.
- Still open, each needing a decision: scan with a 512 MB cap (writes 512 MB to the console disk); a VFS redirect to a CHANGED file (game reads different content);
  a fault address in crash reports (the daemon must catch the signal while the process exists); an interruption in the middle of a real large copy; the cause of the first
  snapshot-refinement stall (not reproduced); patch porting on a real dump pair (needs two dumps).

## Final state at v1.1.1 (2026-12-22)

Released: tag `v1.1.1`, ELF 1,067,144 bytes, `main` pushed. Console checklist: items 1-12 ran (item 10, the supervised research run, was never run).
The older per-session sections above are history; where they differ, the later one is right.

Still to verify on a console (same list as the README):
1. Snapshot scan with the default 512 MB cap (only 64 MB was run; the single early stall of the refinement step did not repeat and has no known cause).
2. A VFS redirect to a CHANGED file and whether the game reads it (which version does the game use, `patch0` or base?). Today only a path swap on `open` was shown to be survivable.
3. A fault address in crash reports: the daemon would have to catch the signal while the process exists (ptrace/handler). Firmware 13.60 logs only the signal.
4. A daemon killed in the middle of a real, large mod copy (only the on-disk states of an interrupted install and disable were recovered).
5. Patch porting on a real pair of dumps of two versions of one title (host only).
6. Whether a plugin's on-screen notification is visible (the call returns OK).
7. Installing a PS5 (PPSA) PKG; the supervised research run (checklist item 10).
Not planned (owner decisions): Lua runtime (postponed), (plugin hooks and VFS were later built as opt-in features, see the sections below).
Known leftovers on the console: `.meta`/`.dat` of one old screenshot (outside the write whitelist).

## Part 1: stable v1.1.1 (replaces the first beta) (branch `fix-1.1.2`, 2026-12-23) - PC work done, console tests pending

No new features. Done on the PC (tests, ASan/UBSan, ruff all green):
1. Snapshot scan: default cap 64 MB; time limit (`time_limit_s`, default 60 s, max 600 s); cancel through `/scan/reset`; progress in the log every 5 s; a
   second scan is refused (409) instead of waiting; status reads never take the scan lock. Slow and blocked reads are reproduced in host tests with fake readers
   (`tests/cpp/test_scan_snapshot.cpp`): cancel and status return within 200 ms while a read is blocked, the scan stops once the read returns.
   **Honest limit:** a kernel read (`mdbg_copyout`, under the global `KMemLock`) that blocks forever cannot be interrupted from user space. Limit and cancel act
   between chunks. While such a read blocks, every other kernel memory access queues behind the lock. The early console stall was not reproduced and its cause is unknown;
   it is not shown that it was a blocked read.
2. Threads: `create_thread()` with an explicit stack (4 MB client threads: HTTP, binary, FTP; 512 KB background threads; 1 MB failed on the console, see TODO.md) for every `pthread_create`; the 32 KB copy buffer
   in `vfs_save.cpp` is on the heap. Audit: other stack buffers are <= 4 KB; `InstPlayGo` (~22 KB) was already heap-allocated.
3. Save backups: a backup identical to the newest earlier one is dropped (only the fresh copy; nothing existing is deleted); `unchanged` flag in the response.
   Retention proposal (not implemented): keep the newest N (e.g. 10) per title and offer an owner-confirmed cleanup call.
4. Outdated "not verified" lines in CHANGELOG and PLAN corrected (status note at the top of PLAN, per-item results in CHANGELOG 1.1.1).
5. CI found a Linux-only compile error in `scan_snapshot.hpp` (mixed `uint64_t`/`unsigned long long` pair); fixed.

Console results: see the section below once the tests were run (TODO.md lists them). Nothing in this section is claimed to work on a PS5 yet.

### Final ELF for the v1.1.1 console tests

Built from `main` at merge commit `6caeda8` (not byte-reproducible; the earlier hash was lost when `dist/` was rebuilt; saved copy `../ps5-mod-env-artifacts/ps5_mod_env_part1_main_6caeda8.elf`): `dist/ps5_mod_env.elf`, 1,083,528 bytes,
SHA-256 `843c22cad8bd740cf57fc5d2d9fb6aca9474715276ee52c6889a1641258ac084`. This exact file is the only one to deploy for the Part 1 console tests.

### Part 2 item 2 (VFS) and the execute-only hook bug, 2026-12-23 (Stormboy, fw 13.60)

- Crash report (new, daemon-only) for the first hook run: `exception 0xa0020328 (SYSTEM_XO_VIOLATION)`, `fault_rip` = libkernel `open`, `fault_addr` = `open+6`: the 14-byte hook jump `FF 25 00000000 <addr>` reads its address as data from execute-only text. Probably hidden before because an old page-protection write left that page readable. Fixed: `mov r11,imm64; jmp r11` (13 bytes) when the target page has no read bit.
- Recorder run (hook alive, game survived): 11 `open` calls while "Continue" loaded level 1.
- Redirect run: first run in a game that had already loaded the level: 0 hits (the game keeps the files open). Fresh launch + hook + Continue: 1 hit, level visibly changed (inverted textures), game alive, hook removed, original bytes identical. Fresh launch without hook: original look.

### VFS in the daemon (2026-12-23, Stormboy, fw 13.60)
`vfs_apply: true` + enabled mod `vfs_demo` (redirect of `sharedassets3.assets.resS`, inverted first half): daemon hook active 2 s after the launch, 1 hit at "Continue", visible change; `POST /mods/disable` removed the hook (bytes of `open` original, no active hooks); fresh run without the mod: original look; `vfs_apply` off: `/vfs/apply` = `E_VFS_DISABLED`. Found on the way: a new daemon instance stacked a second hook on one left in the running game by the previous instance (now refused with a clear message); the console changed network while the daemon ran and the daemon had to be started again (network watch added, see below).

### Network watch (2026-12-23, Stormboy)
After the owner changed the console's network again, the daemon logged `Network changed or the daemon stopped answering: reopening the servers (addresses: ...)`, showed the toast with its address, and HTTP, FTP (PIN login 230) and the binary port (`AUTH` OK) answered on the new address without a redeploy. Not tested: a long outage, or the daemon-stopped-answering path (no way to cause it on purpose).


## Part 2 closing session (2026-12-23, Stormboy CUSA14233 and Wukong PPSA23226, fw 13.60)
- **Process state:** `kill(pid, 0)` succeeds for a zombie; the alive check now uses the process state, `/console/kill` waits and escalates, the plugin loader waits up to 5 s for a fresh game. The earlier stuck `eboot.bin` and `E_LOADER_NOT_READY` could not be reproduced in about 25 attempts. A first version of the state check (per-pid sysctl) made every game look dead on the console and was replaced by the whole-table sysctl before it was kept.
- **Image cache:** volatile (writable, non-executable) ranges are recorded; two dumps of each game have the same stable hash and different full hashes; 8/8 live hits on both.
- **Direct memory:** bulk read of 64 KB in 13.8 s, identical on repeat; host timeout path run on the console.
- **Execute-only memory:** reading 33 execute-only mappings left their protection unchanged. The page-protection fallback itself never ran (the primary read never failed) and stays unproven.
- **Plugin hooks:** `host/tests/plugin_hooks_probe.py` off phase 3/3 and on phase 13/13 (see docs/FIXED_LIMITATIONS.md item 5). Two harness mistakes were fixed on the way: the request directory must exist before the plugin runs (the game process cannot create it), and files the host creates are root-owned (the test plugin replaces the answer file instead of opening it).
- **Release 1.2.0** carries all of the above; defaults are unchanged (VFS, plugin hooks and strict login are off).
