# The old consoles in depth

The PS5 runs only PS4 and PS5 titles itself: every other game needs an emulator (`emulators.md`, minutes) or a port (this page, months). One section for each console a game can come from. Read `porting.md` first, then only the section you need. Facts about the tools come from their own documentation, read on 2027-01-01; this project has not run them. Before you start, look at the tool's current README: most of them change weekly.

**Contents:** How recompiling works · PS1 · PS2 · PS3 · PS4 · Xbox 360 · Nintendo 64 · PC · Decompiling

## How recompiling works (all consoles)
A static recompiler reads the old program once and writes C or C++. The translation is literal: one instruction becomes one statement on a register structure.

```c
// MIPS: addiu $r4, $r4, 0x20
ctx->r4 = ADD32(ctx->r4, 0x20);
```

What follows from that:
- **The result is not readable source.** Names, types and structure are gone. To understand a function you still use Ghidra.
- **It needs a runtime**: memory of the old console, its system calls, graphics, sound, input, saves. Some tools ship one (N64ModernRuntime, psxrecomp, ps3recomp, ReXGlue), some do not (XenonRecomp says plainly that making the game work is yours).
- **Memory keeps the old layout and byte order.** Pointers inside the game are 32-bit offsets into one block. A structure dumped from that block looks as it did on the old console.
- **The hard part is finding all functions.** Code that is only reached through a pointer, a jump table or a loaded overlay is missed. Signs: "unregistered function at guest address", a jump to zero, a hang right after a level starts. Cure: add the address to the configuration and generate again. This repeats many times; script it.
- **Never edit the generated files.** They are made again with every run. Changes go into the configuration (stubs, skipped functions, single patched instructions) or into your own C functions that replace generated ones.
- **Replace a function:** N64Recomp can write patches as a separate output; the linker takes the first definition it finds, so your version goes before the library with the original. XenonRecomp defines its functions so that they can be overridden. PS2Recomp has overrides by address, for one exact build of the game.

Order of work that keeps you moving:
1. The unchanged game on the PC with the tool's own runtime. No PS5 yet: a PC shows errors faster.
2. Boot to the first picture, with unknown system calls answered by a stub that only logs its name.
3. Input, saves, sound, whole game playable on the PC.
4. Swap the platform layer for the PS5 (`ps5-target.md`): window, pad, sound, files, threads.
5. Speed, then mods.

Skipping step 1 is the usual mistake: an error can then come from the recompiler, the runtime or the PS5, and you cannot tell which.

## PS1
| | |
|---|---|
| CPU, memory | MIPS R3000A, 33.9 MHz, little-endian, 2 MB main memory, 1 MB video memory |
| Graphics, sound | No depth buffer, whole-number vertex positions (the cause of the shaking polygons), GTE for 3D maths, SPU with 24 voices |
| Program | `PS-X EXE` on the disc, named in `SYSTEM.CNF` (`BOOT = cdrom:\...`) |

- **psxrecomp** (`RetroPortingToolKit/psxrecomp`, beta): MIPS to C, with a shared runtime for the PS1 hardware. It can use the open OpenBIOS, so no BIOS file is needed. Overlays are captured while playing, compiled and kept; code it did not find runs in an interpreter. Its own guide: start with the unchanged game and OpenBIOS, add changes only when that works repeatably.
- **Overlays** are the main trouble: a 2 MB machine loads level code over other code. The same address is a different function in another level. Note the overlay with every address.
- **Ghidra:** `lab313ru/ghidra_psx_ldr` loads the program and recognizes Sony's library functions.
- **Decompiling** is realistic on this console: small programs, known compilers. `splat`, `m2c`, `mkst/maspsx`, and decomp.me with the right compiler version.
- Improving the picture: higher resolution is easy, stable polygons need the exact vertex positions kept (emulators call it PGXP), widescreen needs the game's own clipping changed.

