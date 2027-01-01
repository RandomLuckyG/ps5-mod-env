# The PS5 as the target: programs, graphics, memory, speed

What a port has to deal with on the console itself. **Tested** = run by this project on firmware 13.60. Everything else comes from the documentation of the named projects, read on 2027-01-01.

**Contents:** Kinds of programs · The title folder · System facts · ASLR and kstuff · libc gaps · Memory · Graphics · Sound and input · Finding the slow part · 60 fps patch · Frame generation · Checklist

## Kinds of programs
| Kind | Started by | Good for | Limits |
|---|---|---|---|
| Payload (ELF) | elfldr, port 9021 (`ps5_send_payload`) | Small tests, tools, daemons | No own screen in the home menu; not a game process for the memory tools |
| Homebrew title (`PPSA`) | Home screen | A port with picture, sound and pad | Needs the title folder below; has fewer rights than a payload (some calls are refused) |
| PS4 title (`CUSA`) | Home screen | A PS4 game or homebrew package | PS4 rules and memory size |
| Plugin (`.sprx`) | Injected into a running game (`ps5_inject_sprx`) | Mods | Lives in the game's memory and limits |

Test a single idea as a payload (seconds), the port as a title.

## The title folder
`/data/homebrew/PPSA<5 digits>/`, shown on the home screen by a homebrew mounter such as ShadowMountPlus:
```
eboot.bin               the program
sce_sys/param.json      id, name, version
sce_sys/icon0.png       icon (also pic0.dds, pic1.dds: background)
sce_module/libc.prx
```
- `PS5_VulkanTemplate` makes such a folder: `python3 ps5/tools/new-title.py ../MyGame --title-id PPSA99121 --name "My Game"`.
- Pick an id that no installed title uses (`ps5_apps_list`).
- The console keeps icon and sound from the first time it registered the title. New icon not shown: `refresh_home`, or a restart of the console. One project saw that a new title appeared only after a restart.
- Program, game data and saves in separate places, so that a new build never touches a save.
- Upload with `ps5_sync_folder`: only changed files travel.

## System facts
- The system is based on FreeBSD 11: FreeBSD's system call numbers, structures and flags, not Linux's. `epoll`, `inotify`, `eventfd`, `/proc` do not exist; use `kqueue`, `poll`, pipes.
- CPU: 8 Zen 2 cores with 16 threads, x86-64 with AVX2; the system keeps some of it. GPU: RDNA 2 class.
- Files are case-sensitive. A title writes only to certain places: try it early and log the error number.
- **Files copied over FTP** may be readable but not writable for the game (`0x8002000d`, **tested**): let the title create what it writes to, or set the mode with `ps5_fs_chmod`.
- **Deep folders:** creating a file nine folders below `/data` failed with `0x80020016` (**tested**).
- Do not run code in a process that was only just created: the whole console went down in such a try (suspected, not proven).

## ASLR and kstuff: where the game is loaded
**ASLR** loads a program at another address at each start. Without it a game's `eboot.bin` is always at `0x400000`, and most cheats, trainers, launchers and patches are written for that address. On a jailbroken console it is **kstuff** that turns ASLR off for games. A kstuff that loads games fine can still leave ASLR on: these are two separate functions.

**What went wrong on firmware 14.xx (December 2026).** A launcher that worked on 13.60 read `00 00 00 00` where the game's code should be, for users on 14.xx. The game ran, but somewhere else.
- **Why:** up to 13.60 kstuff changes the load address with the CPU's debug registers and single steps in the kernel. On 14.xx the hypervisor does not hand that exception back to the kernel, so this way does not work, and a second one had to be written for 14.xx. The first 14.xx file, `kstuff-14xx.elf` of kstuff-ng v1.06 (2026-12-26), came without the ASLR part. The fix was merged one day later ([f4d9463](https://github.com/EchoStretch/kstuff-ng/commit/f4d9463a), "disable ASLR (0x400000) without DRs on 14.00-14.42").
- **Why it looked like something else:** the kernel answers a read of an unmapped address with zeros and no error. "All zeros" means "nothing is there", not "the game changed".

**Which kstuff** (read on 2027-01-01, not tested here on 14.xx):

