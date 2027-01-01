# Emulators on the PS5: which one, setup, settings, mods

The PS5 itself runs **only PS4 and PS5 titles**. A game of any other console needs an emulator, or a port (`porting.md`). An emulator is the quick way: minutes instead of months, and games in it can be modded too.

Facts come from the projects' own documentation, read on 2027-01-01. **These projects change every week.** Before you help with one, read its link, and search for what is not here ("Look it up yourself" below). "Tested" = seen by this project on firmware 13.60.

**Contents:** Which emulator · Before the first start · RetroArch · PS2 · PS3 · PSP · PS4 packages of old games · Slow game · Mods and patches · Make your own cheat · Look it up yourself

## Which emulator
| Games of | Use first | Other ways |
|---|---|---|
| PS1 | RetroArch, core Beetle PSX HW | Package made with [PS Classics fPKG Builder](https://github.com/SvenGDK/PS-Classics-fPKG-Builder) |
| PS2 | [PS5SX2](https://github.com/Swordpdf/PS5SX2) (PCSX2) | RetroArch core of the same name; package with [easy-ps2-fpkg](https://github.com/spiral009/easy-ps2-fpkg) |
| PS3 | [PS5SX3](https://github.com/Swordpdf/PS5SX3) (RPCS3) | [KB-RPCS3](https://github.com/kamb205/KB-RPCS3): source only, no ready package |
| PSP | [PS5SXP](https://github.com/Swordpdf/PS5SXP) | RetroArch core PPSSPP; package with PS Classics fPKG Builder |
| N64, GameCube, Wii, DS, 3DS, NES, SNES, Game Boy, GBA | RetroArch | |
| Mega Drive, Saturn, Dreamcast, arcade, Neo Geo, Atari, PC Engine, Amiga, C64, DOS, ScummVM | RetroArch | |
| Xbox 360 | no emulator for the PS5 found. Single games as recompiled ports, for example [TNA iMPACT!](https://github.com/kamb205/TNA-iMPACT-Reloaded-PS5) | `consoles.md` |
| Windows games | [PS5_MihawkOS](https://github.com/mihawk-99/PS5_MihawkOS) (Wine and Proton, early) | `consoles.md`, section PC |

The user supplies games, BIOS and firmware files from their own hardware. Do not search for them, do not link to them.

## Before the first start
- **kstuff** and **[ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus)** (loaded at each start of the console) put titles from `/data/homebrew/PPSA.../` on the home screen. Its web page: `http://<PS5>:10101`, settings in `/data/shadowmount/config.ini`. It waits until copied files are stable (about 10 seconds) and adds missing execute rights. Two copies of one title id are a conflict. On firmware 14.xx the kstuff version matters: `ps5-target.md`, "ASLR and kstuff".
- **ELF loader on port 9021** for helper programs.
- Copy a title folder with `ps5_sync_folder`, start it with `ps5_game_restart`. Look first at what is installed: `ps5_api` with `GET /fs?path=/data/homebrew`.
- Several emulators open a web page **without a password** (RetroArch 6769, ShadowMountPlus 10101, PS5SX2). Home network only, never forward the port.

## RetroArch: most consoles in one title
[mihawk-99/PS5_RetroArch](https://github.com/mihawk-99/PS5_RetroArch), `PPSA99169`. Cores are built for this title; cores from a PC do not work.

**It sees only its own folder, not `/data`.** Inside the title that folder is called `/app0`. Games in `/data/roms` or in another emulator's folder do not appear in its file browser. This is how the title works, not a mistake of the user:
- Put games into `/data/homebrew/PPSA99169/content/<system>/` (`psx`, `ps2`, `psp`, `n64`, `snes`, `gc`, `wii`, `nds`, `n3ds`, `dreamcast`, `saturn`, ...). The folders exist already.
- With ShadowMountPlus 1.7 beta 4 or newer it also lists USB drives (`/mnt/usb0`) and extended storage (`/mnt/ext0`).
- A game used by two emulators is needed twice, or goes on a USB drive that both read.

| What | Where (below `/data/homebrew/PPSA99169/`) |
|---|---|
| BIOS | `system/`; PS2: `system/pcsx2/bios/`; Saturn: `system/Saturn/`; arcade: `system/fbneo/`. Over FTP: the web page shows `content/` only |
| Settings | `config/retroarch.cfg`, per core and game in `config/<core>/`, buttons in `config/remaps/<core>/` |
| Saves, states | `savefiles/`, `savestates/` |
| Log | `retroarch.log` and `trace.txt`. **Copy them before the next start**: they are overwritten |

- First screen: choose RetroArch or EmulationStation, Square remembers the choice, holding L1 during the start asks again.
- Web page `http://<PS5>:6769`: add games, artwork, core options, and tiles on the home screen for single games.
- Start a game directly (arguments of a forwarder): `--rom "n64/Game.z64" --core mupen64plus_next`. Files such as `.cue`, `.chd`, `.iso`, `.zip` need the core named.
- It starts a second time by itself while loading, so its process id changes in the first seconds (tested).
- Internal resolution by default: PPSSPP 6x with 8x MSAA, Dolphin 4x, PS2 4x, PS1 8x, N64 4x, 3DS 6x, Dreamcast 4.5x. Too slow: lower this first, then MSAA, in Quick Menu > Core Options.
- Arcade sets have to match the version: MAME 0.289, or the set for the FBNeo version. 3DS games have to be decrypted.
- Disc games: keep `.cue` and all tracks together and load the `.cue`. Saturn BIOS: `mpr-17933.bin` (US, Europe) or `sega_101.bin` (Japan).
- Documentation of each core: [docs.libretro.com](https://docs.libretro.com).

## PS2: PS5SX2
`PPSA99203`. Needs its helper payload (`PS5SXHelper.elf`, loaded with kstuff): "could not reach your files" means that the helper does not run. Unlike RetroArch it does use `/data`:

| What | Where |
|---|---|
| Games (`.iso .chd .cso .zso`) | `/data/PCSX2/games/`, or a USB drive: top folder, `games/`, `PCSX2/games/` |
| BIOS | `/data/PCSX2/bios/` |
| Patches, cheats | `/data/PCSX2/patches/`, `/data/PCSX2/cheats/` (`SERIAL_CRC.pnach`) |
| Textures | `/data/PCSX2/textures/<serial>/replacements/` |
| Logs | `/data/PCSX2/logs/`: `boot.log`, `emulog.txt`, `settings.log` |

Settings: QR code on the shelf or Square on a game. In a game: hold L2 and D-pad down for a second. States: hold L3 and R3, then D-pad up (save) or down (load).
Its compatibility list names the console, firmware, resolution and the settings for each tested game: read the row of the game first ([README](https://github.com/Swordpdf/PS5SX2#tested-games)).

## PS3: PS5SX3
`PPSA99303`, needs ShadowMountPlus 1.7 beta 5 or newer and the ELF loader.
- Firmware: `PS3UPDAT.PUP` (Sony's page for PS3 system software) on top of a USB drive, installed at the next start.
- Games: `/data/homebrew/PPSA99303/rpcs3/games/`, or a folder `PS3ISO`, `GAMES` or `PS3` in `/data` or on a USB drive. Encrypted images need their `.dkey`, PSN games their `.rap`.
- **Never delete the `rpcs3` folder** when you replace the title: games and saves are in it.
- The first start of a game takes long (it compiles). Leave "Recommended settings" on: about 50 games have tuned ones. Frame generation and upscaling are in Display and Game Settings.
- A game that does not run in RPCS3 on a PC does not run here: [compatibility list](https://rpcs3.net/compatibility). The PS5's processor is slower than the PCs in that list.
- It sends a report with logs when it closes; an empty file `rpcs3/logs/logger-no-upload` stops that. Tell the user.
- From KB-RPCS3's tests: GTA IV needs "SPU XFloat Accuracy: Accurate", otherwise cars fall through the road.

## PSP: PS5SXP
`PPSA99403`, early. Games (`.iso .cso .chd .pbp`) in `/data/PS5SXP/games/` or on a USB drive in `PSP`, `games`, `ISO` or `roms`. Saves and settings in `/data/PS5SXP/PSP/`, log `/data/PS5SXP/boot.log`. Up to 12x resolution (8x is about 4K), frame generation built in. Session logs are sent to the developers, can be switched off in the settings.

## PS4 packages of old games
Sony's own PS2 emulator for the PS4 runs as a PS4 title, so a game packed with it is a normal `CUSA`-like package. Useful when PS5SX2 has trouble with a game.
```bash
ps2fpkg "Game.iso"                     # core "Jak v2"
ps2fpkg "Game.iso" -e "Rogue v1"       # the other core: often the quickest cure
ps2fpkg "Game.iso" -u 1x1              # black screen or slow: native resolution first
ps2fpkg "Game.iso" --config mine.txt --lua widescreen.lua --dump-config
```
- The settings are lines in `config-emu-ps4.txt` inside the package: `--gs-uprender=2x2` (resolution), `--gs-upscale=EdgeSmooth`, `--host-display-mode=full` (16:9). Changing them means a new package, or a small patch package with only that file.
- Settings of other people for each game: [PS2-Configs](https://github.com/Exodius/PS2-Configs), the [list of options and compatibility](https://www.psdevwiki.com/ps4/PS2_Emulation) (it refuses automatic reading: open it in a browser), the [long thread at GBAtemp](https://gbatemp.net/threads/guide-and-discussion-thread.561741/).
- PS1 and PSP games: PS Classics fPKG Builder; `.BIN` for PS1, `.ISO` for PS2 and PSP.
- Install with the tools of this project (package install, see `SKILL.md`).

## Slow game
Is it slow or broken? Many games run at 30 (PAL: 25) by design. Broken pictures are not cured by speed settings.

PS5SX2 shows `42 FPS EE99 GS61 VU70` in its info box (settings: "FPS + load"). The number near 100 is the limit:
| Near 100 | Meaning | Try in this order |
|---|---|---|
| EE | Game code on the CPU | EE cycle rate 100 %, then 75 % (default 130 %); 60 fps patch off; EE cycle skip "Mild"; MTVU on |
| GS | Graphics | Resolution one step down; blending "Basic"; anisotropic filter off; mipmapping off; GPU readbacks "Don't wait" |
| VU | 3D geometry | 60 fps patch off |
| none, still slow | The emulated console itself is out of time | EE cycle rate **up**: 180 %, 300 % (GTA San Andreas and Vice City need this with their 60 fps patches) |

Full text: [PERFORMANCE.md](https://github.com/Swordpdf/PS5SX2/blob/main/PERFORMANCE.md). Any emulator: change one thing, measure at the same place, write it down. Resolution is the largest lever, then MSAA, then the 60 fps patch. A regular PS5 needs lower settings than a Pro.

## Mods and patches
Use the emulator's own way: it survives updates of the emulator, and the same file works for users on a PC.

| Emulator | File | Format |
|---|---|---|
| PS5SX2, PCSX2 | `patches/` or `cheats/SERIAL_CRC.pnach` | [Writing patches](https://pcsx2.net/docs/advanced/writing-patches) |
| PS5SX3, RPCS3 | `patch.yml`, by hash of the program | [Help: Game Patches](https://wiki.rpcs3.net/index.php?title=Help:Game_Patches) (open in a browser) |
| PPSSPP, PS5SXP | `PSP/Cheats/<GAMEID>.ini` | [CwCheat](https://www.ppsspp.org/docs/reference/cwcheats/) |
| RetroArch | Quick Menu > Cheats, `.cht` | [Cheat codes](https://docs.libretro.com/guides/cheat-codes/) |
| PS2 package on the PS4 emulator | `.lua` and `config-emu-ps4.txt` in the package | psdevwiki, above |

**PCSX2 `.pnach`:**
```
gametitle=Example (SLES-00000)

[60 FPS]
description=Runs at 60. Cutscenes are too fast.
author=You
patch=1,EE,0015F444,word,00000001
```
`patch=<when>,<cpu>,<address>,<type>,<value>`, hexadecimal. When: 0 at the start, 1 each frame, 2 both, 3 at the start and when switched on. Types: `byte`, `short`, `word`, `double`, `beshort`, `beword`, `bytes`, `extended` (raw codes). The CRC in the file name belongs to one exact version of the game: other region, other file.

**PSP CwCheat:** addresses count from `0x08800000`, the first digit is the size (0 = 8, 1 = 16, 2 = 32 bits):
```
_S ULUS-00000
_G Example
_C1 Infinite health
_L 0x20112340 0x00000064
```
**PS1, N64, GBA codes:** PS1 `80xxxxxx vvvv` (16 bit) and `30xxxxxx 00vv` (8 bit); N64 `81xxxxxx vvvv` (16 bit) and `80xxxxxx 00vv` (8 bit). RetroArch passes them to the core.

**Textures:** the emulator writes the originals with names of their own (dump textures), you put a file with the same name into the replacement folder. PS5SX2 loads PNG and DDS (BC1, BC2, BC3, BC7).
**Files inside the game:** change them on the PC in the disc image (or extracted folder), the emulator does not care. Tools for each file format: `modding.md`.
**60 fps:** search for an existing patch first ([PCSX2 patches](https://github.com/PCSX2/pcsx2_patches), the forum of the emulator). Its weak points are always the same: physics, timers, animation speed, cutscenes (`ps5-target.md`).

## Make your own cheat
`ps5_guest_ram` compares **save states on the PC**. Nothing is read from the running console, so nothing can hang, and the state can be loaded again and again.
1. In the emulator note a number on the screen (100 health) and save a state. Copy it with `ps5_ftp_transfer`: PS5SX2 writes `/data/PCSX2/*.p2s`, RetroArch `savestates/`.
2. Change the number in the game (80), save another state, copy.
3. `{"action": "find", "console": "ps2", "dumps": ["a.p2s", "b.p2s"], "values": [100, 80], "type": "u16"}`. Unknown numbers: `"changes": ["less"]` (also `greater`, `changed`, `same`). Three or four states usually leave a few addresses. Nothing found: other type (`u8 u16 u32 f32`), or the game keeps it differently (times 10, as a float, as the damage taken).
4. `{"action": "code", "format": "pnach", "address": "0x1415F8", "type": "u16", "value": 999, "name": "Health"}` makes the lines for the file, and with `program` (the game's ELF) the right file name.
5. Put it into the folder, switch it on in the emulator, look with `ps5_pad_and_see`.

- **RetroArch and PS1 states:** the position of the memory in the file depends on the core. Give `program` (the game's `PS-X EXE` or ELF from the disc): the tool finds the memory by the program code in it.
- **Code instead of numbers** (infinite ammo, 60 fps): find the address, then the instruction that writes it with a breakpoint in the emulator on a PC (PCSX2, PPSSPP and DuckStation have debuggers), and replace it. Ghidra with the plugin for that processor: `consoles.md`.
- **The emulator's memory on the console:** it is mostly direct memory (type `DEVICE`; RetroArch: tested), which `ps5_mem_read` refuses because such reads have hung the console. Do not use `allow_device` for this; the save state has the same bytes.

## Look it up yourself
This page is a start. When something is missing or old, search and read, then tell the user what you found and where:
1. README and release notes of the project (links above). `gh api repos/<owner>/<repo>/readme -H "Accept: application/vnd.github.raw"`, `gh release list -R <owner>/<repo>`.
2. Its issues: search for the game's name, serial and the error text.
3. The original emulator's documentation, most of it is true here too: [PCSX2](https://pcsx2.net/docs), [RPCS3 quickstart](https://rpcs3.net/quickstart), [PPSSPP](https://www.ppsspp.org/docs/), [Dolphin](https://dolphin-emu.org/docs/guides/), [libretro](https://docs.libretro.com).
4. New emulators: `gh search repos "ps5 emulator"`, the repositories of [mihawk-99](https://github.com/mihawk-99?tab=repositories), [Swordpdf](https://github.com/Swordpdf?tab=repositories), [ps5-payload-dev](https://github.com/ps5-payload-dev). Look at the date of the last commit and whether others report that it works.
5. Community: [GBAtemp](https://gbatemp.net), [psdevwiki](https://www.psdevwiki.com), the project's Discord (only the user can look there).
6. Several forks of one project exist: take the original, and never an ELF from a page that does not name its source code.
Learned something that other people need: offer the user a report for this project (`report.py`), with the source.
