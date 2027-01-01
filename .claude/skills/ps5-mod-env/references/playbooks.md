# Playbooks

Every playbook starts with `ps5_snapshot` (title, version, pid). Memory tools one at a time. Endpoints without a tool (`GET /...`, `POST /...`): call them with `ps5_api`; `ps5_capabilities` lists them.

## Find a value and make a patch
1. Narrow it down with `POST /scan/value` with `mode` and `type`: a number you can see on screen starts with `new_exact` and goes on with `exact`; a bar without a number starts with `unknown` (type `f32` is likely). Then `decreased` / `increased` / `changed` / `unchanged`, changing the value in the game with the virtual controller between scans.
2. `ps5_investigate(addr, watch_ms=3000)`: which code reads or writes it. Trigger the value during the watch.
3. `ps5_assemble_patch` (`nop`, `ret_true`, `ret_false`, `ret_int`, `ret_float`) for the bytes.
4. `ps5_patch_probe` with `orig_hex` and `probe_ms` 5000: it reverts by itself. Take a screenshot while it is active.
5. Works: save it with `ps5_profile_update`, export with `ps5_convert_patch` (XML, JSON, .shn, .mc4) or `ps5_export_ct`.

A heap address changes at the next start. Keep a static pointer chain (`ps5_scan_pointer_chain`) or patch the code. `POST /patch/rollback_all` undoes the patches. If the game closes in between: save `GET /console/crash`, relaunch once, start at step 1 (the pid and heap addresses are new).

## Use an existing patch file
`ps5_xml_patches` with `list`, then `apply` with chosen `names`. Some patches are alternatives (60 / 40 FPS): never apply all blindly. Only patches of the running game version fit.

## Understand a struct
`ps5_dissect_struct(addr, size=512)`, do one thing in the game, then again with `diff_prev=true`: only the changed offsets.

## Find a function, then call or hook it
1. Dump once: `python host/ps5_ai_bridge.py --host <PS5_IP> dump-eboot`. Search the dump on the PC: `ps5_scan_xrefs_local`, `ps5_disasm_local`. Never live-scan an image over 32 MB.
2. Names from Ghidra or IDA: `ps5_import_symbols`.
3. Simple override: `ps5_hook_install` with `ret_int` or `ret_float`. Undo with `ps5_hook_remove`.

## Write a plugin (SPRX)
1. `ps5_gen_header`, `ps5_scaffold_sprx`, build.
2. `ps5_verify_sprx` before every injection: zero unresolved imports.
3. The game must be past its first screen (`E_LOADER_NOT_READY` otherwise), then `ps5_inject_sprx`.
4. `mmap` gives no executable pages. Use a static array inside the plugin or `/exec/alloc_cave`.
5. Give the plugin its own log under `/data/` and copy it before every relaunch.

## Port or debug a game: the loop
0. A new port: `ps5_port_check` on the game's folder, program, disc image or source code. It says what it is (PS1, PS2, PS3, PS4, Xbox 360, N64, PC ...), what it needs, which ways to the PS5 exist and how such a game is modded. Then read `porting.md` next to this file.
1. Once: register the port's log with `POST /crash/logs {title_id, paths}`.
2. Upload what changed: `ps5_sync_folder` (`ps5_ftp_transfer` for one file).
3. `ps5_game_restart`: crash report kept, closed, launched, watched, picture.
4. `ps5_pad_macro` to the place you test, `ps5_wait_event` for the log line or the crash.
5. Crash: `GET /console/crash` has the module, the fault address, registers, the log lines before it and the folder with the saved log; match them with your symbols.
6. Speed and memory: `ps5_perf_record` at the same place before and after the change.
7. Change one thing, go back to 2. Write down what each run showed, and do not run the same test twice.

## Controller
`ps5_pad_send` / `ps5_pad_and_see` take a bit mask: Create 0x1, Options 0x8, Up 0x10, Right 0x20, Down 0x40, Left 0x80, L1 0x400, R1 0x800, Triangle 0x1000, Circle 0x2000, Cross 0x4000, Square 0x8000. Create held 1200 ms takes a screenshot.
