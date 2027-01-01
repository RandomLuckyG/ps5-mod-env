# Troubleshooting

| What you see | Cause and what to do |
|---|---|
| `/health` does not answer after sending the ELF | It takes about 50 seconds. After a console restart the jailbreak and the ELF are gone: load both again |
| `E_LOADER_UNREACHABLE` | Console off, wrong address, not jailbroken, or no elfldr on port 9021 |
| `E_UNAUTHORIZED` | Wrong PIN. Five tries lock the address for 60 seconds: ask, do not guess |
| `E_NO_ACTIVE_GAME` | No game runs. After you closed one this is the answer you wait for before a launch |
| Launch fails with `0x80940010` or `0x8094000c` | A title already runs or is coming up. Do not launch again; watch `ps5_snapshot` for a few seconds |
| `E_LOADER_NOT_READY` | The game is still starting. Wait for its first screen, try once more |
| Memory reads work, hooks, remote calls and plugins fail | kstuff is missing or does not support this firmware |
| A cheat, trainer or launcher finds `00 00 00 00` or "unexpected code", mostly on firmware 14.xx | ASLR is on. `image_base` in `GET /proc/active` is not `0x400000`. Load a kstuff that turns it off on this firmware: `ps5-target.md`, "ASLR and kstuff". The tools here work either way with offsets (`is_rva`) |
| `E_NO_IMAGE_BASE` | The game is still starting. Nothing was written; try again |
| `E_CHECK_FAILED`, or everything fails on an untested firmware | The log (`GET /tester/report`) names the likely cause of each failed line: memory, process list, VM map = no right kernel offsets for this firmware in the release; remote call, private page = kstuff on this console, not the release |
| `E_FIRMWARE_MISMATCH` | The user gave another firmware than the console reports. Call again with the one it reports |
| `E_PATH_FORBIDDEN` | Writing is allowed only under `/data/` and `/mnt/usb0/` |
| Presses change nothing in the picture | `ps5_pad_control reset` once. Still nothing: `ps5_game_restart`, so that the game starts with the pad connected |
| Two controllers show up, or the user's pad and the virtual one fight | `ps5_pad_control status`, then `reset`. Never open a second one |
| `E_USER_HAS_PAD` | The user pressed PS on the real controller. Stop pressing and say so |
| `E_CONSOLE_UNREACHABLE` | Three requests got no answer. `daemon_gone`: install the daemon. `connection_refused`: the console restarted, the jailbreak has to be loaded. `console_lost`: off, rest mode, crashed or another address. Tell the user, stop trying |
| The whole console went down | `ps5_klog_record read`: the last lines before it. No crash report exists for this |
| `Unknown endpoint` | The hint names similar ones and the daemon's version: an older daemon does not have the newer endpoints |
| A launch was refused because another title runs, and later the refused one starts by itself | Seen on a console: it came up when the other title was closed. Check `game` before you launch again |
| The daemon stops answering during a scan | No retry loop. Wait; if it stays silent the user has to restart the console. Next time search a dump |
| A mod broke the game | `POST /patch/rollback_all`, `POST /mods/disable`, `POST /vfs/unapply`, `POST /plugin_hooks/clear`, then relaunch |

What the project cannot do yet is in `LIMITATIONS.md` of the repository.
