# PS5 Mod Env — AI-Native PS5 Modding, Debugging & RE Studio

A lean PlayStation 5 homebrew modding & reverse-engineering environment built for **both human modders and autonomous AI coding agents** (via MCP / REST / CLI / WebUI).

- **PS5 Daemon (`dist/ps5_mod_env.elf`):** All-in-one standalone stripped C++17 ELF built with `ps5-payload-sdk` (`-Os`, about 1.1 MB in the current build; the v1.1.0 release was 870 KB), loaded via `elfldr` (`:9021`) alongside `kstuff`. Protected by a per-console **6-digit PIN** on HTTP `:9500` (REST API + embedded WebUI), raw TCP binary stream `:9501`, and **built-in high-speed FTP server `:1337`** (auto-fallback `:2121`) — no external `ftpsrv` required.
- **Host CLI & MCP Server (`host/ps5_ai_bridge.py`):** Zero-required-dependency Python 3 bridge that offloads heavy reverse engineering (x86-64 disassembly, ASCII/UTF-16 string & `LEA [rip+disp32]` XREF search, Ghidra/IDA symbol maps, `XML`/`JSON`/`.shn`/`.mc4`/Cheat Engine `.CT` conversion, x86-64 patch assembly presets, `.jxr` HDR → JPEG/PNG conversion, Sony NID preflight auditing, `game_offsets.hpp` & freestanding SPRX scaffolding) to the PC.
- **PS5 → PC Screenshot Bridge:** Streams the latest captured PS5 screenshot over TCP :9501 and converts HDR .jxr captures to JPEG/PNG on the host (a capture can be triggered without touching the console through the virtual controller: open the pad and press Create; verified on Stormboy, firmware 13.60).

---

![PS5 Mod Env WebUI](docs/webui.png)

New in 1.2.0: the Patches & Plugins page has cards for file redirects (VFS) and plugin hooks, and the Logs page shows the last crash report with its fault address.

![Patches and plugins page with the VFS and plugin hooks cards](docs/webui-mods.png)
![Logs page with the last crash report](docs/webui-logs.png)

---

## Quick Start (30 Seconds)

> **PIN:** on first start the daemon generates a 6-digit PIN, shows it in a PS5 notification and stores it in `/data/ps5_mod_env/config.json`. Pass it to the bridge with `--api-key` or the `PS5_API_KEY` environment variable, enter it when the WebUI asks, and use it as the FTP password. Five wrong attempts from one address lock that address for 60 seconds. If you missed the notification, the PIN is also in `/data/ps5_mod_env/pin.log`.

### 1. Deploy to PS5
Send `dist/ps5_mod_env.elf` (from Releases or built locally) to `elfldr` on port `9021`:
```bash
PS5_HOST=<PS5_IP> PS5_PORT=9021 make deploy
# or using Python:
python -c "import socket; s=socket.create_connection(('<PS5_IP>',9021)); s.sendall(open('dist/ps5_mod_env.elf','rb').read())"
```
- **Embedded WebUI:** Open `http://<PS5_IP>:9500/` in any browser (live telemetry, value/AOB scanner, memory watch/freeze/dissect, drag-and-drop SPRX upload, live logs, 1-click auto-refreshing screenshot).
- **Screenshot Bridge to PC:**
  ```bash
  python host/ps5_ai_bridge.py --host <PS5_IP> grab-screen --out screen.jpg
  # Continuous hands-free stream every 1.0s:
  python host/ps5_ai_bridge.py --host <PS5_IP> grab-screen --out screen.jpg --max-dim 1280 --watch 1.0
  ```

### 2. Connect an AI Agent via MCP
Add this to your MCP client config (Claude Desktop, Cursor, Antigravity, etc.):
```json
{
  "mcpServers": {
    "ps5-mod-env": {
      "command": "python",
      "args": ["host/ps5_ai_bridge.py", "--mcp", "--host", "<PS5_IP>"],
      "env": { "PS5_API_KEY": "<6-digit PIN from the PS5 notification>" }
    }
  }
}
```
Once connected, the user only has to give a high-level goal (e.g., *"Find the player stamina address and make an XML patch"* or *"Find the function that starts the car and add a button combo"*). The AI can execute the full workflow autonomously using the playbooks below.

