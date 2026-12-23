# Mod packages

Status: logic tested on a PC (journal, rollback, conflicts, fault injection); **the REST layer and the file system code
ran on a console (Stormboy, 2026-12-22): enable over an existing file, byte-exact disable, recovery of an interrupted install and of
an interrupted disable.** VFS redirects are applied to a running game only when `config.json` has `"vfs_apply": true` (default false).

## Layout

```
/data/mods/<id>/mod.json
/data/mods/<id>/files/...        payload (any names)
/data/mods/<id>/patches/*.xml    XML patch files (PS Patch System format)
/data/mods/<id>/plugin.sprx      optional plugin
```

Upload it with FTP (port 1337) into `/data/mods/<id>/`. `<id>` is 1-48 characters of `a-z 0-9 . - _`, starting with a
letter or digit, and must equal the `id` in `mod.json`.

## mod.json (schema 1)

```json
{
  "schema": 1,
  "id": "my-mod",
  "name": "My mod",
  "version": "1.0.0",
  "title_ids": ["PPSA01234"],
  "game_versions": ["01.002.001"],
  "patches": [{"xml": "patches/60fps.xml", "title_id": "PPSA01234"}],
  "plugin": "plugin.sprx",
  "files": [{"src": "files/game.ini", "dest": "/data/user/cfg/game.ini"}],
  "dependencies": [{"id": "other-mod", "min_version": "1.2"}],
  "vfs": [{"from": "/app0/a.pak", "to": "/data/mods/my-mod/a.pak"}]
}
```

* `title_ids` is required (`PPSA#####` or `CUSA#####`); `game_versions` is optional (empty = any).
* A package must contain at least one of `files`, `patches`, `plugin`, `vfs`.
* `src` and `xml` are relative paths inside the package (no `..`, no leading `/`).
* `dest` must pass the daemon's write whitelist (`/data`, `/mnt/usb0`) and may not be inside `/data/ps5_mod_env`
  (the daemon's own state) or `/data/mods` (packages).
* Patch XML files are installed as `/data/user/patches/xml_prospero/<TitleID>__<id>__<file>.xml`
  (`xml_orbis` for CUSA titles), which is where the daemon already looks for patches. Applying them to a running game
  stays the existing `POST /patch/load_xml` step.
* `plugin` is checked to exist but is **not injected**; use `POST /sprx/inject`.
* `vfs` entries (`from` = the path the game opens, e.g. `/app0/Media/x`; `to` = a file under `/data/mods/...`) are validated and conflict-checked. With `"vfs_apply": true` in `config.json` the daemon installs a hook on libkernel `open` when a game of one of the package's `title_ids` starts (up to 8 redirects) and removes it when the mod is disabled. Only files the game has not opened yet can be redirected. Verified on a console (Stormboy).

## Operations

| Call | What it does |
|---|---|
| `GET /mods/list` | packages in `/data/mods` with validity and state (`not_installed`, `enabled`, `installing`, `rollback_failed`) |
| `POST /mods/validate {id, app_ver?, force?}` | everything `enable` checks, changes nothing |
| `POST /mods/enable {id, app_ver?, force?}` | validates, checks conflicts, installs through the journal |
| `POST /mods/disable {id, force?}` | restores every original file, removes the journal |
| `POST /mods/recover` | finishes/undoes installs or rollbacks that were interrupted (also runs at daemon start) |
| `GET /mods/journal?id=` | what an enabled mod changed |

`enable` refuses (HTTP 409, nothing changed) when: another enabled mod writes the same destination; patch bytes of the
same title and AppVer overlap with different values; the same VFS path is redirected; a dependency is missing or too old;
the running game's version (`app_ver`) is not in `game_versions` (override with `force`); the mod is already enabled
or has an interrupted journal. `disable` refuses while other enabled mods depend on it unless `force`.

## Journal guarantees

The journal is written *before* each change (planned -> backed_up -> writing -> written); an existing destination is
copied to `/data/ps5_mod_env/mods/backups/<id>/<n>` first, files are written through a temporary name and renamed, and a
rollback persists "restored" before it deletes a backup. Tested on a PC with a failure injected at every file
operation, a simulated crash at every step (including a crash during recovery), and double faults.
Not covered: power loss in the middle of a file system operation itself (the daemon relies on fsync + rename),
directories created for a destination are left in place, and a destination changed by something else between install and
disable is overwritten by the restore.
