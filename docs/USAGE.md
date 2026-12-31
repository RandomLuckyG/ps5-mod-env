# Using the WebUI, XML patches and mod packages

## WebUI

The Console tab has a virtual controller panel (open, close, D-pad, face buttons, L1/R1, Options, Create) and the Home tab a "Take screenshot" button that presses Create on it. The Patches tab lists the XML patches of the running game with tick boxes (the selection is remembered).

New in 1.2.0: the Patches & Plugins page has cards for file redirects (VFS) and plugin hooks, and the Logs page shows the last crash report with its fault address.

![Patches and plugins page with the VFS and plugin hooks cards](webui-mods.png)
![Logs page with the last crash report](webui-logs.png)

## XML patches (PS Patch System / GoldHEN / VI-Patch format)

Files go in `/data/user/patches/xml_prospero/<TitleID>.xml` (PS4: `xml_orbis`). `GET /patch/xml_list?title_id=` lists the patches, `POST /patch/xml_enable` saves a selection, `POST /patch/load_xml {title_id, names:[...]}` applies the named patches (`["*"]` = every patch that matches the game version). Verified on GTA VI 01.002.001 with the VI-Patch file (33 patches): list, select, apply, conflict check and rollback. `Address` is a link-time virtual address (ImageBase defaults to 0x400000). The files have no enable flag and some patches are alternatives (60 FPS / 40 FPS), so choose by name.

## Mod packages (verified on a console: enable, byte-exact disable, interrupted-install recovery)

A package is a folder `/data/mods/<id>/` with a `mod.json` (schema in `docs/MOD_PACKAGES.md`) plus its files. `POST /mods/enable {id}` validates it, checks conflicts with the other enabled mods (same destination, patch bytes that disagree, same VFS path), then installs it through a journal; `POST /mods/disable {id}` restores every original file. A failure at any step rolls everything back, and an install interrupted by a crash is undone when the daemon starts (or `POST /mods/recover`). Plugins are never injected automatically. The `vfs` entries are applied to a running game only when `"vfs_apply": true` is set in `config.json` (off by default, see the VFS bullet in [LIMITATIONS.md](../LIMITATIONS.md#details-for-everyday-use)). The journal logic is tested on a PC with a failure injected at every file operation and a simulated crash at every step; the file system layer ran on Stormboy (firmware 13.60): enable over an existing file, byte-exact disable, and recovery of an interrupted install and of an interrupted disable. Not covered: a daemon killed in the middle of a real, large copy.
