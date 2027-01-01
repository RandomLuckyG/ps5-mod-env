# Using the WebUI, XML patches and mod packages

## WebUI

Open `http://<PS5_IP>:9500/` in a browser and enter the PIN. Everything runs from the console itself; nothing is loaded from the internet.

| Page | What you do there |
|---|---|
| Home | Start a game from its icon, temperatures and memory over time, screenshot, self-test |
| Scanner | Find a value (known, or unknown with Increased / Decreased), find a byte pattern. **Who writes it?** shows the code behind a value, **Save** puts it on your list |
| Memory | Your saved values for this game, read live; viewer, structure, write, freeze |
| Code | Make a function return a fixed value, see which code touches an address, modules and threads |
| Patches & Plugins | New patch with a 5-second test, XML patches with tick boxes, mod packages, plugins |
| Files | Browse, view, upload, download, delete (writing only under `/data` and `/mnt/usb0`) |
| Console | Controller, macros, saves, packages, message on the TV, storage, power |
| Logs | Firmware check, crash reports, live log |

**The controller** is drawn on the Console page. On every other page the button **Controller** at the top lets it float in the corner, so you can change a value in the game while you scan. Press its buttons, drag the sticks, or tick "Control it with the keyboard". Cross on "New Game" can overwrite a save: look at the TV first.

![The scanner with the floating controller](webui-controller.png)
![Saved values and the memory viewer](webui-memory.png)
![The Files page](webui-files.png)
![Patches and plugins](webui-mods.png)
![Logs](webui-logs.png)

- **Saved values** are kept in the browser. A value inside the game's image is stored as an offset and works after a restart; a value on the heap belongs to the running game only. Export writes the first kind to a file for somebody else.
- **Who writes it?** waits 10 seconds. The CPU stops after the access, so the instruction you want ends right before the offset shown.
- **Screenshots in HDR** are JPEG XR files, which browsers cannot show. The page offers the file; the MCP tools on the PC convert it.

## XML patches (PS Patch System / GoldHEN / VI-Patch format)

Files go in `/data/user/patches/xml_prospero/<TitleID>.xml` (PS4: `xml_orbis`). `GET /patch/xml_list?title_id=` lists the patches, `POST /patch/xml_enable` saves a selection, `POST /patch/load_xml {title_id, names:[...]}` applies the named patches (`["*"]` = every patch that matches the game version). Verified on GTA VI 01.002.001 with the VI-Patch file (33 patches): list, select, apply, conflict check and rollback. `Address` is a link-time virtual address (ImageBase defaults to 0x400000). The files have no enable flag and some patches are alternatives (60 FPS / 40 FPS), so choose by name.

## Mod packages (verified on a console: enable, byte-exact disable, interrupted-install recovery)

A package is a folder `/data/mods/<id>/` with a `mod.json` (schema in `docs/MOD_PACKAGES.md`) plus its files. `POST /mods/enable {id}` validates it, checks conflicts with the other enabled mods (same destination, patch bytes that disagree, same VFS path), then installs it through a journal; `POST /mods/disable {id}` restores every original file. A failure at any step rolls everything back, and an install interrupted by a crash is undone when the daemon starts (or `POST /mods/recover`). Plugins are never injected automatically. The `vfs` entries are applied to a running game only when `"vfs_apply": true` is set in `config.json` (off by default, see the VFS bullet in [LIMITATIONS.md](../LIMITATIONS.md#details-for-everyday-use)). The journal logic is tested on a PC with a failure injected at every file operation and a simulated crash at every step; the file system layer ran on Stormboy (firmware 13.60): enable over an existing file, byte-exact disable, and recovery of an interrupted install and of an interrupted disable. Not covered: a daemon killed in the middle of a real, large copy.
