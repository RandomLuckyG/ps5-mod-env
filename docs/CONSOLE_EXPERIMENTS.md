# Part 2 console experiments (Gate 2 material)

**Nothing here is approved.** Each experiment needs the owner's go for its exact steps. Stormboy first. Every experiment stops at the first
failure, hang or crash; no retry, redeploy or reboot; logs are collected; the IP and PIN are never written anywhere.
"Code needed" says what must be written on the PC before the experiment can run.

## Common setup
- Part 1 console session finished and its results recorded (`TODO.md`, `PLAN.md`).
- Deploy only an ELF whose SHA-256 was recorded and approved. Part 2 experiments that need new daemon code use a different ELF than Part 1.
- Back up the saves of the test title first (`POST /save/backup`), and note the firmware version.

## 6. Challenge-response login (lowest risk)
- **Code needed:** none; built on branch `part2-limitations` (needs its own ELF).
- **Steps:** deploy that ELF; `python host/tests/console_session.py challenge`.
- **Risk:** very low (read-only calls). A bug could lock access for 60 s; old PIN login is unchanged.
- **Undo:** redeploy the Part 1 ELF. Nothing is stored on the console.
- **Pass:** nonce issued, signed call accepted, replay 401, old PIN call still works.

## 4. Crash address (signal handler inside the game)
- **Code needed:** SDK plugin that installs `sigaction` for SIGILL/SIGSEGV/SIGBUS, writes `rip`, `rsp`, the fault address and the registers to `plugin_logs`, then restores and re-raises. Not written yet.
- **Steps:** load the plugin into Stormboy; arm the known bad hook (`ud2` trampoline, as in Part 1 item 12); let the game die; read the log and the daemon's crash report.
- **Risk:** the game crashes on purpose (as in the earlier test); a bug in the handler could hang instead of dying. Saves are backed up first.
- **Undo:** restart the game; the plugin dies with the process; remove the hook entry.
- **Pass:** log shows `rip` inside the trampoline page and the game still dies with the same signal.

## 3. Direct memory read from inside the game
- **Code needed:** plugin function that reads N bytes (<= 4 KB) at an address after checking the page protection from the VM map; timeout via a watchdog thread. Not written yet.
- **Steps:** pick one readable direct-memory page from `/proc/maps`; read 16 bytes, then 4 KB; log; no writes.
- **Risk:** the earlier concern was console stalls on direct memory. A stall means the stop-and-report rule applies; a reboot would then be needed (owner's decision).
- **Undo:** unload by restarting the game.
- **Pass:** bytes returned inside the timeout, game and daemon still answer.

## 1. Large executable image dump + PC scan
- **Code needed:** host-side cache keyed by title + version, automatic dump on first use, scan on the PC. Not written yet (PC work).
- **Steps:** on a small title first: dump the image once over FTP/HTTP (hundreds of MB), hash a second dump, scan a known pattern on the PC, confirm the address with a 16-byte `/mem/read`.
- **Risk:** long transfer; reading the image uses the kernel path (the same path that stalled once). Time limits apply.
- **Undo:** delete the cache folder on the PC; nothing is written on the console except temporary reads.
- **Pass:** identical hashes, the pattern found at the expected address.

## 2. VFS: does the game read a CHANGED file
- **Code needed:** hook on libkernel `open` with a path table (extends the existing path-swap detour); rollback that removes the hook and the table. Not written yet.
- **Steps:** a game that reads a small text/UI file at start; make a copy with a harmless, visible change; redirect; start the game; look at the screen; remove the hook; restart; the change must be gone.
- **Risk:** the game may crash on the hook (the plain swap survived once on one title). Saves backed up first.
- **Undo:** `/hook/remove`, delete the copy, restart the game.
- **Pass:** the change is visible with the hook and gone without it.

## 5. SDK hooks (permission design first)
No experiment and no code until the design is shown and approved: a `capabilities` list in the plugin manifest (for example `hook:libkernel:open`),
enabled per plugin by the owner, installed and removed by the daemon, refused for system processes, always logged.
