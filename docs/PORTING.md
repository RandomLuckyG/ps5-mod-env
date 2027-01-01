# Porting a game to the PS5

ps5-mod-env does not port a game for you. It is the workbench: it says what a game needs, gets files onto the console quickly, starts and restarts the game, shows the picture, presses buttons, measures, and keeps the log and the crash report when something goes wrong. The same tools are there for the mods afterwards. Use games you own, and never publish their files.

Made for working with an AI agent: the plugin's skill has the detailed knowledge in [porting.md](../.claude/skills/ps5-mod-env/references/porting.md): tools for each console, libraries for the PS5, 60 fps, frame generation, and how the agent looks up what is missing. Two pages go deep: [the old consoles](../.claude/skills/ps5-mod-env/references/consoles.md) (PS1, PS2, PS3, PS4, Xbox 360, N64, PC, decompiling) and [the PS5 as the target](../.claude/skills/ps5-mod-env/references/ps5-target.md) (title folder, memory, Vulkan, finding the slow part, 60 fps, checklist).

**Only want to play or mod an old game?** The PS5 itself runs only PS4 and PS5 titles; an emulator takes minutes, a port months: [emulators.md](../.claude/skills/ps5-mod-env/references/emulators.md) (which one, folders, settings, patches, making a cheat from save states).

Everything here marked *(not tested here)* comes from the projects it names, not from a test of this project.

## The tools, in the order of a port

| Step | Tool |
|---|---|
| What is it, what does it need, which way fits | `ps5_port_check` (a folder, a program, source code or a disc image on the PC) |
| Copy only what changed | `ps5_sync_folder`, one file: `ps5_ftp_transfer` |
| Run a payload and see what it prints | `ps5_send_payload` with `output_seconds` |
| Close, start again, watch, look | `ps5_game_restart` |
| Play to the same place every time | `ps5_pad_macro` (store it once, run it by name) |
| Wait for a line in the log or a crash | `ps5_wait_event` |
| Keep the game's own log with a crash | `POST /crash/logs {"title_id": "...", "paths": ["/data/my_port/log.txt"]}` |
| Last lines when the whole console goes down | `ps5_klog_record` (starts by itself) |
| Memory growth and temperature | `ps5_perf_record` |

## Ways to the PS5, by where the game comes from

`ps5_port_check` recognizes these by the files and prints the same advice.