| Firmware | File |
|---|---|
| 13.60 and below | The `kstuff.elf` that works on this console. No reason to change it |
| 14.00 to 14.42 | One that says ASLR is off for 14.xx: [kstuff-ng-p2k](https://github.com/Pharaoh2k/kstuff-ng-p2k/releases) 1.06.1 or newer (one file for 1.00 to 14.42), or a [kstuff-ng](https://github.com/EchoStretch/kstuff-ng/releases) release newer than v1.06. Not `kstuff-14xx.elf` of v1.06, and not kstuff-lite 1.11 (its list ends at 13.60) |

Changing it: restart the console, jailbreak, load only the new kstuff, wait for its message "FPKG patch installed successfully", then the other payloads. Check autoloaders and mounters that carry a kstuff of their own: they load the old one again.

**Recognize it in one call:** `image_base` in `GET /proc/active` (also in `ps5_snapshot`) while a game runs. `0x400000` = off. Anything else, and different after a restart of the game = ASLR is on. The firmware check writes the same as a line "ASLR of the game".

**ps5-mod-env itself does not need ASLR off.** It asks the kernel for the real address each time; offsets (`is_rva`), XML patches, hooks and pattern scans follow it. It does need a kstuff for the firmware for remote calls, hooks, breakpoints, watchpoints and plugins. An absolute address that you saved is the thing that breaks: save `RVA = address - image_base`.

**In your own launcher, plugin or port:**
- Ask for the base: payload SDK `kernel_dynlib_handle(pid, "eboot.bin", &h)`, then `kernel_dynlib_mapbase_addr(pid, h)`. Live address = base + (address in the file - `0x400000`).
- No base yet: wait. Never fall back to `0x400000`.
- Compare the bytes at the target before you write, and log base, expected bytes and found bytes. That one line tells a wrong version (other bytes) from ASLR (zeros, or a base that is not `0x400000`).
- A patch that contains absolute addresses (jump tables, `mov reg, imm64`, pointers) needs them moved too. Prefer code relative to `rip`.
- Write in the README which kstuff you tested, with version and firmware. "kstuff" alone is not enough, and a firmware in its list does not mean that every function of it works there.

## libc gaps
Functions that exist and then refuse or crash are worse than missing ones. Seen in titles: `access` refuses every path, `lstat` does not work, missing are `statvfs`, `posix_fallocate`, `utimensat`, `clock_nanosleep`, `getaddrinfo`, `memfd_create`, `open_memstream`, `regex`, `dladdr`. `mihawk-99/PS5_PayloadSDK` adds a platform library that fills them, with console tests for each statement. Without it: a file `shims.c` with your own versions, one function at a time, when the linker or a log asks for it.

Also seen: global constructors that ran in reverse order. C++ code that depends on the order then fails before `main`. Log the first line of `main` in every build.

## Memory
- **libc's own heap runs out long before the title does.** Ports take their memory from direct memory and put their own allocator on top (dlmalloc or mimalloc), connected with the linker's `--wrap=malloc` and its family.
- **One heap lock hurts** when several threads compile shaders or unpack files: one arena for each thread.
- GPU buffers are direct memory too. Count what you give to whom, in the log at start.
- Map big read-only files instead of loading them.
- **Run-time code (JIT, Lua, emulators):** memory that is writable and executable needs the console's own calls. The platform library above has an interface for it; inside a PS4 title `mmap` read and write, then `sceKernelMprotect` with execute (**tested**).
- **PS4 title:** about 5.25 GiB. A third-party way to 8 GiB exists (NeoEnabler, described by `theghostonline1/RDR2-PS5-PORT`), is experimental and can freeze the console.
- Watch growth with `ps5_perf_record` at the same place in the game, twice. One rising curve while a level loads is normal.

## Graphics
- **The common way is Vulkan:** Mesa's RADV, ported to the PS5 (`mihawk-99/PS5_Vulkan`, GPL-3.0), linked into the title because there is no system-wide loader. The screen is a `VK_KHR_display` surface: no window system. RADV needs a recent clang (one port names LLVM 22).
- Above it, what the game already speaks: Vulkan directly, DXVK (Direct3D 8 to 11), Dawn (WebGPU), mesa (OpenGL).
- **Preview on a PC first.** The Vulkan template draws the same frame on Linux and compares the pictures: you find your own errors without the console.
- **First picture:** clear the screen with one colour, then a triangle, then one texture, then the game. Each step that fails has one possible cause.
- Validation layers on the PC catch most errors that are only a black screen on the console.
- GPU fault in the log without an address: turn off half of the draws, then half of those.
- PS4 and PS5 textures are tiled. Your own port loads normal formats (BC1 to BC7, RGBA) and lets the driver tile them.
- License: GPL code in your title makes the title GPL. Plan for publishing your source.

## Sound and input
- Sound: `sceAudioOut`, 48 kHz, small blocks from a thread of its own. Cracking: that thread waits for a lock of the game.
- Input: SDL ports show each controller as a DualSense. Read it once per frame. Test with the user's pad and with the virtual one (`ps5_pad_send`).
- Button symbols: games from other consoles show their own. Replace those textures, and change them when the player remaps.
- Handle "controller disconnected" and the change of the user: both happen in normal use, and when the AI takes over the pad.

## Finding the slow part
1. **A number for each frame.** Write the frame time and the time of the main parts (logic, draw calls, waiting for the GPU) into a ring in memory, and the slow ones to the log. Averages hide stutter: look at the slowest 1 percent.
2. **Same place, same path:** `ps5_pad_macro` from the start of the game to the test place. Compare nothing else.
3. **Lower only the resolution.**
   - Faster: the GPU is the limit. Resolution scaling with FSR, smaller or fewer shadows (one port calls them the largest single saving), no MSAA, cheaper full-screen effects.
   - Same: the CPU or a wait. Time the threads. Many draws: batch them, or build commands on several threads.
4. **Stutter at new places:** shaders. Collect the pipelines while playing, keep the cache on disk, build them while loading.
5. **Stutter at loading:** read and unpack on another thread, in portions, upload to the GPU over several frames.
6. **Slow after an hour:** growing memory or heat: `ps5_perf_record` with a CSV file.
7. One change, one measurement, one line in `PORT_NOTES.md`. Undo what did not help.

Emulators and recompiled code: build the generated files with `-O2`, link-time optimization where the build survives it, and for AVX2. Turn on the recompiler's own optimizations only when the game already works.

## 60 fps patch
For a game whose code you do not have:
1. What limits it? Look for `sceVideoOutSetFlipRate` (0 = 60, 1 = 30, 2 = 20 on a 60 Hz output), a wait for two refreshes, or a float such as `0.0333333` (`89 88 08 3D`) or `30.0` (`00 00 F0 41`) near the main loop. Use a dump on the PC, not a live scan.
2. Change it with `ps5_patch_probe` (goes back by itself). Count frames: does it really draw 60, or the same picture twice?
3. Game runs twice as fast: the logic counts frames. Look for the fixed time step and halve it. One step used in several places: change each and test each.
4. Fine at first sight, wrong in detail: jump height, falling, friction (`x = x * 0.9` each frame), camera speed, cloth, particles, timers, cutscenes and sound sync, menu repeat speed. Write these down as a test list and go through it.
5. Cannot hold 60: lower the resolution first, or offer 40 on a 120 Hz screen: 25 ms instead of 16.7, and it looks much better than 30.
6. Make it switchable, and say in the description which scenes are still wrong.

Your own port: run the logic at its old rate and draw in between (interpolate the last two states). It keeps the physics right and allows any frame rate.

## Frame generation
Makes pictures between two real ones. It does not reduce the delay of the controls, it adds some. Table of projects: `porting.md`.
- Base first: a stable 30 (better 40) or 60. Uneven input gives uneven output.
- Best quality needs motion vectors and depth from the game. Without them (optical flow only) edges and the HUD smear.
- The HUD is taken from the real picture or drawn afterwards.
- It costs GPU time and memory: a game that is already at the GPU's limit can get slower.
- Show it as an option, off or on with one button, and measure the real frame rate separately.

## Checklist before you call it done
- [ ] Starts from the home screen three times in a row, also after a restart of the console
- [ ] New game, save, close, load
- [ ] One hour without growing memory (`ps5_perf_record`) and without a crash report (`GET /console/crash`)
- [ ] Rest mode and back; controller off and on
- [ ] Closing the game leaves nothing behind: `GET /console/status` says `exit`, not `crash`
- [ ] The log has no private data, the release has no game files, licenses and sources are named
- [ ] The README says: firmware and console it was tested on, what does not work, how to report