---

## 🔐 Security

Every request needs a per-console PIN. If you used an earlier pre-release build, replace it with v1.0.0 or later.

| Surface | How to authenticate |
|---|---|
| HTTP `:9500` | `X-API-Key: <PIN>` header (`?key=` is accepted only for `/capture*` image URLs). Only `GET /` and `GET /health` are open. |
| Binary stream `:9501` | First line must be `AUTH <PIN>`, answered with `OK`. |
| FTP `:1337` | Any user name, password = `<PIN>`. |

The daemon also rejects requests whose `Host` is not an IP address / LAN name or whose `Origin` is another site, and sends no CORS headers. `PUT /fs` rejects incomplete bodies and writes atomically; files over 32 MB must be transferred over FTP.

Traffic is not encrypted: use it on a network you trust. Five wrong PINs from one address lock that address for 60 seconds (30 wrong PINs from any addresses within 10 minutes lock everyone for 60 seconds). To rotate the PIN, delete `api_key` from `/data/ps5_mod_env/config.json` and reload the daemon.

## ✅ Verified on hardware (v1.1.0 baseline, extended in v1.1.1)

**Other firmwares:** only 13.60 has been tested. A tester build (`make tester`, `dist/ps5_mod_env_tester.elf`) runs a quick check on the console and saves a log you can send back; see [docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md).

Tested on firmware 13.60: process/module/memory maps, read/write/freeze, value, AOB and pointer scans, private executable pages and remote calls, hardware watchpoints, breakpoints, single-step, patch probe/rollback, XML patch loading, hooks, plugin injection, suspend/resume/restart, save backup and restore, sending payloads, console reboot and shutdown, the virtual controller (including hands-free screenshots), FTP, WebUI and the MCP bridge. A **PS4 PKG (base + update) was installed from the host** with `ps5_pkg_install` and then launched.

### Title compatibility (CUSA = PS4, PPSA = PS5)

`host/tests/compat_check.py` runs 20 checks against whatever game is running (`python host/tests/compat_check.py --host <ip> --api-key <pin>`). Results on real hardware:

| Title | Type | Result |
|---|---|---|
| Stormboy (CUSA14233) | PS4 | 19/19 run, all pass |
| Black Myth: Wukong (PPSA23226) | PS5 | 19/19 run, all pass |
| Marvel's Wolverine (PPSA03671) | PS5 | 19/19 run, all pass |
| Grand Theft Auto VI (PPSA38500, 01.002.001) | PS5 | 19/19 run, all pass |

The 20th check (full eboot dump over :9501) was verified once on each title and works, but it is skipped by default because it moves 250-550 MB and needs a stable connection (`--full-dump` runs it; use a wired link or a strong signal). Checks: vmmap, modules, memory read, AOB, value and pointer scans, struct dissect, `dlsym`, threads, code cave, write + call, hook, patch probe, watchpoint, backtrace, open files, capture, save backup, perf. PS4 saves live in `savedata/<CUSA>` and PS5 saves in `savedata_prospero/<PPSA>`; backup and restore handle both. Also verified: the automatic XML patch load when a game starts (`auto_load_patches`, GTA VI), XML `mask` and `mask_jump32` lines (Stormboy; the jump page is allocated within 2 GB of the patch site), a plugin that runs code from a static array inside its own image (Stormboy), and the virtual controller's Create press for screenshots both in a game and on the home screen. Not tested: installing a PS5 (PPSA) PKG (the installer call is the same one that installed the PS4 PKG, but no PS5 package was available). XML `mask` / `mask_jump32` lines search the live image, so on an executable image over 32 MB they report "pattern not found" by design (see the scan limitation below).

