# Open limitations

What is still **not fixed, not proven, or limited by design** in release 1.3.0 and the 1.3.1 beta. Everything else from the old list was fixed and passed on a
console; its evidence is in [docs/FIXED_LIMITATIONS.md](docs/FIXED_LIMITATIONS.md) and the CHANGELOG.
Evidence comes from console sessions on Stormboy (CUSA14233) and Wukong (PPSA23226), firmware 13.60, one console. Nothing here has been tried on another firmware.

Status words: **by design** (will not change), **not possible** (explained), **untested** (built, no console run), **partial** (works with the limit written down).

| # | Limit | Status | What would close it |
|---|---|---|---|
| 1 | A whole-console kernel panic produces no crash report | not possible | The daemon dies with the console, so nothing is left to write the report. The next start could read a saved klog, but the kernel does not keep one. |
| 2 | Plugin hooks only support "return this constant" (`ret_int`) | partial | A general detour from a plugin: the daemon would have to accept plugin code addresses, a larger and riskier feature. |
| 3 | Plugin hooks: 64-hook limit and 10 requests per tick | untested on a console (unit tests only) | Install 64 hooks on a game and remove them again. |
| 4 | VFS redirects only affect files the game has not opened yet; the hook goes in within seconds of the start; at most 8 redirects; one game at a time | partial, opt-in | Starting the game suspended so the hook is in place before the first `open`. This setup (elfldr + kstuff) does not offer it. |
| 5 | Direct (DEVICE) memory: about 5 KB/s, 1 MiB per call | partial | One larger request per page instead of 4 KB per file round trip. |
| 6 | A DEVICE page whose read really stalls was never met | untested | Only the host timeout path ran on a console (no plugin answering). A stalled read would hang only the plugin thread until the game closes; the host never retries. |
| 7 | Image cache: a writable+executable (RWX) block counts as code; a dump taken while the game is loading may be incomplete | partial | Compare a dump taken during loading with a later one. Live scans of images over 32 MB stay refused on purpose (the PC cache is the way). |
| 8 | The default login sends the PIN in clear text over HTTP (and a recorded challenge still allows an offline guess of a 6-digit PIN) | by design (compatibility) | Turn on `auth_secret` + `require_challenge` (strong secret in `config.json`). Ordinary FTP clients cannot do the challenge login, so FTP stays exempt unless `ftp_require_challenge`. |
| 9 | Network watch: a long outage (minutes) and the "daemon stops answering on its own port" case were never run. Switching to another network was tested twice (the daemon logged "reopening the servers" and HTTP and FTP answered at the new address) | partly tested | Switch the console's network off for about two minutes with the daemon running; the second case cannot be caused on purpose. |
| 10 | A game process stuck after `/console/kill` and `E_LOADER_NOT_READY` seen once or twice | likely cause fixed, never reproduced | The alive check counted a zombie as alive; it now uses the process state, kill waits and escalates. If it happens again: note `GET /logs`, `GET /proc/active` and the process state in the error text. |
| 11 | The page-protection fallback of the memory reader (execute-only pages) never ran on a console | unproven | The normal kernel read always succeeded first. Reading 33 execute-only mappings left their protection unchanged. |
| 13 | Firmware and consoles: everything was tested on firmware 13.60, one console, two games. The 1.3.1 beta (newer SDK) also passed on 13.60. Its offsets for firmware 14.23, 14.40 and 14.42 have not been run | untested elsewhere | Outside testers on other firmware versions and titles: send `ps5_mod_env_tester.elf`, follow the on-screen messages and report with the firmware report form. Firmware 14.xx also needs a kstuff build that supports it. |
| 14 | Lua scripting | postponed | `docs/LUA_DESIGN.md` (design only, no runtime). |

## Rules that stay
One game at a time with kstuff + shadowmount+ (close the game and wait for `E_NO_ACTIVE_GAME` before launching another). Memory tools one at a time on a game. Back up saves first. Single-player and offline use.
