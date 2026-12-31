# PS5 Mod Env: PS5 modding and debugging, by hand or with an AI agent

[![Release](https://img.shields.io/github/v/release/RandomLuckyG/ps5-mod-env)](https://github.com/RandomLuckyG/ps5-mod-env/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/RandomLuckyG/ps5-mod-env/total?label=downloads)](https://github.com/RandomLuckyG/ps5-mod-env/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/RandomLuckyG/ps5-mod-env/ci.yml?branch=main&label=CI)](https://github.com/RandomLuckyG/ps5-mod-env/actions/workflows/ci.yml)
[![Tested on firmware 13.60](https://img.shields.io/badge/tested%20on%20firmware-13.60-blue)](docs/FIRMWARE_COMPATIBILITY.md)
[![License: MIT](https://img.shields.io/github/license/RandomLuckyG/ps5-mod-env)](LICENSE)

A homebrew toolkit for PS5 modding, debugging and reverse engineering: a daemon on the console, a WebUI, and MCP tools for Claude Code, Codex and Gemini CLI.

- **PS5 Daemon (`dist/ps5_mod_env.elf`):** All-in-one standalone stripped C++17 ELF built with `ps5-payload-sdk` (`-Os`, about 1.2 MB in the current build; the v1.1.0 release was 870 KB), loaded via `elfldr` (`:9021`) alongside `kstuff`. Protected by a per-console **6-digit PIN** on HTTP `:9500` (REST API + embedded WebUI), raw TCP binary stream `:9501`, and **built-in high-speed FTP server `:1337`** (auto-fallback `:2121`) — no external `ftpsrv` required.
- **Host CLI & MCP Server (`host/ps5_ai_bridge.py`):** Zero-required-dependency Python 3 bridge that offloads heavy reverse engineering (x86-64 disassembly, ASCII/UTF-16 string & `LEA [rip+disp32]` XREF search, Ghidra/IDA symbol maps, `XML`/`JSON`/`.shn`/`.mc4`/Cheat Engine `.CT` conversion, x86-64 patch assembly presets, `.jxr` HDR → JPEG/PNG conversion, Sony NID preflight auditing, `game_offsets.hpp` & freestanding SPRX scaffolding) to the PC.
- **PS5 → PC Screenshot Bridge:** Streams the latest captured PS5 screenshot over TCP :9501 and converts HDR .jxr captures to JPEG/PNG on the host (a capture can be triggered without touching the console through the virtual controller: open the pad and press Create; verified on Stormboy, firmware 13.60).

> **For AI agents (read this first):** you can look at the game and play it yourself. Open the virtual controller (`ps5_pad_control open`), press buttons with `ps5_pad_send` / `ps5_pad_and_see`, take a screenshot by pressing Create and read it with `ps5_grab_screenshot`. SPRX plugins can be injected into PS4 (`CUSA*`) and PS5 (`PPSA*`) game processes. Do not ask the user to take screenshots or press buttons for you. Full rules: [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md).

**The short version with an AI:** send `ps5_mod_env.elf` to the console (port 9021), connect your AI tool (Claude, Codex, Cursor, Gemini) to the MCP server `host/ps5_ai_bridge.py --mcp` with the 6-digit PIN, and ask it for what you want in plain words, for example "find the address of my health in this game" or "make a plugin that does X and test it". The agent starts and plays the game with the virtual controller, looks at screenshots, scans memory and tests patches by itself. Setup steps are in [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md).

---

![PS5 Mod Env WebUI](docs/webui.png)

New in 1.2.0: the Patches & Plugins page has cards for file redirects (VFS) and plugin hooks, and the Logs page shows the last crash report with its fault address.

![Patches and plugins page with the VFS and plugin hooks cards](docs/webui-mods.png)
![Logs page with the last crash report](docs/webui-logs.png)

---

## Requirements

- A jailbroken PS5 that can run payloads through `elfldr` (port 9021). Memory read/write, the scanner, FTP and the WebUI need nothing more. Remote calls, hooks, breakpoints, watchpoints, backtraces and plugin injection also need **kstuff** (ptrace) for your firmware.
- Firmware support:

  | Firmware | Status |
  |---|---|
  | 13.60 | Verified (PS4 and PS5 titles, kstuff + shadowmount+) |
  | Every other firmware | Not tested |

  **13.60: use the normal ELF. Other firmware: start with `ps5_mod_env_tester.elf`.** It shows what to do in on-screen messages and saves a log you can report ([docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md), [report form](https://github.com/RandomLuckyG/ps5-mod-env/issues/new?template=firmware_report.yml)).
- A PC on the same network with Python 3 for the host tools (no packages required). `.jxr` screenshot conversion uses Pillow when installed, otherwise Windows only.
- The daemon lives in the console's memory: after a console restart, send the ELF again. Sending a newer ELF replaces the old daemon.

## Why I make this

I do this for fun and for the experience, and to help move PS5 development, ports and mods forward. If it helps you build a mod or bring a game over, it did its job.

## Quick Start (30 Seconds)

> **PIN:** on first start the daemon generates a 6-digit PIN, shows it in a PS5 notification and stores it in `/data/ps5_mod_env/config.json`. Pass it to the bridge with `--api-key` or the `PS5_API_KEY` environment variable, enter it when the WebUI asks, and use it as the FTP password. Five wrong attempts from one address lock that address for 60 seconds. If you missed the notification, the PIN is also in `/data/ps5_mod_env/pin.log`.

### 1. Deploy to PS5
Jailbreak the console with `elfldr` and kstuff loaded, then let the bridge do the rest (put your own firmware in the command):
```bash
python host/ps5_ai_bridge.py --host <PS5_IP> install-daemon --firmware 13.60
```
It downloads the newest release, checks its SHA-256, sends the right ELF and waits until the daemon answers. A firmware in the [compatibility table](docs/FIRMWARE_COMPATIBILITY.md) gets the normal build. Any other one gets the tester build first: start a game, wait 30 seconds and run the same command again. After a complete pass it sends the normal build, and your firmware is never checked again. `--update` replaces a daemon that already runs (close the game first), `--tag v1.3.0` takes a certain release. An AI agent does the same with `ps5_install_daemon`.

Or send `dist/ps5_mod_env.elf` (from Releases or built locally) to `elfldr` on port `9021` yourself:
```bash
PS5_HOST=<PS5_IP> PS5_PORT=9021 make deploy
# or using Python:
python -c "import socket; s=socket.create_connection(('<PS5_IP>',9021)); s.sendall(open('dist/ps5_mod_env.elf','rb').read())"
```
- **Check that it runs:** `curl http://<PS5_IP>:9500/health` answers `{"ok":true,...,"status":"up","version":"1.2.0"}` about 50 seconds after sending the ELF.
- **Embedded WebUI:** Open `http://<PS5_IP>:9500/` in any browser (live telemetry, value/AOB scanner, memory watch/freeze/dissect, drag-and-drop SPRX upload, live logs, 1-click auto-refreshing screenshot).
- **Screenshot Bridge to PC:**
  ```bash
  python host/ps5_ai_bridge.py --host <PS5_IP> grab-screen --out screen.jpg
  # Continuous hands-free stream every 1.0s:
  python host/ps5_ai_bridge.py --host <PS5_IP> grab-screen --out screen.jpg --max-dim 1280 --watch 1.0
  ```

### 2. Connect an AI Agent via MCP
Add this to your MCP client config (Claude Desktop, Cursor, Antigravity, etc.):
```json
{
  "mcpServers": {
    "ps5-mod-env": {
      "command": "python",
      "args": ["host/ps5_ai_bridge.py", "--mcp", "--host", "<PS5_IP>"],
      "env": { "PS5_API_KEY": "<6-digit PIN from the PS5 notification>" }
    }
  }
}
```
Once connected, the user only has to give a high-level goal (e.g., *"Find the player stamina address and make an XML patch"* or *"Find the function that starts the car and add a button combo"*). The AI can execute the full workflow autonomously using the playbooks below.

---

### 3. Claude Code: install it as a plugin (tools and rules in every project)

```
/plugin marketplace add RandomLuckyG/ps5-mod-env
/plugin install ps5-mod-env@ps5-mod-env
```

It asks for the console's address and the PIN (kept in Claude Code's credential store, not in a settings file) and needs Python 3 on the PC. You get the `ps5_*` tools without the config of step 2, and a skill with the short rules: work on without stopping, notice a crash while waiting, use the controller and screenshots. Once a day the skill looks whether this repository has new rules; it reports them and never updates by itself. The daemon on the console is still needed (step 1).

With the plugin you can just ask, for example: *"My console is on firmware 13.60. Install ps5-mod-env on it and check that it runs."* On a new console the PIN shows up in a notification on the PS5 only after that; until then enter `000000` as the PIN, and change it in the plugin's settings afterwards.

- **Only the rules, or another tool that reads `SKILL.md` folders:** copy `.claude/skills/ps5-mod-env` to its skills folder (Claude Code: `~/.claude/skills/`).
- **Everything else:** put this line in the project's own agent file: `Read AI_AGENT_GUIDE.md of ps5-mod-env before using the ps5_* tools.`

### 4. Codex and Gemini CLI

Both read skills from `~/.agents/skills/`. In a clone of this repository:

```bash
mkdir -p ~/.agents/skills
cp -r .claude/skills/ps5-mod-env ~/.agents/skills/
```

Then add the tools, with the full path of your clone:

```bash
codex mcp add ps5 --env PS5_HOST=<PS5_IP> --env PS5_API_KEY=<PIN> -- python /path/to/ps5-mod-env/host/ps5_ai_bridge.py --mcp
gemini mcp add -s user -e PS5_HOST=<PS5_IP> -e PS5_API_KEY=<PIN> ps5 python /path/to/ps5-mod-env/host/ps5_ai_bridge.py -- --mcp
```

These two keep the PIN as plain text in their own settings file. ChatGPT and Gemini in a browser cannot reach your console; there you can only paste `AI_AGENT_GUIDE.md` and run the commands yourself.

### Reports: nothing is sent without your yes

When the skill finds a **new bug in this project** or a **new firmware result**, on any firmware, it can prepare a GitHub issue. It first checks that nobody reported it, shows you the exact text and asks: *"Do you want to publish this report for review?"* Without a yes no report is sent.

- **Only from evidence:** firmware, version and result are taken from the console's own log and from answers the daemon really gave, not from what somebody says. A failure has to happen twice. A missing kstuff, a used port, a wrong PIN, an old daemon or a failure on a firmware that works for others is not reported.
- **In the report:** firmware, daemon version, the checks and their error codes, or the recorded answers and a description of the bug.
- **Not in the report:** IP address, PIN, names, accounts, file paths, game titles, raw logs.
- **Passed on a firmware that is not in the table yet?** Your console gets the normal build whether you publish the result or not. If you do, the firmware can be added to the table and nobody else has to check it.
- An issue is public and opened from your own GitHub account, so your GitHub user name is visible there. The question names the connected account; with none connected you get a link and publish it yourself.
- **Turn the offers off:** answer "No, and do not ask again", tell the agent, or run `python .claude/skills/ps5-mod-env/scripts/report.py off` (`on` brings them back). It counts for every agent on that PC.

It is only for the development of this project and its skill. The code is one short file: [`report.py`](.claude/skills/ps5-mod-env/scripts/report.py).

### Long unattended work

An agent whose turn has ended cannot wake itself up. For long unattended work start a run that continues by itself, in Claude Code for example: `/loop work through TODO.md until everything is done or blocked`.

## 🔐 Security

Every request needs a per-console PIN. If you used an earlier pre-release build, replace it with v1.0.0 or later.

| Surface | How to authenticate |
|---|---|
| HTTP `:9500` | `X-API-Key: <PIN>` header (`?key=` is accepted only for `/capture*` image URLs). Only `GET /` and `GET /health` are open. |
| Binary stream `:9501` | First line must be `AUTH <PIN>`, answered with `OK`. |
| FTP `:1337` | Any user name, password = `<PIN>`. |

The daemon also rejects requests whose `Host` is not an IP address / LAN name or whose `Origin` is another site, and sends no CORS headers. `PUT /fs` rejects incomplete bodies and writes atomically; files over 32 MB must be transferred over FTP.

**Optional challenge login (off by default):** `GET /auth/challenge` hands out a one-time nonce and the client sends `HMAC-SHA256(secret, nonce)` instead of the PIN, on HTTP, the binary port and FTP. Set `auth_secret`, `require_challenge` and `ftp_require_challenge` in `config.json`; the default stays the plain PIN so nothing breaks.

Traffic is not encrypted: use it on a network you trust. Five wrong PINs from one address lock that address for 60 seconds (30 wrong PINs from any addresses within 10 minutes lock everyone for 60 seconds). To rotate the PIN, delete `api_key` from `/data/ps5_mod_env/config.json` and reload the daemon.

## ✅ Verified on hardware (firmware 13.60)

**Other firmwares:** only 13.60 has been tested. A tester build (`make tester`, `dist/ps5_mod_env_tester.elf`) runs a quick check on the console and saves a log you can send back; see [docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md).

Tested on firmware 13.60: process/module/memory maps, read/write/freeze, value, AOB and pointer scans, private executable pages and remote calls, hardware watchpoints, breakpoints, single-step, patch probe/rollback, XML patch loading, hooks, plugin injection, suspend/resume/restart, save backup and restore, sending payloads, console reboot and shutdown, the virtual controller (including hands-free screenshots), FTP, WebUI and the MCP bridge. A **PS4 PKG (base + update) was installed from the host** with `ps5_pkg_install` and then launched.

### Title compatibility (CUSA = PS4, PPSA = PS5)

`host/tests/compat_check.py` runs 20 checks against whatever game is running (`python host/tests/compat_check.py --host <ip> --api-key <pin>`). Results on real hardware:

| Title | Type | Result |
|---|---|---|
| Stormboy (CUSA14233) | PS4 | 19/19 run, all pass |
| Black Myth: Wukong (PPSA23226) | PS5 | 19/19 run, all pass |
| Marvel's Wolverine (PPSA03671) | PS5 | 19/19 run, all pass |
| Grand Theft Auto VI (PPSA38500, 01.002.001) | PS5 | 19/19 run, all pass |

The 20th check (full eboot dump over :9501) was verified once on each title and works, but it is skipped by default because it moves 250-550 MB and needs a stable connection (`--full-dump` runs it; use a wired link or a strong signal). Checks: vmmap, modules, memory read, AOB, value and pointer scans, struct dissect, `dlsym`, threads, code cave, write + call, hook, patch probe, watchpoint, backtrace, open files, capture, save backup, perf. PS4 saves live in `savedata/<CUSA>` and PS5 saves in `savedata_prospero/<PPSA>`; backup and restore handle both. Also verified: the automatic XML patch load when a game starts (`auto_load_patches`, GTA VI), XML `mask` and `mask_jump32` lines (Stormboy; the jump page is allocated within 2 GB of the patch site), a plugin that runs code from a static array inside its own image (Stormboy), and the virtual controller's Create press for screenshots both in a game and on the home screen. A large PS5 (PPSA) PKG was installed from a USB drive through `POST /pkg/install` and the game starts (confirmed by the owner on the console). XML `mask` / `mask_jump32` lines search the live image, so on an executable image over 32 MB they report "pattern not found" by design (see the scan limitation below).

Verified on a console (Stormboy, firmware 13.60, 2026-12-22): mod packages (enable over an existing file, byte-exact disable, recovery of an interrupted install at start); atomic FTP uploads (complete, reset and early-close cases); the disk-backed `unknown` scan with a 64 MB cap (larger caps not tried); SDK 0.1 plugins `hello` and `probe` running inside the game (file log, AOB search, pad file; in-process hooks are refused by design); the automatic save backup and its failure warning; a counter hook and a path-swap detour on libkernel `open` (survivable). Redirects were verified later, see the VFS bullet under Known Limitations.

### WebUI

The Console tab has a virtual controller panel (open, close, D-pad, face buttons, L1/R1, Options, Create) and the Home tab a "Take screenshot" button that presses Create on it. The Patches tab lists the XML patches of the running game with tick boxes (the selection is remembered).

### XML patches (PS Patch System / GoldHEN / VI-Patch format)

Files go in `/data/user/patches/xml_prospero/<TitleID>.xml` (PS4: `xml_orbis`). `GET /patch/xml_list?title_id=` lists the patches, `POST /patch/xml_enable` saves a selection, `POST /patch/load_xml {title_id, names:[...]}` applies the named patches (`["*"]` = every patch that matches the game version). Verified on GTA VI 01.002.001 with the VI-Patch file (33 patches): list, select, apply, conflict check and rollback. `Address` is a link-time virtual address (ImageBase defaults to 0x400000). The files have no enable flag and some patches are alternatives (60 FPS / 40 FPS), so choose by name.

## Mod packages (verified on a console: enable, byte-exact disable, interrupted-install recovery)

A package is a folder `/data/mods/<id>/` with a `mod.json` (schema in `docs/MOD_PACKAGES.md`) plus its files. `POST /mods/enable {id}` validates it, checks conflicts with the other enabled mods (same destination, patch bytes that disagree, same VFS path), then installs it through a journal; `POST /mods/disable {id}` restores every original file. A failure at any step rolls everything back, and an install interrupted by a crash is undone when the daemon starts (or `POST /mods/recover`). Plugins are never injected automatically. The `vfs` entries are applied to a running game only when `"vfs_apply": true` is set in `config.json` (off by default, see the VFS bullet below). The journal logic is tested on a PC with a failure injected at every file operation and a simulated crash at every step; the file system layer ran on Stormboy (firmware 13.60): enable over an existing file, byte-exact disable, and recovery of an interrupted install and of an interrupted disable. Not covered: a daemon killed in the middle of a real, large copy.

## ⚠️ Known Limitations

The full, current list with causes and status is [LIMITATIONS.md](LIMITATIONS.md); open work is in [TODO.md](TODO.md); the evidence for everything that was fixed is in [docs/FIXED_LIMITATIONS.md](docs/FIXED_LIMITATIONS.md). What matters when you start:

- **One game at a time (kstuff + shadowmount+ setups).** Never launch a second title while another runs: `POST /console/launch` then fails with `sceLncUtilLaunchApp rc=0x80940010` and the running game is closed. To switch titles: `GET /proc/active`, close with `POST /console/kill`, wait for `E_NO_ACTIVE_GAME`, then `POST /console/launch`.
- **Large memory areas.** Games keep most data in direct memory (VM type `DEVICE`, several GB). A stalled read can hang the console, so scans skip it by default (`include_device: true` is only for small titles) and `/mem/read` refuses those pages unless `allow_device: true`. A live AOB scan does not read executable images over 32 MB: dump once and scan on the PC with `python -m ps5mod.imagecache scan "48 8B ?? 89" --verify` (caches by title + version, checks each hit live with a 16-byte read; hits in changing data need `--include-data` and are marked snapshot), or pass a `start` / `end` window. `include_image: true` is not stable: avoid it.
- **Direct memory reads** are possible from inside the game with the read-only plugin: `ps5mod.dmread.read_direct` (up to 4 KB) and `read_direct_range` (up to 1 MiB, about 5 KB/s); build it with `make -C sdk experiments`.
- **Snapshot scans** default to a 64 MB cap (`snapshot_cap_mb`, hard max 2 GB; larger caps were never run on a console), stop after `time_limit_s` (default 60 s, max 600 s) and can be cancelled with `/scan/reset`. A kernel read that blocks forever cannot be interrupted from user space: the limit and cancel act between chunks.
- **VFS redirects: OFF by default** (`"vfs_apply": true` in `/data/ps5_mod_env/config.json`, then restart the daemon). A hook on libkernel `open` is installed within seconds of a game starting and applies the redirects of enabled mod packages and manual `/vfs/add` entries; disabling the mod (or `POST /vfs/unapply`) restores the original bytes (`GET /vfs/status`, `POST /vfs/apply`). Verified on Stormboy: a redirected texture changed the level and the original came back after disable. Limits: only files the game has not opened yet (the game keeps files open), up to 8 redirects per game, one game at a time, close the game before restarting the daemon.
- **Plugin hooks: OFF by default** (`"plugin_hooks": true`). A plugin asks the daemon to make a function return a constant (`ps5mod_hook_ret_int`, `ps5mod_hook_remove`); the daemon applies it only for processes it injected into, only inside the game image, at most 64 hooks per plugin, and drops them when the game exits (`GET /plugin_hooks/status`, `POST /plugin_hooks/clear`). Call it from the plugin's own thread, not from `module_start`. Details: `docs/SDK_DESIGN.md`.
- **Crash reports** come from the kernel's own crash dump (signal or exception, fault address, registers, backtrace, modules; `GET /console/crash`). A console-wide kernel panic cannot be reported.
- **Hooks:** the trampoline displaces whole instructions and refuses RIP-relative or relative-branch prologues (`E_HOOK_UNSAFE_PROLOGUE`); hooks are written while the game's threads are stopped (needs kstuff; without it the write happens without stopping them, with a warning in the log); code the small decoder does not know is refused (`E_HOOK_UNKNOWN_PROLOGUE`) unless you send `allow_unknown_prologue: true`, which keeps the old 14-byte copy with a warning in the log and can crash the game.
- **Plugins:** injected by manual mapping; imports must come from `libkernel`. `mmap(PROT_EXEC)` inside a plugin gives non-executable pages; use a static array in the plugin (the whole image is a private RWX mapping) or `/exec/alloc_cave`. File logs work because the daemon creates `/data/ps5_mod_env/plugin_logs` at start.
- **Virtual controller:** the first `open` creates the device and the console assigns it to the current user (it may show its "who is using this controller" screen; the daemon presses Cross on it by itself). Call `close` when done.
- **Firmware:** everything above was verified on firmware 13.60 only. See [docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md) and the tester ELF.

Contributions, issue reports, and PRs are welcome!

**Want to help?** Everything verified so far ran on one console and firmware (13.60). Test reports from other setups are very welcome: see [`docs/TESTING_GUIDE.md`](docs/TESTING_GUIDE.md).

## Troubleshooting

| Symptom | Cause and what to do |
|---|---|
| `/health` does not answer after sending the ELF | Wait about 50 seconds. Check that `elfldr` listens on 9021 and that the jailbreak is still loaded. After a console restart, send the ELF again. |
| `E_UNAUTHORIZED` | Wrong or missing PIN. Header `X-API-Key: <PIN>`. The PIN is in the start notification and in `/data/ps5_mod_env/pin.log`. Five wrong tries lock your address for 60 seconds. |
| `E_NO_ACTIVE_GAME` | No game process. Start one; in a kstuff + shadowmount+ setup close the old one first and wait for this answer before launching. |
| `E_LOADER_NOT_READY` on plugin injection | The game is still starting. Wait for its first screen and try once more. |
| Hooks, remote calls or breakpoints fail, memory reads work | kstuff (ptrace) is missing or does not support your firmware. Run the firmware check. |
| Everything fails on a firmware other than 13.60 | The SDK kernel offsets or kstuff may not cover it. Run the tester ELF and send the log. |
| The daemon stops answering during a scan | Do not retry in a loop. Wait, and restart the console if it stays silent. Use windows or the image cache for big images. |
| A mod broke the game | `POST /patch/rollback_all`, `POST /mods/disable`, `POST /vfs/unapply`, `POST /plugin_hooks/clear`, then relaunch. |

## Architecture & Ports

| Service / Component | Port / Path | Purpose |
|---|---|---|
| HTTP/1.1 REST API + Embedded WebUI | TCP `:9500` | Low-token JSON control plane (`{"ok", "code", "data", "hint"}`), `/fs`, scanner, watchpoints, hooks, patcher, debugger, WebUI (`GET /`). Auto-shifts port if busy. |
| Raw TCP Binary Stream | TCP `:9501` | Zero-overhead streaming for `DUMP_EBOOT`, `READ_MEM`, `CAPTURE`, and `CAPTURE_LIVE`. |
| Built-In FTP Server | TCP `:1337` (fallback `:2121`) | Full POSIX FTP (`PASV`, `TYPE I`, `REST`, `LIST`, `RETR`, `STOR`, `DELE`, `MKD`, `RMD`, `RNFR`/`RNTO`, `SITE CHMOD`) with anti-brick `/data/` & `/mnt/usb0/` write whitelist. |
| Local SPRX / `shrsv` Log Ingest | UDP `127.0.0.1:9502` | Receives live debug logs from injected `.sprx` mods into `LogHub`. |
| `elfldr` Payload Loader | TCP `:9021` | Target port for deploying `dist/ps5_mod_env.elf`. |
| Panic & Fault Crash Reports | `/data/ps5_mod_env/crashes/` | `fsync()`-flushed JSON crash reports (PID, TitleID, fault RVA, registers, last 50 `klog` lines). |
| Automatic Save Backups | `/data/ps5_mod_env/backups/<TitleID>/` | Automatic snapshot before the first memory write, patch, or SPRX injection per session. |
| VFS Mod Overrides | `/data/mods/<TitleID>/` | Off by default (`vfs_apply`); applied by a hook on `open` while the game runs, see the VFS bullet. |

---

## AI-First Modding Playbooks

> **Tip for AI Agents:**
> Run memory tools (`ps5_mem_*`, scans, watchpoints, debugger, dumps) one at a time: several at once have hung the daemon and the console. Light reads (`ps5_snapshot`, `ps5_apps_list`, `ps5_storage_info`) and local host work (disassembly, XREF search) may run in parallel. See `AI_AGENT_GUIDE.md`. High-level helpers like `ps5_snapshot`, `ps5_delta`, `ps5_investigate`, and `ps5_dissect_struct` are provided for speed and convenience — feel free to use any combination of endpoints and host tools to get the user's task done quickly and thoroughly.

### Step 0 (every session, before any playbook)
1. `ps5_snapshot` → is a game running, which title and version? Only ONE game may run: to switch, `ps5_console_control kill`, wait for `E_NO_ACTIVE_GAME`, then `launch`.
2. Firmware: if it is not 13.60, run the firmware check first (`POST /tester/run`, or send the tester ELF) and stop if a line fails: the log names the likely cause. Without kstuff only memory read/write works.
3. Run memory tools (`ps5_mem_*`, scans, watchpoints, debugger, dumps) one at a time and wait for each answer. If the daemon stops answering, do not retry in a loop: tell the user.

### Playbook A: Find a Dynamic Game Value & Build a Permanent Patch / Cheat
1. `ps5_snapshot` → confirm active `TitleID`, `PID`, `ImageBase`.
2. Ask user to perform an action (or send Virtual DualSense input via `/pad/combo`) while narrowing with `POST /scan/value` (`exact` → `changed` / `increased` / `decreased`).
3. Call **`ps5_investigate(addr, watch_ms=3000)`** → arms a crash-safe `DR0` hardware watchpoint, captures `RIP`/`RVA`, `RAX–R11`, **`XMM0–XMM7` floats**, and 16 instruction bytes, then disassembles locally on the host in **1 tool call**.
4. Use **`ps5_assemble_patch`** (`nop`, `ret_true`, `ret_false`, `ret_int`, `ret_float`) to generate verified x86-64 bytes.
5. Test safely with **`ps5_patch_probe`** (`orig_hex` guard + `probe_ms=5000` auto-revert window).
6. Verify visually with **`ps5_grab_screenshot`** (or `/perf`), then persist to the Title ID profile via **`ps5_profile_update`** and export to `XML` (`xml_prospero`), `.shn`, `.mc4`, or Cheat Engine `.CT` (`ps5_export_ct`).

### Playbook B: Reverse-Engineer a Struct (Player / Vehicle / Camera)
1. Call **`ps5_dissect_struct(addr, size=512, diff_prev=false)`** → returns only non-zero fields auto-classified as `vtable`, `eboot_ptr`, `heap_ptr`, `f32`, and `i32`.
2. Perform 1 action in-game (move, take damage, enter vehicle).
3. Call **`ps5_dissect_struct(addr, size=512, diff_prev=true)`** → returns **only the exact offsets that changed** (old vs new `i32` & `f32`).
4. Call **`ps5_scan_pointers(addr)`** on the PS5 to locate static `eboot.bin` or heap pointers pointing to the struct without transferring gigabytes over LAN.

### Playbook C: Find & Call / Hook an Internal Game Function
1. Dump `eboot.bin` once via TCP `:9501`: `python host/ps5_ai_bridge.py --host <IP> dump-eboot`.
2. Search locally: `scan-strings` → `ps5_scan_xrefs_local` (`LEA [rip+disp32]` / `CALL` / `JMP`) → `ps5_disasm_local`.
3. Optionally import Ghidra/IDA names via **`ps5_import_symbols`** so all future watchpoints & disassemblies resolve to `FuncName+0xOffset`.
4. Test simple functions live via `POST /exec/call` (System V AMD64 ABI) or override return values instantly with **`ps5_hook_install(mode="ret_int"|"ret_float")`**.
5. For full custom logic (button combos, custom HUD, debounced triggers):
   - **`ps5_gen_header`** → exports `game_offsets.hpp`.
   - **`ps5_scaffold_sprx`** → generates a freestanding C++17 SPRX project (private 16 KB RX trampoline + file-backed RO `mmap` + zero libc imports).
   - Compile with `ps5-payload-sdk`, audit with **`ps5_verify_sprx`**, and live-inject via **`ps5_inject_sprx`**.

### Playbook D: Search a Big Game (executable image over 32 MB)
A live AOB scan refuses big images on purpose (it hung the console once). Do it on the PC instead:
1. `ps5_snapshot` → note the title and version (the cache is keyed by both).
2. From the `host/` folder: `python -m ps5mod.imagecache scan "48 8B ?? ?? 89" --host <IP> --pin <PIN> --verify`. The first run dumps the image (520 MB took about 86 s), later runs reuse the cache and take seconds. `--verify` checks every hit with one 16-byte live read.
3. Hits are in code. Hits in changing data are left out unless you pass `--include-data`, and are then marked snapshot: do not patch from those.
4. Turn a hit into a function: `ps5_disasm_local` on the cached dump, `ps5_scan_xrefs_local`, then Playbook C. Never use `include_image: true`.

### Playbook E: After a Crash
1. `GET /console/crash` → `signal`, `fault_addr`, `fault_module`, `fault_rip`, `fault_rva`, registers, and the report file under `/data/ps5_mod_env/crashes/`. (The WebUI Logs page shows the same.)
2. If the fault is in the game image, disassemble around `fault_rva` with `ps5_disasm_local` on a dump (`dump-eboot`) and read the instruction that faulted.
3. If you caused it (a patch, hook or plugin), remove it first: `ps5_hook_remove`, `POST /patch/rollback_all`, `POST /vfs/unapply`, `POST /plugin_hooks/clear`. Then relaunch the game and retest with `ps5_patch_probe` (auto-reverts).
4. A fault inside a Sony library usually means a bad argument you passed, not a bug in that library. A console-wide kernel panic leaves no report (the daemon dies with the console).

### Playbook F: Ship a Mod Package (files, patches, optional file redirects)
1. Build the folder `/data/mods/<id>/` with a `mod.json` (schema in `docs/MOD_PACKAGES.md`) and its files.
2. `POST /mods/validate {id}` → fix every reported conflict. `POST /mods/enable {id}` installs through a journal and rolls back by itself on any failure; `GET /mods/journal?id=` shows what happened. If the daemon was killed in the middle, `POST /mods/recover`.
3. File redirects (`vfs` entries) are applied only when the owner has set `"vfs_apply": true` in `config.json` and restarted the daemon. Never switch it on yourself. Only files the game has not opened yet can be redirected, at most 8 per game. Check `GET /vfs/status`, then confirm with `ps5_grab_screenshot`.
4. `POST /mods/disable {id}` restores every original file byte for byte. Always test disable as well as enable.

### Decision Matrix: XML Patch vs. SPRX Plugin
- **Use XML Patch (`/data/user/patches/xml_prospero/<TitleID>.xml`)** for 2–20 byte edits: 60/120 FPS unlocks, disabling Motion Blur/Vignette, FOV constants, unlocking hidden debug menus, simple `NOP` cheats.
- **Use SPRX Plugin (`/data/mods/<TitleID>/<mod>.sprx`)** for new features: custom controller button combos with debounce, HUD/menus, multi-step engine calls on the Game Thread, or custom VFS assets — zero shared `eboot.bin` code-cave collisions.

---

## Complete API & Tool Reference

### MCP Tools (`host/ps5_ai_bridge.py --mcp`)
| Category | Tools |
|---|---|
| **AI Control Plane** | `ps5_capabilities`, `ps5_snapshot`, `ps5_delta`, `ps5_wait_until`, `ps5_selftest` |
| **Debugging & Watchpoints** | `ps5_investigate`, `ps5_watchpoint`, `ps5_debug_control` (`pause`/`resume`/`regs`/`step`), `ps5_debug_threads`, `ps5_debug_backtrace`, `ps5_debug_breakpoint`, `ps5_proc_modules`, `ps5_proc_files`, `ps5_dlsym` |
| **Console, Apps, PKG & Pad** | `ps5_apps_list`, `ps5_console_control` (`launch`/`kill`/`suspend`/`resume`/`restart`/`reboot`/`shutdown`/`toast`), `ps5_pkg_install`, `ps5_storage_info`, `ps5_api` (any REST endpoint without its own tool), `ps5_install_daemon` (newest release, right ELF for the firmware), `ps5_send_payload` (auto-probes `9021`/`9020`/`9022`/`9023`), `ps5_pad_control` (`open`/`close`/`status`/`bind`/`evict`), `ps5_pad_send`, `ps5_pad_and_see` |
| **Memory & Structs** | `ps5_mem_read`, `ps5_mem_write`, `ps5_dissect_struct`, `ps5_scan_aob`, `ps5_gen_aob`, `ps5_scan_pointers`, `ps5_scan_pointer_chain`, `ps5_resolve_pointer` |
| **Hooks & Patching** | `ps5_hook_install`, `ps5_hook_remove`, `ps5_patch_probe`, `ps5_assemble_patch`, `ps5_convert_patch` |
| **SPRX & Profiles** | `ps5_verify_sprx`, `ps5_inject_sprx`, `ps5_scaffold_sprx`, `ps5_profile_update`, `ps5_gen_header`, `ps5_import_symbols`, `ps5_export_ct`, `ps5_import_ct` |
| **Host RE & Vision** | `ps5_disasm_local`, `ps5_scan_xrefs_local`, `ps5_grab_screenshot`, `ps5_convert_screenshot` |

### HTTP REST Endpoints (`http://<PS5_IP>:9500`)
- **UI & Health:** `GET /`, `GET /health`, `POST /selftest/run`, `POST /tester/run`, `GET /tester/report` (firmware check), `GET /auth/challenge`
- **AI Control Plane:** `GET /ai/capabilities`, `GET /ai/snapshot`, `GET /ai/delta`, `POST /wait/until`
- **Filesystem (Write-Whitelisted):** `GET /fs?path=...`, `PUT /fs?path=...`, `DELETE /fs?path=...`, `POST /fs?path=...&dest=...`
- **Logs & Panic Watch:** `GET /logs?since_id=&source=&filter=&tail=`, `POST /logs/ingest`, `GET /console/crash`
- **Processes & Modules:** `GET /proc/list`, `GET /proc/active`, `GET /proc/vmmap`, `GET /proc/modules`, `POST /proc/dlsym`, `POST /proc/dlsym/batch`, `POST /fs/chmod`
- **Memory & Scanning:** `POST /mem/read`, `POST /mem/write`, `POST /mem/batch`, `POST /mem/read_struct`, `POST /mem/window`, `POST /mem/dissect`, `GET/POST/DELETE /mem/freeze`, `POST /mem/freeze/clear`, `GET /mem/dump_eboot`, `POST /scan/aob`, `POST /scan/value`, `POST /scan/pointers`, `POST /scan/reset`
- **Watchpoints, Hooks, Remote Exec & Debugger:** `POST /watchpoint/set`, `POST /watchpoint/clear`, `POST /exec/alloc_cave`, `POST /exec/call`, `GET /exec/log`, `POST /hook/install`, `POST /hook/remove`, `GET /hook/list`, `POST /debug/pause`, `POST /debug/resume`, `GET /debug/regs`, `POST /debug/step`
- **SPRX & Patcher:** `POST /sprx/inject`, `GET /sprx/list`, `POST /patch/apply`, `POST /patch/probe`, `POST /patch/rollback`, `POST /patch/rollback_all`, `POST /patch/clear_cache`, `GET /patch/list`, `POST /patch/load_xml`
- **VFS, Saves & Console IO:** `POST /vfs/add`, `DELETE /vfs/remove`, `GET /vfs/list`, `POST /save/backup`, `POST /save/restore`, `GET /save/list`, `POST /console/kill`, `POST /console/launch`, `POST /console/restart`, `POST /console/reboot`, `POST /pad/inject`, `POST /pad/combo`, `POST /pad/record/start`, `POST /pad/record/stop`, `POST /pad/replay`, `GET /capture`, `GET /capture/live`, `GET /perf`, `GET/POST /overlay`
- **Apps, PKG, console and pad:** `GET /apps/list`, `GET /console/storage`, `POST /console/suspend`, `POST /console/resume`, `POST /console/shutdown`, `POST /console/toast`, `POST /pkg/install`, `POST /pkg/install_dir`, `POST /payload/send`, `POST /pad/open`, `POST /pad/close`, `GET /pad/status`, `POST /pad/bind`, `POST /pad/evict`, `GET /proc/files`, `GET /debug/threads`, `GET /debug/backtrace`, `POST /debug/bp`
- **Opt-in features:** `GET /vfs/status`, `POST /vfs/apply`, `POST /vfs/unapply`, `GET /plugin_hooks/status`, `POST /plugin_hooks/clear`
- **Mod packages:** `GET /mods/list`, `GET /mods/journal?id=`, `POST /mods/validate`, `POST /mods/enable`, `POST /mods/disable`, `POST /mods/recover`

#### New in 1.3.0

- A failed `POST /exec/call` returns the signal, fault address and registers in `data`.
- `POST /proc/dlsym/batch`: `{"symbols": [...], "modules": [...]}` returns `resolved` and `missing`.
- `POST /sprx/inject`: `"manual_map": false` uses only the system loader and returns its error (`data.sce_error`). Without the field the manual mapper is the fallback, as before.
- `POST /fs/chmod`: `{"path": "/data/...", "mode": "755"}`; FTP has `SITE CHMOD`.
- `app_ver` is also read from `param.sfo` (CUSA titles).

### Raw TCP Binary Stream (`<PS5_IP>:9501`)
Send `AUTH <key>` first (reply `OK`), then a newline-terminated command; receive an 8-byte little-endian `uint64` length followed by raw bytes:
- `DUMP_EBOOT [pid]\n` — XOM-safe full `eboot.bin` VMA dump
- `READ_MEM <pid> <hex_addr> <len>\n` — High-speed bulk memory read
- `CAPTURE_LIVE\n` / `CAPTURE\n` — Latest captured screenshot bytes

---

## Built-In Hardware & Anti-Brick Guardrails

1. **PS5 XOM Protection:** All reads use kernel `mdbg_copyout` with automatic `PROT_READ | PROT_EXEC` fallback — never crashes on execute-only `.text`.
2. **PS5 Flexible RAM Protection:** In-game anonymous trampoline allocations are capped at 16–64 KB; SPRX templates map large assets via file-backed read-only `mmap`.
3. **Zero Shared Code-Cave Collisions:** Every remote code cave and inline hook allocates a **private 16 KB RX `mmap` trampoline page**, keeping 100% compatibility with `ps5-mvfg` and `VI-Patch`.
4. **Sony NID Preflight Auditor:** `ps5_ai_bridge.py` parses `.dynsym`/`.dynstr` and blocks upload/injection if any unresolved libc/C++ symbol (`memcpy`, `memset`, `__stack_chk_fail`, etc.) exists instead of 11-char Sony `libkernel` NIDs.
5. **Filesystem Write Whitelist:** Writes/deletes/renames are strictly allowed **only inside `/data/` and `/mnt/usb0/`**. `/system`, `/preinst`, `/dev`, and path traversal are hard-blocked (`E_PATH_FORBIDDEN`).
6. **Game-Process Lock:** Memory writes, hooks, watchpoints, debugger pause/step, and SPRX injection are locked to `PPSA*` / `CUSA*` game processes (`E_SYS_PROC_LOCKED` on `SceShellCore`, `SceShellUI`, `SceSysCore` unless `unsafe_mode: true` in `/data/ps5_mod_env/config.json`).
7. **Panic & Fault Watchdog (`panic-watch`):** Real-time `/dev/klog` hook detects kernel panics, fatal traps, `SIGSEGV`, and `SceShellCore` faults, immediately `fsync()`s a crash report (with fault RVA, registers, and last 50 `klog` lines) to `/data/ps5_mod_env/crashes/`, shows a toast with the fault RVA, and disables `auto_load_patches`/`auto_load_plugins` in `config.json`.
8. **Hardware Watchpoint Cleanup:** RAII guard pauses target threads, clears `DR0–DR7`, and detaches cleanly on hit, timeout, or error.

---

## Building from Source (MSYS2 + `ps5-payload-sdk`)

```bash
export PATH=/ucrt64/bin:/usr/bin:/bin
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make clean && make -j4
```
Output: `dist/ps5_mod_env.elf` (stripped).

## Running Automated Tests

```bash
# Everything that needs no console: C++ host unit tests (JSON parser, hex/base64,
# filesystem write whitelist) + offline mock-daemon contract suite + repo consistency checks
python tests/run_all.py

# Non-destructive live verification against a PS5
python host/tests/test_api_contract.py --live --host <PS5_IP> --port 9500 --bin-port 9501
python host/tests/compat_check.py --host <PS5_IP> --api-key <PIN>
```

CI (GitHub Actions) runs the offline suite on Linux and Windows plus `ruff`. The daemon itself is built locally with
the PS5 SDK (see above); see [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md) and [CHANGELOG.md](CHANGELOG.md).

## License

Released under the [MIT License](LICENSE).