| From | Ways | Good to know |
|---|---|---|
| **PS4** | Runs on the PS5 itself as a `CUSA` title | No rebuild: plugin or patches. All tools of this project work on it |
| **PS3** | [ps3recomp](https://github.com/sp00nznet/ps3recomp) (to C++), source code from a decompilation, or an emulator | PowerPC plus SPU, big-endian. The SPU code is the hard part |
| **PS2** | Emulator, decompilation, or [PS2Recomp](https://github.com/ran-j/PS2Recomp) (MIPS to C++, early stage) | Little-endian, 32 MB RAM |
| **PS1** | [psxrecomp](https://github.com/RetroPortingToolKit/psxrecomp) (to C, beta), source code from a decompilation, or an emulator | Little-endian, 2 MB RAM |
| **Xbox 360** | [ReXGlue](https://github.com/rexglue/rexglue-sdk) or [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (PowerPC to C++), or an emulator | Big-endian. Shaders need a translation too |
| **Nintendo 64** | [N64Recomp](https://github.com/N64Recomp/N64Recomp) (MIPS to C), source code from a decompilation, or an emulator | Big-endian |
| **PC** | Source code, or a Windows compatibility layer made for the PS5 | Same kind of CPU, other system and graphics |

A recompiler translates the game's code. It does not give you a finished game: graphics, sound, input, files and timing of the old console still have to be written or taken from a runtime, and each game needs its own fixes.

Building blocks for the PS5 side: [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), its [package recipes](https://github.com/ps5-payload-dev/pacbrew-repo) (SDL2, mesa, OpenAL, ffmpeg and about 100 more), and [PS5_VulkanTemplate](https://github.com/mihawk-99/PS5_VulkanTemplate) for Vulkan *(not tested here; look at the license of each before you ship it)*.

## Mods for a ported game

Mods in general (which kind, tools for Unity, Unreal and other engines, what goes wrong): [modding.md](../.claude/skills/ps5-mod-env/references/modding.md).

- **PS4 title:** patches, hooks, plugins and replacement files, as for any other game here.
- **Your own port:** build a folder for replacement files into it (look in `/data/<port>/mods/` first, then in the game's files). That is easier than patching it later.
- **In an emulator:** the old console's memory is one block inside the emulator's process, so an address in a cheat list is an offset into that block. Look first for the emulator's own cheats and texture packs.
- **Xbox 360, PS3 and N64 games keep their numbers big-endian**, also after recompiling. 100 as a 32-bit number is `00 00 00 64`: search for the bytes (`ps5_scan_aob`), `POST /scan/value` looks for `64 00 00 00`.
- The memory tools accept only `CUSA` and `PPSA` game processes. A port that runs as a plain payload is not one of them.

## 60 fps, CPU, GPU and memory

Measure first, change one thing, measure again at the same place in the game (`ps5_pad_macro` gets you there, `ps5_perf_record` shows memory and heat). Frame times are not available from outside yet: write them to the game's own log.

- **Frame limit.** Many console games wait for a fixed number of screen refreshes, or hold a target time in their settings. Raising it is the start of a 60 fps patch. Then check what was tied to the frame rate: physics, animation, timers, jump height. In one port the jumps were wrong at 60 fps until their time step was corrected.
- **PS4 games** may have a PS4 Pro mode with higher clocks and more memory. Whether the PS5 uses it depends on the game and on how it is started *(not tested here)*.
- **CPU-bound or GPU-bound?** Lower only the resolution. The frame time improves: the GPU was the limit. It stays: look at the CPU, loading and locks.
- **Stutter** is usually work in the middle of a frame: shader compiling, file reading, decompression, allocations. Do it while loading or on another thread, and keep the result.
- **Frame generation** makes the picture smoother, adds delay and does not make the game itself faster. It also costs GPU time. Projects: [ps5-fgng](https://github.com/Swordpdf/ps5-fgng), [LPZ-Framegen](https://github.com/Lilpez/LPZ-Framegen), [ps5-fsr-framegen](https://github.com/Darkatek7/ps5-fsr-framegen), [PS5_MihawkGen](https://github.com/mihawk-99/PS5_MihawkGen) *(not tested here)*.
- **More memory for a PS4 game:** about 5.25 GiB is normal; a third-party way to 8 GiB exists, is experimental, and can freeze the console *(not tested here)*.
- **Memory.** Load big files with a read-only file mapping and release what the last level used. Growth in one short run proves no leak; the same place reached twice with more memory does.

## Lessons from real work on a console (firmware 13.60)

- **Run-time code in a PS4 title:** `mmap` with read, write and execute silently drops execute. `mmap` with read and write and then `sceKernelMprotect` with execute worked.
- **Files copied over FTP** could be read but not written by the game (`0x8002000d`). Let the game create the files it writes to, or change the mode with `ps5_fs_chmod`. A rename keeps the owner, so moving a save aside and back is safe.
- **Deep folders:** creating a file nine folders below `/data` failed with `0x80020016`. Keep the tree flat.
- **Do not run code in a process that was only just created.** The whole console went down during such a try (main suspect, not proven). Wait until the game's modules are loaded.
- **A log line is no proof.** A log said the level was loaded while the loading screen was still up. Confirm with a screenshot.
- **How did it end?** Look at `GET /console/status` (`last_run.reason`, `last_crash_id`), not only at the log.
- **Build with the newest SDK source.** A port was released that did not run on firmware 14.42, because the SDK release it used had no offsets for it. `python tools/sdk_check.py --sdk <folder>` compares yours with the newest one.
- **Copy the log before every start.** Most games and plugins overwrite it.