## PS2
| | |
|---|---|
| CPU, memory | MIPS R5900 "Emotion Engine", 294 MHz, little-endian, 128-bit registers, 32 MB main memory, 4 MB video memory |
| Helpers | VU0 and VU1 (vector units with their own programs), GS (graphics), IOP (the PS1's CPU, runs drivers), SPU2 |
| Program | ELF on the disc, named in `SYSTEM.CNF` (`BOOT2 = cdrom0:\...`); drivers are `.IRX` files |

- **PS2Recomp** (`ran-j/PS2Recomp`, GPL-3.0, experimental): an analyzer writes a TOML file, the recompiler writes C++, a runtime hosts it. For a normal game without symbols the authors recommend: open the ELF in Ghidra, run their `ExportPS2Functions.java`, recompile with the exported files. Function borders from Ghidra matter more than binding single addresses by hand.
  ```bash
  ./ps2_analyzer game.elf config.toml     # quick try, or a game with symbols
  ./ps2_recomp config.toml
  ```
  Unknown library functions are bound by address in the configuration, for example `stubs = ["sceCdRead@0x00123456", "ret0@0x001D9410"]`. Such addresses belong to one exact build of the game.
- **Ghidra** needs `chaoticgd/ghidra-emotionengine-reloaded` for the CPU's own instructions. It can also load PCSX2 save states; switch zstd compression of save states off in PCSX2 first.
- **Look for symbols first.** Many PS2 games were released with debug information: `chaoticgd/ccc` reads types and function names from the `.mdebug` section. That saves months.
- **VU1 programs** draw most of the picture. They are data to the main CPU and no recompiler for the main program touches them. Plan them as a part of their own, or replace the renderer at a higher level.
- **Floating point is not IEEE:** no infinity or NaN, other rounding. Collision and physics errors that appear only in the port often come from here.
- **Emulator:** PCSX2 has a debugger, cheats as `.pnach` text files and replacement textures. Good for finding addresses before you touch the port.

## PS3
| | |
|---|---|
| CPU, memory | One PowerPC core (PPU) at 3.2 GHz and 6 SPUs for games, big-endian, 256 MB main and 256 MB video memory |
| SPU | Own instruction set, 128 registers of 128 bits, 256 KB of own memory, everything moved by DMA |
| Program | `PS3_GAME/USRDIR/EBOOT.BIN` (encrypted SELF), libraries as PRX with numbers (NID) instead of names |

- **ps3recomp** (`sp00nznet/ps3recomp`, MIT): tools to read the program, lift PPU and SPU code to C, resolve NIDs and write stubs, plus runtime libraries. Its own table says: a game runs on Windows with Direct3D 12 in the main tree; Vulkan exists and passes its test scenes; ports outside the tree are further. For a PS5 port the Vulkan side is the candidate.
- **SPU code is the deciding question.** Extract the SPU programs early (the tool has scripts for it) and count them. A game that uses SPUs for sound only is a much smaller job than one that draws and animates with them.
- **Timing between PPU and SPUs** shows up as random hangs. Log every DMA and mailbox message before you guess.
- **Emulator:** RPCS3 has a debugger, patches as YAML and a large compatibility list: a game that does not run there will be hard here. Work-in-progress PS5 ports of it exist (`Swordpdf/PS5SX3`, `kamb205/KB-RPCS3`).

## PS4
| | |
|---|---|
| CPU, memory | x86-64, 8 Jaguar cores (6 to 7 for games), little-endian, about 5 GB for games; PS4 Pro has higher clocks |
| Graphics | GCN, GNM and GNMX, tiled textures (GNF) |
| Program | `eboot.bin` (SELF), `CUSA` title id, `app0` is the game's folder |

- The PS5 runs it. The job is a change, not a port: patch, hook, plugin or file redirect with this project (tested on firmware 13.60).
- Plugins made with `GoldHEN/GoldHEN_Plugins_SDK` or `OpenOrbis` expect functions of their loader. `ps5_verify_sprx` shows which imports would stay open.
- **Run-time code:** `mmap` with read, write and execute silently loses execute here. Map with read and write, then `sceKernelMprotect` with execute (tested).
- **Game version:** patches belong to one `APP_VER`. An update moves everything; search by pattern.
- **Save first:** `POST /save/backup`.

## Xbox 360
| | |
|---|---|
| CPU, memory | 3 PowerPC cores with 2 threads each at 3.2 GHz, big-endian, VMX128 with 128 vector registers, 512 MB shared by CPU and GPU |
| Graphics | Xenos, 10 MB of fast EDRAM for the picture that is being drawn |
| Program | `default.xex` (`XEX2`), often with a title update (`.xexp`) that has to be applied first |

- **ReXGlue** (`rexglue/rexglue-sdk`, early development): recompiler and runtime in one, based on Xenia. Work per game: a manifest with function ranges, hints and patches. Its public interface changes between releases: pin a version. Guides: docs.rexglue.com. A finished PS5 port built on it: `holdmysocks/mcla-recomp`.
- **XenonRecomp** (`hedge-dev/XenonRecomp`, MIT): only the code, no runtime. Its documentation names the limits: no exceptions, no MMIO, jump tables are found by patterns of certain compiler versions and may need your help, function borders can be given by hand in the TOML file. Turn its optimizations (local registers, no link register) on only after the game works.
- **XenosRecomp** turns shaders into HLSL, then DXC makes SPIR-V. Its authors expect you to change it for each game.
- **Byte order:** values are swapped at every load and store, so memory stays big-endian. Vector registers are stored reversed as a whole: a wrong order of x, y, z, w in your own hook is the classic mistake.
- **EDRAM tricks** (drawing in tiles, copying between formats) explain most black or half pictures.
- **Speed:** the thread that translates the GPU commands is usually the limit. One port measured 15 to 20 fps in a screen with about 16,000 objects, independent of resolution.

## Nintendo 64
| | |
|---|---|
| CPU, memory | MIPS R4300i, 93.75 MHz, big-endian, 4 MB, 8 MB with the Expansion Pak |
| Graphics, sound | RSP (vector processor with small programs, "microcode") and RDP (draws) |
| Program | Cartridge image: `.z64` is big-endian, `.v64` and `.n64` are swapped. Convert to `.z64` first |

- **The complete set:** N64Recomp (code to C), N64ModernRuntime (`ultramodern`: threads, timers, controllers, sound; `librecomp`: overlays, cartridge reads, saves), RT64 (graphics), RecompFrontend (menus, input, mods). Take the versions that a working project pins together.
- **N64Recomp wants an ELF with symbols**, not the cartridge image. It comes from a disassembly or decompilation project of the game. No such project: that is the first and biggest job, `splat` starts it.
- **Microcode:** known graphics microcode is handled by RT64. A game with its own (some late titles) needs extra work. Sound microcode can be recompiled with the same tool.
- **The runtime asks you for a renderer, sound output and controllers** through callbacks: exactly the parts that change for the PS5. That makes this the friendliest set for a PS5 port.
- **Frame rate:** most games run their logic at 20 or 30 steps a second. RT64 makes pictures between the steps instead of running the logic faster, so physics stay right. It needs matching objects between two frames; flicker on some objects means the match is wrong there.
- **Mods:** ports with RecompFrontend load `.nrm` files (function patches and hooks).

## PC
- **With source code:** usually the best starting point of all. Check the license of the code and of every library.
- **32-bit code** in old sources: pointers stored in `int`, structures written to disk with pointers inside, `long` (32 bits on Windows, 64 on the PS5). Build and test it as 64-bit on the PC first.
- **Graphics:** Direct3D 8 to 11 through DXVK on a Vulkan driver is what a working port of a Windows game does (`TheRealRetro/cnc-generals-ps5`). DXVK has to be linked in, not loaded at run time. Direct3D 12 needs VKD3D-Proton. OpenGL: mesa.
- **Without source code:** a Windows layer, `mpereiraesaa/prospero-win`. Anti-cheat, online and DRM parts do not come along, and are not a target.
- **File names:** Windows does not care about upper and lower case, the console does. `ps5_port_check` lists clashes. Cheapest cure: one function that opens files and searches the folder without case.
- **Video and sound libraries** (Bink, FMOD, Wwise) have no free version for the PS5: FFmpeg plays many formats; sound middleware often has to be replaced.

## Decompiling
Turning the program back into C that compiles to the same bytes. Slow, and the best base there is: real source, free choice of platform, easy mods.
1. Look for an existing project, then its license and how far it is.
2. Set up: `splat` splits the program into code, data and files (N64, PS1, PS2, PSP); `objdiff` or `asm-differ` compares your function with the original.
3. One function: `m2c` writes a first C version, you correct types and order until it matches. `decomp-permuter` tries small changes for the last differences. The right compiler, version and options decide whether a match is possible at all.
4. Start with small functions that many others call; types learned there help everywhere.
5. An AI is good at the first version and at names. It is bad at knowing that it is wrong: only the byte comparison counts.
