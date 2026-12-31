# AI-First Modding Playbooks

> **Tip for AI Agents:**
> Run memory tools (`ps5_mem_*`, scans, watchpoints, debugger, dumps) one at a time: several at once have hung the daemon and the console. Light reads (`ps5_snapshot`, `ps5_apps_list`, `ps5_storage_info`) and local host work (disassembly, XREF search) may run in parallel. See `AI_AGENT_GUIDE.md`. High-level helpers like `ps5_snapshot`, `ps5_delta`, `ps5_investigate`, and `ps5_dissect_struct` are provided for speed and convenience — feel free to use any combination of endpoints and host tools to get the user's task done quickly and thoroughly.

### Step 0 (every session, before any playbook)
1. `ps5_snapshot` → is a game running, which title and version? Only ONE game may run: to switch, `ps5_console_control kill`, wait for `E_NO_ACTIVE_GAME`, then `launch`.
2. Firmware: if it is not 13.60, run the firmware check first (`POST /tester/run`, or send the tester ELF) and stop if a line fails: the log names the likely cause. Without kstuff only memory read/write works.
3. Run memory tools (`ps5_mem_*`, scans, watchpoints, debugger, dumps) one at a time and wait for each answer. If the daemon stops answering, do not retry in a loop: tell the user.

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

### Playbook D: Search a Big Game (executable image over 32 MB)
A live AOB scan refuses big images on purpose (it hung the console once). Do it on the PC instead:
1. `ps5_snapshot` → note the title and version (the cache is keyed by both).
2. From the `host/` folder: `python -m ps5mod.imagecache scan "48 8B ?? ?? 89" --host <IP> --pin <PIN> --verify`. The first run dumps the image (520 MB took about 86 s), later runs reuse the cache and take seconds. `--verify` checks every hit with one 16-byte live read.
3. Hits are in code. Hits in changing data are left out unless you pass `--include-data`, and are then marked snapshot: do not patch from those.
4. Turn a hit into a function: `ps5_disasm_local` on the cached dump, `ps5_scan_xrefs_local`, then Playbook C. Never use `include_image: true`.

### Playbook E: After a Crash
1. `GET /console/crash` → `signal`, `fault_addr`, `fault_module`, `fault_rip`, `fault_rva`, registers, and the report file under `/data/ps5_mod_env/crashes/`. (The WebUI Logs page shows the same.)
2. If the fault is in the game image, disassemble around `fault_rva` with `ps5_disasm_local` on a dump (`dump-eboot`) and read the instruction that faulted.
3. If you caused it (a patch, hook or plugin), remove it first: `ps5_hook_remove`, `POST /patch/rollback_all`, `POST /vfs/unapply`, `POST /plugin_hooks/clear`. Then relaunch the game and retest with `ps5_patch_probe` (auto-reverts).
4. A fault inside a Sony library usually means a bad argument you passed, not a bug in that library. A console-wide kernel panic leaves no report (the daemon dies with the console).

### Playbook F: Ship a Mod Package (files, patches, optional file redirects)
1. Build the folder `/data/mods/<id>/` with a `mod.json` (schema in `docs/MOD_PACKAGES.md`) and its files.
2. `POST /mods/validate {id}` → fix every reported conflict. `POST /mods/enable {id}` installs through a journal and rolls back by itself on any failure; `GET /mods/journal?id=` shows what happened. If the daemon was killed in the middle, `POST /mods/recover`.
3. File redirects (`vfs` entries) are applied only when the owner has set `"vfs_apply": true` in `config.json` and restarted the daemon. Never switch it on yourself. Only files the game has not opened yet can be redirected, at most 8 per game. Check `GET /vfs/status`, then confirm with `ps5_grab_screenshot`.
4. `POST /mods/disable {id}` restores every original file byte for byte. Always test disable as well as enable.

### Decision Matrix: XML Patch vs. SPRX Plugin
- **Use XML Patch (`/data/user/patches/xml_prospero/<TitleID>.xml`)** for 2–20 byte edits: 60/120 FPS unlocks, disabling Motion Blur/Vignette, FOV constants, unlocking hidden debug menus, simple `NOP` cheats.
- **Use SPRX Plugin (`/data/mods/<TitleID>/<mod>.sprx`)** for new features: custom controller button combos with debounce, HUD/menus, multi-step engine calls on the Game Thread, or custom VFS assets — zero shared `eboot.bin` code-cave collisions.
