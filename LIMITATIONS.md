# Open limitations

What is still **not fixed, not proven, or limited by design** in release 1.3.0 and the 1.3.1, 1.3.2 and 1.3.3 betas. Everything else from the old list was fixed and passed on a
console; its evidence is in [docs/FIXED_LIMITATIONS.md](docs/FIXED_LIMITATIONS.md) and the CHANGELOG.
Evidence comes from console sessions on Stormboy (CUSA14233) and Wukong (PPSA23226), firmware 13.60, one console. Nothing here has been tried on another firmware.

Status words: **by design** (will not change), **not possible** (explained), **untested** (built, no console run), **partial** (works with the limit written down).

| # | Limit | Status | What would close it |
|---|---|---|---|
| 1 | A whole-console kernel panic produces no crash report | not possible | The daemon dies with the console, so nothing is left to write the report. `ps5_klog_record` keeps the log on the PC up to about a second before; no panic has been caught with it yet. |
| 2 | Plugin hooks only support "return this constant" (`ret_int`) | partial | A general detour from a plugin: the daemon would have to accept plugin code addresses, a larger and riskier feature. |
| 3 | Plugin hooks: 64-hook limit and 10 requests per tick | untested on a console (unit tests only) | Install 64 hooks on a game and remove them again. |
| 4 | VFS redirects only affect files the game has not opened yet; the hook goes in within seconds of the start; at most 8 redirects; one game at a time | partial, opt-in | Starting the game suspended so the hook is in place before the first `open`. This setup (elfldr + kstuff) does not offer it. |
| 5 | Direct (DEVICE) memory: about 5 KB/s, 1 MiB per call | partial | One larger request per page instead of 4 KB per file round trip. |
| 6 | A DEVICE page whose read really stalls was never met | untested | Only the host timeout path ran on a console (no plugin answering). A stalled read would hang only the plugin thread until the game closes; the host never retries. |
| 7 | Image cache: a writable+executable (RWX) block counts as code; a dump taken while a large game is loading may be incomplete | partial | A dump taken in the first second of Stormboy (PS4, 23 MB) was complete: only data pages and one other page differed 20 s later. A large PS5 title was not compared. Live scans of images over 32 MB stay refused on purpose (the PC cache is the way). |
| 8 | The default login sends the PIN in clear text over HTTP (and a recorded challenge still allows an offline guess of a 6-digit PIN) | by design (compatibility) | Turn on `auth_secret` + `require_challenge` (strong secret in `config.json`). Ordinary FTP clients cannot do the challenge login, so FTP stays exempt unless `ftp_require_challenge`. |
| 9 | Network watch: a long outage (minutes) and the "daemon stops answering on its own port" case were never run. Switching to another network was tested twice (the daemon logged "reopening the servers" and HTTP and FTP answered at the new address) | partly tested | Switch the console's network off for about two minutes with the daemon running; the second case cannot be caused on purpose. |
| 10 | A game process stuck after `/console/kill` and `E_LOADER_NOT_READY` seen once or twice | likely cause fixed, never reproduced | The alive check counted a zombie as alive; it now uses the process state, kill waits and escalates. If it happens again: note `GET /logs`, `GET /proc/active` and the process state in the error text. |
| 11 | The page-protection fallback of the memory reader (execute-only pages) never ran on a console | unproven | The normal kernel read always succeeded first. Reading 33 execute-only mappings left their protection unchanged. |
| 13 | Firmware and consoles: everything was tested on firmware 13.60, one console, two games. The 1.3.1, 1.3.2 and 1.3.3 betas (newer SDK) also passed on 13.60. Its offsets for firmware 14.23, 14.40 and 14.42 have not been run | untested elsewhere | Outside testers on other firmware versions and titles: send `ps5_mod_env_tester.elf`, follow the on-screen messages and report with the firmware report form. Firmware 14.xx also needs a kstuff build that supports it. |
| 14 | Lua scripting | postponed | `docs/LUA_DESIGN.md` (design only, no runtime). |
| 15 | The whole console went down once (2026-12-31) while a 1.3.1 beta daemon was being replaced after many memory tests | cause not proven | 1.3.2 puts all kernel access behind one lock and does not exit in the middle of it; 4 replacements after that passed. Save your game and close it before you replace the daemon. |
| 16 | Virtual controller: taking over a wireless pad and giving it back with the PS button works (tested). Not tested: a pad on a USB cable, and PS pressed in the middle of a macro | partly tested | Press PS during a macro: it has to stop with `E_USER_HAS_PAD`. A test with a cable is not planned. |
| 17 | `POST /console/refresh_home` removes what other homebrew put into the home screen (seen: an added icon was gone) until it is loaded again | by design | Load that homebrew again. |
| 18 | `ps5_port_check` only reads files. Its advice for PS1, PS2, PS3, Xbox 360 and N64 games comes from the named projects, this project has not ported one | partial | Reports from people who did it. |

