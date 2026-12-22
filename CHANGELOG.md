# Changelog

All notable changes to this project. Format follows [Keep a Changelog](https://keepachangelog.com/);
versions follow [SemVer](https://semver.org/).

## [Unreleased]

## [1.1.1] - 2026-12-22

Console verification of this release (Stormboy, firmware 13.60) is recorded step by step in `PLAN.md`; what is still unverified is listed in the README ("Still to verify on a console").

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
- JSON: a non-empty request body that is not valid JSON now returns `400 E_BAD_JSON` (error offset in the hint) instead of being treated as `{}`. Empty bodies and `/fs` are unchanged. **Not verified on a console.**
- FTP: `STOR` writes `<file>.part.<token>`, checks free space and the `ALLO` size, fsyncs and renames; any failure returns 426/451/452/550, removes the partial file and keeps the old one. `RETR` read/send errors return 426 instead of 226. Stale `.part` files (>1 h) are removed when the directory is next written and at the first FTP connection after start. `REST` resume still writes in place. Limit: without `ALLO`, a clean early close cannot be told from a finished upload. **Not verified on a console** (`host/tests/ftp_integrity_live.py` is ready).

- Plugin loader: `manual_map_elf` now parses the plugin through `src/elf_validate.hpp` (header, program headers, PT_LOAD ranges incl. `p_filesz > p_memsz` and overflow, dynamic and relocation tables, symbol/string indexes, section headers) **before** allocating in the game, and releases the game allocation when loading fails before `module_start` runs (never after). Tested with a malformed-ELF corpus, every truncation and a 40,000-iteration mutation fuzz under ASan/UBSan. **Not verified on a console.**

- Scans: `mode=unknown` now snapshots all scannable memory into a temp file under `/data/ps5_mod_env/scan/` (disk cap 512 MB by default via `snapshot_cap_mb`, hard max 2 GB, 256 MB of free space always kept), refines it in chunks against live memory, and switches to the in-memory list once <= 500,000 candidates remain. Exact/range scans keep the 500,000-candidate list. `/scan/value` now reports `truncated`, `engine`, `scanned_bytes`, `scannable_bytes`, `cap_bytes`. The file is deleted on reset, a new scan, shutdown and at the next start. Device-memory guard unchanged. **Not verified on a console** (`host/tests/scan_snapshot_live.py` is ready).

- Save backup: the automatic first-write backup no longer reports success when it failed. A failed backup is retried (every 60 s at most) instead of being marked done, copy errors (disk full) count as failures, "no save data" is not a failure, and every successful write/patch/inject response carries `backup_warning` while the title is not covered. The write still proceeds (the backup is a safety net, not a gate). **Not verified on a console.**

### Added (stage 4)
- `sdk/`: plugin SDK 0.1, experimental (C ABI, file log, notification, pattern search, virtual-pad read; hooks declared but unsupported), `hello` example and `probe` experiment plugin. Pure logic unit-tested on PC; **not verified on a console**.
- `host/ps5mod/` Python package (`PS5Client`, `verify_sprx`, `convert_screenshot`); the CLI/MCP bridge re-exports it unchanged.
- `docs/openapi.json` generated from the daemon sources with a drift test; `docs/SDK_DESIGN.md`.

### Added (stage 5)
- `python -m ps5mod.port`: host-side patch porting between two versions of an executable (masked signatures, string cross-references, anchor votes) with per-line confidence and evidence; unresolved lines are never guessed and partially ported blocks keep the old `AppVer`. Tested on synthetic images only; **not verified on real game dumps**.

### Added (stage 6)
- Mod packages: `mod.json` manifest, `GET /mods/list`, `GET /mods/journal`, `POST /mods/validate|enable|disable|recover`, WebUI card, journaled install with full rollback, conflict and dependency checks, recovery of interrupted installs at start. Logic tested on a PC with fault injection at every file operation; **not verified on a console**. VFS redirects are recorded only (experiment documented in `docs/VFS_EXPERIMENT.md`).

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
- `NetServer::dispatch()` (1,400 lines) is split into one handler file per area under `src/handlers/` (`ai`, `fs`, `logs`, `proc`, `mem`, `scan`, `hooks`, `debug`, `watch`, `exec`, `sprx`, `patch`, `vfs_save`, `console`, `selftest`, plus `util`). The code was moved verbatim (only `return resp;` became `return true;`), the route order is unchanged and `tests/routes.manifest` (95 routes, generated by `tests/gen_routes.py`) is identical before and after; a test also checks every endpoint in the README exists. `net_server.cpp` went from 2,085 to 643 lines. **Not verified on a console.**

### Changed (stage 2)
- XML patch parsing and AOB pattern parsing/matching moved verbatim from `injector.cpp`/`mem_engine.cpp` into `src/patch_parse.hpp` (new `xml_split_blocks`, `aob_match_at`), covered by `tests/cpp/test_patch_parse.cpp` incl. every truncation and 20,000 random mutations under ASan/UBSan. `tests/run_all.py` now runs every `tests/cpp/test_*.cpp`; `tests/run_sanitized.py` runs them under ASan+UBSan. **Not verified on a console** (the daemon builds with the SDK).

### Changed
- Path whitelist logic moved from `safety.cpp` into the dependency-free `src/path_policy.hpp` (behaviour unchanged).

## [1.1.0] - 2026-12-20
- WebUI: virtual controller, screenshot button, XML patch picker; AI tools and guide.
- Hardened scans and ptrace, `mask_jump32` near-cave, documented plugin RWX arena.
- Verified PS4/PS5 compatibility, real XML patch engine, working virtual pad.

## [1.0.0] - 2026-12-19
- New WebUI; per-console 6-digit PIN with lockout on HTTP, binary stream and FTP.
- Path traversal rejected in save and XML patch Title IDs; whole-eboot dump; remote call, debugger detach, plugin injection and game launch fixes.