Verified on a console (Stormboy, firmware 13.60, 2026-12-22): mod packages (enable over an existing file, byte-exact disable, recovery of an interrupted install at start); atomic FTP uploads (complete, reset and early-close cases); the disk-backed `unknown` scan with a 64 MB cap (larger caps not tried); SDK 0.1 plugins `hello` and `probe` running inside the game (file log, AOB search, pad file; in-process hooks are refused by design); the automatic save backup and its failure warning; a counter hook and a path-swap detour on libkernel `open` (survivable; that the game reads a *different* file was not shown, so `/vfs/*` still only stores settings).

### WebUI

The Console tab has a virtual controller panel (open, close, D-pad, face buttons, L1/R1, Options, Create) and the Home tab a "Take screenshot" button that presses Create on it. The Patches tab lists the XML patches of the running game with tick boxes (the selection is remembered).

### XML patches (PS Patch System / GoldHEN / VI-Patch format)

Files go in `/data/user/patches/xml_prospero/<TitleID>.xml` (PS4: `xml_orbis`). `GET /patch/xml_list?title_id=` lists the patches, `POST /patch/xml_enable` saves a selection, `POST /patch/load_xml {title_id, names:[...]}` applies the named patches (`["*"]` = every patch that matches the game version). Verified on GTA VI 01.002.001 with the VI-Patch file (33 patches): list, select, apply, conflict check and rollback. `Address` is a link-time virtual address (ImageBase defaults to 0x400000). The files have no enable flag and some patches are alternatives (60 FPS / 40 FPS), so choose by name.

## Mod packages (verified on a console: enable, byte-exact disable, interrupted-install recovery)

A package is a folder `/data/mods/<id>/` with a `mod.json` (schema in `docs/MOD_PACKAGES.md`) plus its files. `POST /mods/enable {id}` validates it, checks conflicts with the other enabled mods (same destination, patch bytes that disagree, same VFS path), then installs it through a journal; `POST /mods/disable {id}` restores every original file. A failure at any step rolls everything back, and an install interrupted by a crash is undone when the daemon starts (or `POST /mods/recover`). Plugins are never injected automatically and the `vfs` entries are only recorded, because nothing applies VFS redirects to a game yet. The journal logic is tested on a PC with a failure injected at every file operation and a simulated crash at every step; the file system layer ran on Stormboy (firmware 13.60): enable over an existing file, byte-exact disable, and recovery of an interrupted install and of an interrupted disable. Not covered: a daemon killed in the middle of a real, large copy.

## ⚠️ Known Limitations