## Not tested yet, and why
| What | Why not |
|---|---|
| Live reads of direct (DEVICE) memory in bulk, and an emulator's memory on the console | **Has hung the console.** Kept for the very end; `ps5_guest_ram` (save states on the PC) does the emulator part without the risk |
| Live pattern scan of a large image (`include_image` over 32 MB) | **Has hung the daemon and the game once.** The PC cache does the same job |
| 64 plugin hooks at once (row 3) | Writes into a running game's code 128 times. Never tried; a mistake crashes the game or the console. Not urgent: nobody needs 64 hooks today |
| Snapshot scan over 64 MB | Hundreds of MB through the kernel path that stalled before. Never tried, not urgent |
| Daemon killed in the middle of a large mod copy | The console went down once while a daemon was replaced (row 15). The recovery itself is unit-tested |
| Long network outage (row 9), PS pressed during a macro (row 16) | Need a person at the console |
| `ps5_guest_ram` with real PS1, PSP and N64 save states; a cheat switched on in an emulator | Need a game that the owner has in an emulator. Tested with made-up states of each format |
| `ps5_port_check` with a real PS3 or Xbox 360 game | No such game on the PC. The file formats are tested |
| A hook written while a game thread is inside exactly those bytes | The retry for that moment has no console test. Provoking it means writing into running code until it hits: a mistake crashes the game. The bookkeeping is unit-tested, and 30 cycles on private pages passed |
| ASLR on (firmware 14.xx with a kstuff that leaves it on), and a kstuff without debug registers | No 14.xx console. The daemon reads the real address and no longer falls back to `0x400000`; the address code is unit-tested. Whether hardware watchpoints work there is not known |
| Anything on a firmware other than 13.60, or a third game | One console. Outside testers are needed (row 13) |

## Rules that stay
One game at a time with kstuff + shadowmount+ (close the game and wait for `E_NO_ACTIVE_GAME` before launching another). Memory tools one at a time on a game. Back up saves first. Single-player and offline use.

## Details for everyday use

- **One game at a time (kstuff + shadowmount+ setups).** Never launch a second title while another runs: `POST /console/launch` then fails with `sceLncUtilLaunchApp rc=0x80940010` and the running game is closed. To switch titles: `GET /proc/active`, close with `POST /console/kill`, wait for `E_NO_ACTIVE_GAME`, then `POST /console/launch`.
- **Large memory areas.** Games keep most data in direct memory (VM type `DEVICE`, several GB). A stalled read can hang the console, so scans skip it by default (`include_device: true` is only for small titles) and `/mem/read` refuses those pages unless `allow_device: true`. A live AOB scan does not read executable images over 32 MB: dump once and scan on the PC with `python -m ps5mod.imagecache scan "48 8B ?? 89" --verify` (caches by title + version, checks each hit live with a 16-byte read; hits in changing data need `--include-data` and are marked snapshot), or pass a `start` / `end` window. `include_image: true` is not stable: avoid it.
- **Direct memory reads** are possible from inside the game with the read-only plugin: `ps5mod.dmread.read_direct` (up to 4 KB) and `read_direct_range` (up to 1 MiB, about 5 KB/s); build it with `make -C sdk experiments`.
- **Snapshot scans** default to a 64 MB cap (`snapshot_cap_mb`, hard max 2 GB; larger caps were never run on a console), stop after `time_limit_s` (default 60 s, max 600 s) and can be cancelled with `/scan/reset`. A kernel read that blocks forever cannot be interrupted from user space: the limit and cancel act between chunks.
- **VFS redirects: OFF by default** (`"vfs_apply": true` in `/data/ps5_mod_env/config.json`, then restart the daemon). A hook on libkernel `open` is installed within seconds of a game starting and applies the redirects of enabled mod packages and manual `/vfs/add` entries; disabling the mod (or `POST /vfs/unapply`) restores the original bytes (`GET /vfs/status`, `POST /vfs/apply`). Verified on Stormboy: a redirected texture changed the level and the original came back after disable. Limits: only files the game has not opened yet (the game keeps files open), up to 8 redirects per game, one game at a time, close the game before restarting the daemon.
- **Plugin hooks: OFF by default** (`"plugin_hooks": true`). A plugin asks the daemon to make a function return a constant (`ps5mod_hook_ret_int`, `ps5mod_hook_remove`); the daemon applies it only for processes it injected into, only inside the game image, at most 64 hooks per plugin, and drops them when the game exits (`GET /plugin_hooks/status`, `POST /plugin_hooks/clear`). Call it from the plugin's own thread, not from `module_start`. Details: `docs/SDK_DESIGN.md`.
- **Crash reports** come from the kernel's own crash dump (signal or exception, fault address, registers, backtrace, modules; `GET /console/crash`). A console-wide kernel panic cannot be reported.
- **Hooks:** the trampoline displaces whole instructions and refuses RIP-relative or relative-branch prologues (`E_HOOK_UNSAFE_PROLOGUE`); hooks are written while the game's threads are stopped (needs kstuff; without it the write happens without stopping them, with a warning in the log); code the small decoder does not know is refused (`E_HOOK_UNKNOWN_PROLOGUE`) unless you send `allow_unknown_prologue: true`, which keeps the old 14-byte copy with a warning in the log and can crash the game.
- **Plugins:** injected by manual mapping; imports must come from `libkernel`. `mmap(PROT_EXEC)` inside a plugin gives non-executable pages; use a static array in the plugin (the whole image is a private RWX mapping) or `/exec/alloc_cave`. File logs work because the daemon creates `/data/ps5_mod_env/plugin_logs` at start.
- **Virtual controller:** the first `open` creates the device and the console assigns it to the current user (it may show its "who is using this controller" screen; the daemon presses Cross on it by itself). It stays connected until you call `close` or nothing was pressed for 10 minutes.
- **Firmware:** everything above was verified on firmware 13.60 only. See [docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md) and the tester ELF.
