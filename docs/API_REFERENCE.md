# API and tool reference

## Architecture & Ports

| Service / Component | Port / Path | Purpose |
|---|---|---|
| HTTP/1.1 REST API + Embedded WebUI | TCP `:9500` | Low-token JSON control plane (`{"ok", "code", "data", "hint"}`), `/fs`, scanner, watchpoints, hooks, patcher, debugger, WebUI (`GET /`). Auto-shifts port if busy. |
| Raw TCP Binary Stream | TCP `:9501` | Zero-overhead streaming for `DUMP_EBOOT`, `READ_MEM`, `CAPTURE`, and `CAPTURE_LIVE`. |
| Built-In FTP Server | TCP `:1337` (fallback `:2121`) | Full POSIX FTP (`PASV`, `TYPE I`, `REST`, `LIST`, `RETR`, `STOR`, `DELE`, `MKD`, `RMD`, `RNFR`/`RNTO`, `SITE CHMOD`) with anti-brick `/data/` & `/mnt/usb0/` write whitelist. |
| Local SPRX / `shrsv` Log Ingest | UDP `127.0.0.1:9502` | Receives live debug logs from injected `.sprx` mods into `LogHub`. |
| `elfldr` Payload Loader | TCP `:9021` | Target port for deploying `dist/ps5_mod_env.elf`. |
| Panic & Fault Crash Reports | `/data/ps5_mod_env/crashes/` | `fsync()`-flushed JSON crash reports (PID, TitleID, fault RVA, registers, last 50 `klog` lines). |
| Automatic Save Backups | `/data/ps5_mod_env/backups/<TitleID>/` | Automatic snapshot before the first memory write, patch, or SPRX injection per session. |
| VFS Mod Overrides | `/data/mods/<TitleID>/` | Off by default (`vfs_apply`); applied by a hook on `open` while the game runs, see the VFS bullet in [LIMITATIONS.md](../LIMITATIONS.md#details-for-everyday-use). |

## MCP Tools (`host/ps5_ai_bridge.py --mcp`)
| Category | Tools |
|---|---|
| **AI Control Plane** | `ps5_capabilities`, `ps5_snapshot`, `ps5_delta`, `ps5_wait_until`, `ps5_wait_event` (log line, exit or crash), `ps5_selftest` |
| **Debugging & Watchpoints** | `ps5_investigate`, `ps5_watchpoint`, `ps5_debug_control` (`pause`/`resume`/`regs`/`step`), `ps5_debug_threads`, `ps5_debug_backtrace`, `ps5_debug_breakpoint`, `ps5_proc_modules`, `ps5_proc_files`, `ps5_dlsym`, `ps5_dlsym_batch` |
| **Console, Apps, PKG & Pad** | `ps5_apps_list`, `ps5_console_control` (`launch`/`kill`/`suspend`/`resume`/`restart`/`reboot`/`shutdown`/`toast`), `ps5_pkg_install`, `ps5_storage_info`, `ps5_ftp_transfer`, `ps5_ftp_progress`, `ps5_fs_chmod`, `ps5_api` (any REST endpoint without its own tool), `ps5_install_daemon` (newest release, right ELF for the firmware), `ps5_send_payload` (auto-probes `9021`/`9020`/`9022`/`9023`), `ps5_pad_control` (`open`/`close`/`status`/`bind`/`evict`), `ps5_pad_send`, `ps5_pad_and_see`, `ps5_pad_macro` (`run`/`status`/`cancel`) |
| **Memory & Structs** | `ps5_mem_read`, `ps5_mem_write`, `ps5_dissect_struct`, `ps5_scan_aob`, `ps5_gen_aob`, `ps5_scan_pointers`, `ps5_scan_pointer_chain`, `ps5_resolve_pointer` |
| **Hooks & Patching** | `ps5_hook_install`, `ps5_hook_remove`, `ps5_patch_probe`, `ps5_xml_patches`, `ps5_assemble_patch`, `ps5_convert_patch` |
| **SPRX & Profiles** | `ps5_verify_sprx`, `ps5_inject_sprx`, `ps5_scaffold_sprx`, `ps5_profile_update`, `ps5_gen_header`, `ps5_import_symbols`, `ps5_export_ct`, `ps5_import_ct` |
| **Host RE & Vision** | `ps5_disasm_local`, `ps5_scan_xrefs_local`, `ps5_grab_screenshot`, `ps5_convert_screenshot` |

Every tool carries MCP annotations (`title`, `readOnlyHint`, `destructiveHint`). Read-only means it changes nothing on the console or the PC, apart from the bridge's own call record. Tools that read game memory, scan or use the debugger are never marked read-only, although they change little: clients may run read-only tools in parallel, and several memory operations at once have hung the console. The list is `MCP_HINTS` in [`host/ps5_ai_bridge.py`](../host/ps5_ai_bridge.py).

## HTTP REST Endpoints (`http://<PS5_IP>:9500`)
- **UI & Health:** `GET /`, `GET /health`, `POST /selftest/run`, `POST /tester/run`, `GET /tester/report` (firmware check), `GET /auth/challenge`
- **AI Control Plane:** `GET /ai/capabilities`, `GET /ai/snapshot`, `GET /ai/delta`, `POST /wait/until`, `GET /watch`, `GET /console/status`
- **Filesystem (Write-Whitelisted):** `GET /fs?path=...` (`&offset=&length=` or `&tail=`), `PUT /fs?path=...`, `DELETE /fs?path=...`, `POST /fs?path=...&dest=...`
- **Logs & Panic Watch:** `GET /logs?since_id=&source=&filter=&tail=`, `POST /logs/ingest`, `GET /console/crash`
- **Processes & Modules:** `GET /proc/list`, `GET /proc/active`, `GET /proc/vmmap`, `GET /proc/modules`, `POST /proc/dlsym`, `POST /proc/dlsym/batch`, `POST /fs/chmod`
- **Memory & Scanning:** `POST /mem/read`, `POST /mem/write`, `POST /mem/batch`, `POST /mem/read_struct`, `POST /mem/window`, `POST /mem/dissect`, `GET/POST/DELETE /mem/freeze`, `POST /mem/freeze/clear`, `GET /mem/dump_eboot`, `POST /scan/aob`, `POST /scan/value`, `POST /scan/pointers`, `POST /scan/reset`
- **Watchpoints, Hooks, Remote Exec & Debugger:** `POST /watchpoint/set`, `POST /watchpoint/clear`, `POST /exec/alloc_cave`, `POST /exec/call`, `GET /exec/log`, `POST /hook/install`, `POST /hook/remove`, `GET /hook/list`, `POST /debug/pause`, `POST /debug/resume`, `GET /debug/regs`, `POST /debug/step`
- **SPRX & Patcher:** `POST /sprx/inject`, `GET /sprx/list`, `POST /patch/apply`, `POST /patch/probe`, `POST /patch/rollback`, `POST /patch/rollback_all`, `POST /patch/clear_cache`, `GET /patch/list`, `POST /patch/load_xml`
- **VFS, Saves & Console IO:** `POST /vfs/add`, `DELETE /vfs/remove`, `GET /vfs/list`, `POST /save/backup`, `POST /save/restore`, `GET /save/list`, `POST /console/kill`, `POST /console/launch`, `POST /console/restart`, `POST /console/reboot`, `POST /pad/inject`, `POST /pad/combo`, `POST /pad/record/start`, `POST /pad/record/stop`, `POST /pad/replay`, `POST /pad/macro`, `GET /pad/macro/status`, `POST /pad/macro/cancel`, `GET /capture`, `GET /capture/live`, `GET /perf`, `GET/POST /overlay`
- **Apps, PKG, console and pad:** `GET /apps/list`, `GET /console/storage`, `POST /console/suspend`, `POST /console/resume`, `POST /console/shutdown`, `POST /console/toast`, `POST /pkg/install`, `POST /pkg/install_dir`, `POST /payload/send`, `POST /pad/open`, `POST /pad/close`, `GET /pad/status`, `POST /pad/bind`, `POST /pad/evict`, `GET /proc/files`, `GET /debug/threads`, `GET /debug/backtrace`, `POST /debug/bp`
- **Opt-in features:** `GET /vfs/status`, `POST /vfs/apply`, `POST /vfs/unapply`, `GET /plugin_hooks/status`, `POST /plugin_hooks/clear`
- **Mod packages:** `GET /mods/list`, `GET /mods/journal?id=`, `POST /mods/validate`, `POST /mods/enable`, `POST /mods/disable`, `POST /mods/recover`

### New after 1.3.0: waiting, log parts and controller macros

`GET /console/status` answers 404 on a daemon that does not have these yet (the version number is still 1.3.0).

- `GET /console/status`: the running title, its pid and uptime, how the last one ended (`last_run.reason`: `exit`, `crash`, `closed_by_daemon`) and the last crash.
- `GET /watch?path=&pattern=&timeout=`: waits until a new line of the log matches (extended regular expression) or the game ends. `event` is `match`, `exit`, `crash` or `timeout`. Without `path` it waits only for the end of the game. Give `offset` from an earlier answer to miss nothing in between. At most 300 s and 4 waiting requests; the next one gets `E_BUSY`.
- `GET /fs?path=...&tail=<lines>` or `&offset=<byte>&length=<bytes>`: part of a file, at most 4 MB. `X-Next-Offset` is the position for the next call. Regular files only (`/dev/klog` is refused).
- `POST /pad/macro`: runs a list of steps on the console: `press`, `sleep`, `wait_log`, `shot`, `repeat`. It answers with an `id`; `GET /pad/macro/status?id=&wait=<seconds>` waits for the result and `POST /pad/macro/cancel` stops it. The macro opens the pad, checks before every press that the game still runs, stops with `E_GAME_CRASHED` or `E_GAME_EXITED`, and closes the pad. One macro at a time. A stored one runs by `name` from `/data/ps5_mod_env/macros/<name>.json`. Screenshots go to `/data/ps5_mod_env/macro_shots/<id>/` (the last 5 macros are kept).
- `POST /pad/inject` and `/pad/combo` with `"require_game": true` press nothing when no game runs (`E_NO_ACTIVE_GAME`).

A macro presses what you tell it: a `cross` on "New Game" can overwrite a save. Look at a screenshot first.

```bash
curl -H "X-API-Key: $PIN" "http://$PS5/console/status"
curl -H "X-API-Key: $PIN" "http://$PS5/fs?path=/data/my_mod/log.txt&tail=50"
curl -H "X-API-Key: $PIN" "http://$PS5/watch?path=/data/my_mod/log.txt&pattern=level%20.*%20loaded&timeout=120"
curl -H "X-API-Key: $PIN" -H "Content-Type: application/json" "http://$PS5/pad/macro" -d '{"steps":[
  {"press":"down"}, {"sleep":300}, {"shot":"menu"},
  {"wait_log":{"path":"/data/my_mod/log.txt","match":"ready","timeout_ms":60000,"from":"previous_step"}}]}'
```

(`$PS5` is `<PS5_IP>:9500`.)

### New in 1.3.0

- A failed `POST /exec/call` returns the signal, fault address and registers in `data`.
- `POST /proc/dlsym/batch`: `{"symbols": [...], "modules": [...]}` returns `resolved` and `missing`.
- `POST /sprx/inject`: `"manual_map": false` uses only the system loader and returns its error (`data.sce_error`). Without the field the manual mapper is the fallback, as before.
- `POST /fs/chmod`: `{"path": "/data/...", "mode": "755"}`; FTP has `SITE CHMOD`.
- `app_ver` is also read from `param.sfo` (CUSA titles).

## Raw TCP Binary Stream (`<PS5_IP>:9501`)
Send `AUTH <key>` first (reply `OK`), then a newline-terminated command; receive an 8-byte little-endian `uint64` length followed by raw bytes:
- `DUMP_EBOOT [pid]\n` — XOM-safe full `eboot.bin` VMA dump
- `READ_MEM <pid> <hex_addr> <len>\n` — High-speed bulk memory read
- `CAPTURE_LIVE\n` / `CAPTURE\n` — Latest captured screenshot bytes

## Built-In Hardware & Anti-Brick Guardrails

1. **PS5 XOM Protection:** All reads use kernel `mdbg_copyout` with automatic `PROT_READ | PROT_EXEC` fallback — never crashes on execute-only `.text`.
2. **PS5 Flexible RAM Protection:** In-game anonymous trampoline allocations are capped at 16–64 KB; SPRX templates map large assets via file-backed read-only `mmap`.
3. **Zero Shared Code-Cave Collisions:** Every remote code cave and inline hook allocates a **private 16 KB RX `mmap` trampoline page**, keeping 100% compatibility with `ps5-mvfg` and `VI-Patch`.
4. **Sony NID Preflight Auditor:** `ps5_ai_bridge.py` parses `.dynsym`/`.dynstr` and blocks upload/injection if any unresolved libc/C++ symbol (`memcpy`, `memset`, `__stack_chk_fail`, etc.) exists instead of 11-char Sony `libkernel` NIDs.
5. **Filesystem Write Whitelist:** Writes/deletes/renames are strictly allowed **only inside `/data/` and `/mnt/usb0/`**. `/system`, `/preinst`, `/dev`, and path traversal are hard-blocked (`E_PATH_FORBIDDEN`).
6. **Game-Process Lock:** Memory writes, hooks, watchpoints, debugger pause/step, and SPRX injection are locked to `PPSA*` / `CUSA*` game processes (`E_SYS_PROC_LOCKED` on `SceShellCore`, `SceShellUI`, `SceSysCore` unless `unsafe_mode: true` in `/data/ps5_mod_env/config.json`).
7. **Panic & Fault Watchdog (`panic-watch`):** Real-time `/dev/klog` hook detects kernel panics, fatal traps, `SIGSEGV`, and `SceShellCore` faults, immediately `fsync()`s a crash report (with fault RVA, registers, and last 50 `klog` lines) to `/data/ps5_mod_env/crashes/`, shows a toast with the fault RVA, and disables `auto_load_patches`/`auto_load_plugins` in `config.json`.
8. **Hardware Watchpoint Cleanup:** RAII guard pauses target threads, clears `DR0–DR7`, and detaches cleanly on hit, timeout, or error.