- **Scanning large memory areas:** games keep most of their data in direct memory (VM type `DEVICE`, several GB). Reading it can hang the daemon and the console, so scans skip it by default; `include_device: true` opts in and should only be used on small titles. For the same reason a live AOB scan does not read executable images larger than 32 MB: use the image cache instead: `python -m ps5mod.imagecache scan "48 8B ?? 89" --verify` dumps the image once (520 MB took 86 s on Wukong), caches it by title + version, scans it on the PC (4 s) and checks each hit live with one 16-byte read (verified on a console on Stormboy and Wukong; the data part of a dump changes between dumps, so trust code patterns). Or pass a window with `start` / `end`. `include_image: true` scans the whole image, but it is **not stable**: on a 210 MB title it worked once and hung the daemon (and the game) the next time, so avoid it. Plain `/mem/read` refuses direct-memory pages unless `allow_device: true`. **Small reads of direct memory (up to 4 KB) are possible from inside the game:** `python -c "from ps5mod import dmread"` — `dmread.read_direct(client, pid, addr, length)` checks the VM map (one DEVICE mapping, readable), injects the read-only `sdk/build/dmread.sprx` once per game run and gets the bytes back with a timeout (verified on Stormboy, 7 reads at 5 addresses, identical to the daemon's own read on normal memory; build the plugin with `make -C sdk experiments`). Bulk scanning of direct memory stays off.
- **VFS redirects (`/vfs/*`, mod packages with `vfs` entries): OFF by default, verified on a console (Stormboy, 2026-12-23).** Turn on with `"vfs_apply": true` in `/data/ps5_mod_env/config.json` and restart the daemon. Then redirects of enabled mod packages for the running title (and manual `/vfs/add` entries) are applied by a hook on libkernel `open` that the daemon installs within seconds of a game starting; disabling the mod (or `POST /vfs/unapply`) removes the hook and restores the original bytes (`GET /vfs/status`, `POST /vfs/apply`). Shown on Stormboy: a redirected texture file made the level visibly change, 1 hit, original look back after disable. **Limits:** the game keeps files open, so only files it has not opened yet can be redirected (the hook is installed at game start; a file opened in the first moments before the hook cannot); up to 8 redirects per game; one game at a time; a daemon restarted while a hooked game runs refuses to stack a second hook (close the game first); `/overlay` is separate and unchanged. Do not point a redirect at a file whose format the game cannot read: the game, not the daemon, handles the content.
- Crash reports now carry signal or exception, fault address, registers, backtrace and modules, taken from the kernel's own crash dump (verified on Stormboy, firmware 13.60: SIGILL and an execute-only read violation; see docs/FIXED_LIMITATIONS.md item 4). Console-wide kernel panics are not covered.
- **One game at a time (kstuff + shadowmount+ setups):** at most ONE game may be running. Never launch a second title while another is running: `POST /console/launch` then failed with `sceLncUtilLaunchApp rc=0x80940010`, the running game was closed, and the second game stopped at its splash screen. To switch titles: `GET /proc/active`, if a game runs close it with `POST /console/kill` (no `pid` = the active game), wait until `/proc/active` answers `E_NO_ACTIVE_GAME`, and only then `POST /console/launch`. This close-then-launch order worked once on a console (Wukong closed, Stormboy launched).
- **Snapshot scans** default to a 64 MB cap (`snapshot_cap_mb`, hard max 2 GB; larger caps were never run on a console), stop after `time_limit_s` (default 60 s, max 600 s) and can be cancelled with `/scan/reset`. A kernel read that blocks forever cannot be interrupted from user space: the limit and cancel act between chunks, and a blocked read holds the kernel-memory lock so other memory access waits. One early run stalled in the refinement step and did not repeat; its cause is unknown.
- **Plugin hooks (`ps5mod_hook_ret_int` / `ps5mod_hook_remove`): OFF by default, verified on a console (Stormboy, 2026-12-23).** Turn on with `"plugin_hooks": true` in `/data/ps5_mod_env/config.json` and restart the daemon. A plugin never patches code itself: it writes a request file and the daemon applies it with its hook engine, only for a process it injected a plugin into, only inside the game image, at most 64 hooks per plugin, with the game-process lock and write whitelist still in force; hooks are dropped when the game exits (`GET /plugin_hooks/status`, `POST /plugin_hooks/clear`). Only "return this constant" (`ret_int`) is offered. **Limits:** call it from the plugin's own thread, not from `module_start`; it replaces the first 11 bytes of the function. Design and protocol: `docs/SDK_DESIGN.md`.
- **Large images, direct memory and crashes (verified on a console, 2026-12-23):** `python -m ps5mod.imagecache scan "48 8B ?? 05" --verify` dumps a big image once, caches it (the hash covers only the stable code part; hits in changing data need `--include-data` and are marked snapshot) and scans on the PC. `ps5mod.dmread.read_direct_range` reads up to 1 MiB of direct (DEVICE) memory from inside the game, 4 KB at a time (about 5 KB/s). Crash reports come from the kernel's own dump (signal or exception, fault address, registers) without any plugin. A game that is still closing (zombie) no longer counts as alive, `/console/kill` waits for the process to leave and escalates to SIGKILL, and the daemon reopens its servers by itself when the console's network changes.
- **Plugin file logs** work only because the daemon creates `/data/ps5_mod_env/plugin_logs` at start (a game process cannot create it). Hooks from a plugin go through the daemon and are OFF by default (see "Plugin hooks" below).
- **Hooks:** the trampoline displaces whole instructions and refuses RIP-relative or relative-branch prologues (`E_HOOK_UNSAFE_PROLOGUE`); an instruction the small decoder does not know falls back to the old 14-byte copy with a warning in the log.
- **Plugins:** injected by manual mapping; imports must come from `libkernel`. `mmap(PROT_EXEC)` inside a plugin gives non-executable pages (the console drops the flag). For your own executable memory use a static array in the plugin (the whole image is a private RWX mapping; verified on hardware) or `/exec/alloc_cave`.
- **Virtual controller:** the first `open` creates the device and the console assigns it to the current user (it may show its "who is using this controller" screen; the daemon presses Cross on it by itself, only while that screen is open). Call `close` when done.

Contributions, issue reports, and PRs are welcome!



### Still to verify on a console (owner decisions needed)

1. Snapshot scans with a cap above 64 MB (writes that much to the console disk while a game runs).
2. A VFS redirect to a *changed* file, and whether the game reads it (needs to know which file version the game really uses, `patch0` or base).
3. A fault address in crash reports (daemon-side signal capture).
4. A daemon killed in the middle of a real, large mod copy (the interrupted-install and interrupted-disable states were recovered in their deterministic form).
5. Patch porting (`host/ps5mod/port/`) on a real pair of dumps of two versions of one title.
6. Whether the on-screen notification from a plugin is visible (the call returns OK).
7. Installing a PS5 (PPSA) PKG (carried over from earlier).

**Want to help?** Everything verified so far ran on one console and firmware (13.60). Test reports from other setups are very welcome: see [`docs/TESTING_GUIDE.md`](docs/TESTING_GUIDE.md).

## Architecture & Ports

| Service / Component | Port / Path | Purpose |
|---|---|---|
| HTTP/1.1 REST API + Embedded WebUI | TCP `:9500` | Low-token JSON control plane (`{"ok", "code", "data", "hint"}`), `/fs`, scanner, watchpoints, hooks, patcher, debugger, WebUI (`GET /`). Auto-shifts port if busy. |
| Raw TCP Binary Stream | TCP `:9501` | Zero-overhead streaming for `DUMP_EBOOT`, `READ_MEM`, `CAPTURE`, and `CAPTURE_LIVE`. |
| Built-In FTP Server | TCP `:1337` (fallback `:2121`) | Full POSIX FTP (`PASV`, `TYPE I`, `REST`, `LIST`, `RETR`, `STOR`, `DELE`, `MKD`, `RMD`, `RNFR`/`RNTO`) with anti-brick `/data/` & `/mnt/usb0/` write whitelist. |
| Local SPRX / `shrsv` Log Ingest | UDP `127.0.0.1:9502` | Receives live debug logs from injected `.sprx` mods into `LogHub`. |
| `elfldr` Payload Loader | TCP `:9021` | Target port for deploying `dist/ps5_mod_env.elf`. |
| Panic & Fault Crash Reports | `/data/ps5_mod_env/crashes/` | `fsync()`-flushed JSON crash reports (PID, TitleID, fault RVA, registers, last 50 `klog` lines). |
| Automatic Save Backups | `/data/ps5_mod_env/backups/<TitleID>/` | Automatic snapshot before the first memory write, patch, or SPRX injection per session. |
| VFS Mod Overrides | `/data/mods/<TitleID>/` | Off by default (`vfs_apply`); applied by a hook on `open` while the game runs, see the VFS bullet. |

---

## AI-First Modding Playbooks

> **Tip for AI Agents:**
> Run independent tools in parallel whenever helpful (for example: `ps5_snapshot` + `ps5_apps_list` + `ps5_storage_info`, or local disassembly + XREF search alongside live scans). High-level helpers like `ps5_snapshot`, `ps5_delta`, `ps5_investigate`, and `ps5_dissect_struct` are provided for speed and convenience — feel free to use any combination of endpoints and host tools to get the user's task done quickly and thoroughly.

### Playbook A: Find a Dynamic Game Value & Build a Permanent Patch / Cheat
1. `ps5_snapshot` → confirm active `TitleID`, `PID`, `ImageBase`.
2. Ask user to perform an action (or send Virtual DualSense input via `/pad/combo`) while narrowing with `POST /scan/value` (`exact` → `changed` / `increased` / `decreased`).
3. Call **`ps5_investigate(addr, watch_ms=3000)`** → arms a crash-safe `DR0` hardware watchpoint, captures `RIP`/`RVA`, `RAX–R11`, **`XMM0–XMM7` floats**, and 16 instruction bytes, then disassembles locally on the host in **1 tool call**.
4. Use **`ps5_assemble_patch`** (`nop`, `ret_true`, `ret_false`, `ret_int`, `ret_float`) to generate verified x86-64 bytes.
5. Test safely with **`ps5_patch_probe`** (`orig_hex` guard + `probe_ms=5000` auto-revert window).
6. Verify visually with **`ps5_grab_screenshot`** (or `/perf`), then persist to the Title ID profile via **`ps5_profile_update`** and export to `XML` (`xml_prospero`), `.shn`, `.mc4`, or Cheat Engine `.CT` (`ps5_export_ct`).

### Playbook B: Reverse-Engineer a Struct (Player / Vehicle / Camera)
1. Call **`ps5_dissect_struct(addr, size=512, diff_prev=false)`** → returns only non-zero fields auto-classified as `vtable`, `eboot_ptr`, `heap_ptr`, `f32`, and `i32`.
2. Perform 1 action in-game (move, take damage, enter vehicle).
3. Call **`ps5_dissect_struct(addr, size=512, diff_prev=true)`** → returns **only the exact offsets that changed** (old vs new `i32` & `f32`).
4. Call **`ps5_scan_pointers(addr)`** on the PS5 to locate static `eboot.bin` or heap pointers pointing to the struct without transferring gigabytes over LAN.

### Playbook C: Find & Call / Hook an Internal Game Function
1. Dump `eboot.bin` once via TCP `:9501`: `python host/ps5_ai_bridge.py --host <IP> dump-eboot`.
2. Search locally: `scan-strings` → `ps5_scan_xrefs_local` (`LEA [rip+disp32]` / `CALL` / `JMP`) → `ps5_disasm_local`.
3. Optionally import Ghidra/IDA names via **`ps5_import_symbols`** so all future watchpoints & disassemblies resolve to `FuncName+0xOffset`.
4. Test simple functions live via `POST /exec/call` (System V AMD64 ABI) or override return values instantly with **`ps5_hook_install(mode="ret_int"|"ret_float")`**.
5. For full custom logic (button combos, custom HUD, debounced triggers):
   - **`ps5_gen_header`** → exports `game_offsets.hpp`.
   - **`ps5_scaffold_sprx`** → generates a freestanding C++17 SPRX project (private 16 KB RX trampoline + file-backed RO `mmap` + zero libc imports).
   - Compile with `ps5-payload-sdk`, audit with **`ps5_verify_sprx`**, and live-inject via **`ps5_inject_sprx`**.

### Decision Matrix: XML Patch vs. SPRX Plugin
- **Use XML Patch (`/data/user/patches/xml_prospero/<TitleID>.xml`)** for 2–20 byte edits: 60/120 FPS unlocks, disabling Motion Blur/Vignette, FOV constants, unlocking hidden debug menus, simple `NOP` cheats.
- **Use SPRX Plugin (`/data/mods/<TitleID>/<mod>.sprx`)** for new features: custom controller button combos with debounce, HUD/menus, multi-step engine calls on the Game Thread, or custom VFS assets — zero shared `eboot.bin` code-cave collisions.

---

## Complete API & Tool Reference

### MCP Tools (`host/ps5_ai_bridge.py --mcp`)
| Category | Tools |
|---|---|
| **AI Control Plane** | `ps5_capabilities`, `ps5_snapshot`, `ps5_delta`, `ps5_wait_until`, `ps5_selftest` |
| **Debugging & Watchpoints** | `ps5_investigate`, `ps5_watchpoint`, `ps5_debug_control` (`pause`/`resume`/`regs`/`step`), `ps5_debug_threads`, `ps5_debug_backtrace`, `ps5_debug_breakpoint`, `ps5_proc_modules`, `ps5_proc_files`, `ps5_dlsym` |
| **Console, Apps, PKG & Pad** | `ps5_apps_list`, `ps5_console_control` (`launch`/`kill`/`suspend`/`resume`/`restart`/`reboot`/`shutdown`/`toast`), `ps5_pkg_install`, `ps5_storage_info`, `ps5_send_payload` (auto-probes `9021`/`9020`/`9022`/`9023`), `ps5_pad_control` (`open`/`close`/`status`/`bind`/`evict`), `ps5_pad_send`, `ps5_pad_and_see` |
| **Memory & Structs** | `ps5_mem_read`, `ps5_mem_write`, `ps5_dissect_struct`, `ps5_scan_aob`, `ps5_gen_aob`, `ps5_scan_pointers`, `ps5_scan_pointer_chain`, `ps5_resolve_pointer` |
| **Hooks & Patching** | `ps5_hook_install`, `ps5_hook_remove`, `ps5_patch_probe`, `ps5_assemble_patch`, `ps5_convert_patch` |
| **SPRX & Profiles** | `ps5_verify_sprx`, `ps5_inject_sprx`, `ps5_scaffold_sprx`, `ps5_profile_update`, `ps5_gen_header`, `ps5_import_symbols`, `ps5_export_ct`, `ps5_import_ct` |
| **Host RE & Vision** | `ps5_disasm_local`, `ps5_scan_xrefs_local`, `ps5_grab_screenshot`, `ps5_convert_screenshot` |

### HTTP REST Endpoints (`http://<PS5_IP>:9500`)
- **UI & Health:** `GET /`, `GET /health`, `POST /selftest/run`
- **AI Control Plane:** `GET /ai/capabilities`, `GET /ai/snapshot`, `GET /ai/delta`, `POST /wait/until`
- **Filesystem (Write-Whitelisted):** `GET /fs?path=...`, `PUT /fs?path=...`, `DELETE /fs?path=...`, `POST /fs?path=...&dest=...`
- **Logs & Panic Watch:** `GET /logs?since_id=&source=&filter=&tail=`, `POST /logs/ingest`, `GET /console/crash`
- **Processes & Modules:** `GET /proc/list`, `GET /proc/active`, `GET /proc/vmmap`, `GET /proc/modules`, `POST /proc/dlsym`
- **Memory & Scanning:** `POST /mem/read`, `POST /mem/write`, `POST /mem/batch`, `POST /mem/read_struct`, `POST /mem/window`, `POST /mem/dissect`, `GET/POST/DELETE /mem/freeze`, `POST /mem/freeze/clear`, `GET /mem/dump_eboot`, `POST /scan/aob`, `POST /scan/value`, `POST /scan/pointers`, `POST /scan/reset`
- **Watchpoints, Hooks, Remote Exec & Debugger:** `POST /watchpoint/set`, `POST /watchpoint/clear`, `POST /exec/alloc_cave`, `POST /exec/call`, `GET /exec/log`, `POST /hook/install`, `POST /hook/remove`, `GET /hook/list`, `POST /debug/pause`, `POST /debug/resume`, `GET /debug/regs`, `POST /debug/step`
- **SPRX & Patcher:** `POST /sprx/inject`, `GET /sprx/list`, `POST /patch/apply`, `POST /patch/probe`, `POST /patch/rollback`, `POST /patch/rollback_all`, `POST /patch/clear_cache`, `GET /patch/list`, `POST /patch/load_xml`
- **VFS, Saves & Console IO:** `POST /vfs/add`, `DELETE /vfs/remove`, `GET /vfs/list`, `POST /save/backup`, `POST /save/restore`, `GET /save/list`, `POST /console/kill`, `POST /console/launch`, `POST /console/restart`, `POST /console/reboot`, `POST /pad/inject`, `POST /pad/combo`, `POST /pad/record/start`, `POST /pad/record/stop`, `POST /pad/replay`, `GET /capture`, `GET /capture/live`, `GET /perf`, `GET/POST /overlay`
- **Mod packages:** `GET /mods/list`, `GET /mods/journal?id=`, `POST /mods/validate`, `POST /mods/enable`, `POST /mods/disable`, `POST /mods/recover`

### Raw TCP Binary Stream (`<PS5_IP>:9501`)
Send `AUTH <key>` first (reply `OK`), then a newline-terminated command; receive an 8-byte little-endian `uint64` length followed by raw bytes:
- `DUMP_EBOOT [pid]\n` — XOM-safe full `eboot.bin` VMA dump
- `READ_MEM <pid> <hex_addr> <len>\n` — High-speed bulk memory read
- `CAPTURE_LIVE\n` / `CAPTURE\n` — Latest captured screenshot bytes

---

## Built-In Hardware & Anti-Brick Guardrails

1. **PS5 XOM Protection:** All reads use kernel `mdbg_copyout` with automatic `PROT_READ | PROT_EXEC` fallback — never crashes on execute-only `.text`.
2. **PS5 Flexible RAM Protection:** In-game anonymous trampoline allocations are capped at 16–64 KB; SPRX templates map large assets via file-backed read-only `mmap`.
3. **Zero Shared Code-Cave Collisions:** Every remote code cave and inline hook allocates a **private 16 KB RX `mmap` trampoline page**, keeping 100% compatibility with `ps5-mvfg` and `VI-Patch`.
4. **Sony NID Preflight Auditor:** `ps5_ai_bridge.py` parses `.dynsym`/`.dynstr` and blocks upload/injection if any unresolved libc/C++ symbol (`memcpy`, `memset`, `__stack_chk_fail`, etc.) exists instead of 11-char Sony `libkernel` NIDs.
5. **Filesystem Write Whitelist:** Writes/deletes/renames are strictly allowed **only inside `/data/` and `/mnt/usb0/`**. `/system`, `/preinst`, `/dev`, and path traversal are hard-blocked (`E_PATH_FORBIDDEN`).
6. **Game-Process Lock:** Memory writes, hooks, watchpoints, debugger pause/step, and SPRX injection are locked to `PPSA*` / `CUSA*` game processes (`E_SYS_PROC_LOCKED` on `SceShellCore`, `SceShellUI`, `SceSysCore` unless `unsafe_mode: true` in `/data/ps5_mod_env/config.json`).
7. **Panic & Fault Watchdog (`panic-watch`):** Real-time `/dev/klog` hook detects kernel panics, fatal traps, `SIGSEGV`, and `SceShellCore` faults, immediately `fsync()`s a crash report (with fault RVA, registers, and last 50 `klog` lines) to `/data/ps5_mod_env/crashes/`, shows a toast with the fault RVA, and disables `auto_load_patches`/`auto_load_plugins` in `config.json`.
8. **Hardware Watchpoint Cleanup:** RAII guard pauses target threads, clears `DR0–DR7`, and detaches cleanly on hit, timeout, or error.

---

## Building from Source (MSYS2 + `ps5-payload-sdk`)

```bash
export PATH=/ucrt64/bin:/usr/bin:/bin
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make clean && make -j4
```
Output: `dist/ps5_mod_env.elf` (stripped).

## Running Automated Tests

```bash
# Everything that needs no console: C++ host unit tests (JSON parser, hex/base64,
# filesystem write whitelist) + offline mock-daemon contract suite + repo consistency checks
python tests/run_all.py

# Non-destructive live verification against a PS5
python host/tests/test_api_contract.py --live --host <PS5_IP> --port 9500 --bin-port 9501
python host/tests/compat_check.py --host <PS5_IP> --api-key <PIN>
```

CI (GitHub Actions) runs the offline suite on Linux and Windows plus `ruff`. The daemon itself is built locally with
the PS5 SDK (see above); see [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md) and [CHANGELOG.md](CHANGELOG.md).

## License

Released under the [MIT License](LICENSE).
