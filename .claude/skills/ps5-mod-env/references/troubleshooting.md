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
| `E_CHECK_FAILED`, or everything fails on an untested firmware | The log (`GET /tester/report`) names the likely cause of each failed line: memory, process list, VM map = no right kernel offsets for this firmware in the release; remote call, private page = kstuff on this console, not the release |
| `E_FIRMWARE_MISMATCH` | The user gave another firmware than the console reports. Call again with the one it reports |
| `E_PATH_FORBIDDEN` | Writing is allowed only under `/data/` and `/mnt/usb0/` |
| Presses change nothing in the picture | Is the picture `fresh`? Then close the pad, close the game, open the pad, launch the game |
| The daemon stops answering during a scan | No retry loop. Wait; if it stays silent the user has to restart the console. Next time search a dump |
| A mod broke the game | `POST /patch/rollback_all`, `POST /mods/disable`, `POST /vfs/unapply`, `POST /plugin_hooks/clear`, then relaunch |

What the project cannot do yet is in `LIMITATIONS.md` of the repository.
