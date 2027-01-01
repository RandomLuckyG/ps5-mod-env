# Making mods

For PS4 and PS5 titles the steps are in `playbooks.md` (values, structs, hooks, plugins); games in an emulator (`.pnach`, CwCheat, textures, your own cheat): `emulators.md`; ports: `porting.md`, "Mods". This page is the choice of the kind of mod, the file tools, and what usually goes wrong. Tool list looked up 2027-01-01; only what is marked **tested** was run by this project on a console.

## Choose the smallest kind that does it
| Wanted | Kind | With |
|---|---|---|
| Endless health, money, a faster timer | Value, then a code patch | Playbook "Find a value and make a patch" (**tested**) |
| 60 fps, no blur, field of view, resolution | Code patch or a settings file | XML patch: first look whether one exists for this exact game version (**tested**) |
| A function that always answers yes or a number | Hook | `ps5_hook_install` `ret_int` / `ret_float` (**tested**) |
| Other textures, models, sound, text, levels | Replacement files | Asset tool on the PC, then file redirect (`vfs`, **tested**) or the mod folder of a port |
| New behaviour, a menu, button combos | Plugin (SPRX) | `ps5_scaffold_sprx`, `ps5_verify_sprx`, `ps5_inject_sprx` (**tested**) |
| Level, items, unlocks | Save file | `POST /save/backup` first. PS4: `bucanero/apollo-ps4` |

Settings files and replacement files survive a game update more often than patches. A patch of five bytes beats a plugin.

## Which tool opens the game's files
Find the engine first: `ps5_port_check` on the game's files, or the names of the files.

| Engine (how to tell) | Tools on the PC |
|---|---|
| **Unity** (`globalgamemanagers`, `.assets`, `.bundle`) | Look and export: `AssetRipper/AssetRipper`, `aelurum/AssetStudioMod`. Change: `nesrak1/UABEA`. Code names (IL2CPP): `Perfare/Il2CppDumper`, `SamboyCoding/Cpp2IL` |
| **Unreal** (`.pak`, `.ucas`, `.utoc`) | Look: `4sval/FModel`. Change: `atenfyr/UAssetGUI`. Pack: `trumank/repak` (`.pak`), `trumank/retoc` (`.ucas`) |
| **GameMaker** (`data.win`, `game.unx`) | `UnderminersTeam/UndertaleModTool` |
| **Godot** (`.pck`) | `GDRETools/gdsdecomp` |
| **Frostbite** (`.cas`, `.sb`, `.toc`) | `CadeEvs/FrostyToolsuite` |
| **REDengine** | `WolvenKit/WolvenKit` |
| Anything | Textures: `microsoft/DirectXTex`. Sound: `vgmstream/vgmstream`. Code: `NationalSecurityAgency/ghidra`. IDA loaders: `SocraticBliss/ps4_module_loader`, `zecoxao/ps5_module_loader` |
| Own engine of a studio | Search `<game> modding tools`; the PC version's community often has the format |

`BepInEx`, `UE4SS` and similar loaders are for the PC. They do not run in a console title, but their mods show where to hook.

Textures on PS4 and PS5 are stored in the console's own tiled layout. A PC texture put in unchanged looks like noise: convert with a tool that writes the console's format, and keep size, format and number of mipmaps the same.

## A mod that works, step by step
1. Game version: `app_ver` in `ps5_snapshot`. Every offset, patch and file belongs to one version: write it into the mod.
2. `POST /save/backup {title_id}`. Look at a screenshot before pressing Cross anywhere.
3. Prove the idea with the smallest change: one value, one texture in a loud colour. Seen on a screenshot? Then build the rest.
4. Find code by pattern, not by address: `ps5_gen_aob` gives a pattern that often survives an update. Always patch with the original bytes as a guard (`orig_hex`).
5. Test what the mod can break: load a save, change level, die, pause, close and start the game again. Ten minutes of play, not one picture.
6. One mod at a time first, then together with others.
7. Package: `/data/mods/<id>/` with a `mod.json` (`title_ids`, `game_versions`, `patches`, `files`, `vfs`, `plugin`). `POST /mods/validate`, `POST /mods/enable`, `POST /mods/disable` puts every original file back (**tested**). Format: `docs/MOD_PACKAGES.md` of the repository.
8. Give away only your own changes: patch, plugin source, your textures. Never the game's files.

## What goes wrong
| Seen | Usual cause |
|---|---|
| The value jumps back | It is a copy for the screen, or the game writes it each frame: `ps5_investigate` finds the writer, patch that |
| Works once, not after a restart | Heap address: patch the code or use a pointer chain |
| Right bytes, no effect | Other game version, the function is not used in this mode, or another patch is on the same place |
| Enemies are immortal too | The function serves everybody: use a plugin that checks who it is |
| The replaced file is ignored | The game opened it before the redirect was there, or reads a packed copy. Redirects are off by default (`vfs_apply`), at most 8 |
| 60 fps, but jumps, physics or cutscenes are wrong | Time counted in frames: `porting.md`, "Speed" |
| Crash in the plugin | `GET /console/crash`: module and address. Missing imports: `ps5_verify_sprx`. Code pages: static array or `/exec/alloc_cave` |
| The mod broke the game | `POST /patch/rollback_all`, `POST /mods/disable`, `POST /vfs/unapply`, then start again |

Single-player and offline only. Does a question go further than this page: "Learn what is missing" in `porting.md`.
