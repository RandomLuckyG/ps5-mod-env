# PS5 Mod Env: all in one for PS5 mods, ports and debugging, by hand or with an AI agent

[![Release](https://img.shields.io/github/v/release/RandomLuckyG/ps5-mod-env)](https://github.com/RandomLuckyG/ps5-mod-env/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/RandomLuckyG/ps5-mod-env/total?label=downloads)](https://github.com/RandomLuckyG/ps5-mod-env/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/RandomLuckyG/ps5-mod-env/ci.yml?branch=main&label=CI)](https://github.com/RandomLuckyG/ps5-mod-env/actions/workflows/ci.yml)
[![Tested on firmware 13.60](https://img.shields.io/badge/tested%20on%20firmware-13.60-blue)](docs/FIRMWARE_COMPATIBILITY.md)
[![License: MIT](https://img.shields.io/github/license/RandomLuckyG/ps5-mod-env)](LICENSE)

An all-in-one homebrew workbench for the PS5: mod games, bring games from other consoles and the PC over, debug and reverse engineer. A daemon on the console, a WebUI, and MCP tools for Claude Code, Codex and Gemini CLI.

> **Unofficial project.** Not affiliated with, authorized or endorsed by Sony Interactive Entertainment. For your own console and the games you own, single-player and offline. It provides no games and no support for piracy.

## Ask for it in plain words

With the plugin installed, you can write for example:

- *"My console is on firmware 13.60. Install ps5-mod-env on it and check that it runs."*
- *"Find the address of my health in this game and make a patch that keeps it full."*
- *"The game just crashed. Read the crash report and tell me what caused it."*
- *"Write a small plugin for this game that writes to a log file, inject it and test it."*
- *"Look at this folder: what does this game need to run on my PS5, and where do we start?"*
- *"Take a screenshot of the game and walk through the menu to the graphics settings."*

## Install the Claude Code plugin

```
/plugin marketplace add RandomLuckyG/ps5-mod-env
/plugin install ps5-mod-env@ps5-mod-env
```

It asks for the console's address and the PIN, and needs Python 3 on the PC and a jailbroken console with elfldr and kstuff (see [Requirements](#requirements)). No daemon on the console yet? Enter `000000` as the PIN and ask Claude to install it. Details, Codex and Gemini CLI: [Quick Start](#quick-start-30-seconds).

### What the plugin runs, fetches and stores

| | |
|---|---|
| **Runs on the PC** | The MCP server `host/ps5_ai_bridge.py` (Python, standard library only), and two skill scripts: [`update_check.py`](.claude/skills/ps5-mod-env/scripts/update_check.py) once a day and [`report.py`](.claude/skills/ps5-mod-env/scripts/report.py) when there is something to report. When needed they start `objdump` / `llvm-objdump` (disassembly), Windows PowerShell (screenshot conversion) or `gh` (reports). |
| **Runs on the console** | The daemon, sent only when you or the agent ask for it. After that whatever you ask for: memory writes, hooks, plugins, button presses, package installs. |
| **Fetches from the internet** | GitHub only: the daily look for a newer version (shown to you, never followed or installed by itself), the compatibility table, the daemon's release files (SHA-256 checked) and the list of existing issues before a report is offered. No telemetry. |
| **Sends to the internet** | Nothing, except a GitHub issue after you said yes to its exact text. |
| **Talks to the console** | Over your own network, **not encrypted**, with the PIN: HTTP `:9500`, binary stream `:9501`, FTP `:1337`, payload loader `:9021`. |
| **Stores on the PC** | `~/.ps5-mod-env/` (a record of the last 300 tool calls without IP addresses and PINs, firmware checks, report answers), the plugin's data folder (downloads, screenshots, profiles, and recordings of the console's log, which can hold game and account names). The PIN is in Claude Code's credential store. |
| **Your AI provider sees** | Every tool result, including screenshots and files the agent reads. |

The complete list and how to delete everything: [PRIVACY.md](PRIVACY.md).

---

## What is in it

- **PS5 Daemon (`dist/ps5_mod_env.elf`):** All-in-one standalone stripped C++17 ELF built with `ps5-payload-sdk` (`-Os`, about 1.2 MB in the current build; the v1.1.0 release was 870 KB), loaded via `elfldr` (`:9021`) alongside `kstuff`. Protected by a per-console **6-digit PIN** on HTTP `:9500` (REST API + embedded WebUI), raw TCP binary stream `:9501`, and **built-in high-speed FTP server `:1337`** (auto-fallback `:2121`) — no external `ftpsrv` required.
- **Host CLI & MCP Server (`host/ps5_ai_bridge.py`):** Zero-required-dependency Python 3 bridge that offloads heavy reverse engineering (x86-64 disassembly, ASCII/UTF-16 string & `LEA [rip+disp32]` XREF search, Ghidra/IDA symbol maps, `XML`/`JSON`/`.shn`/`.mc4`/Cheat Engine `.CT` conversion, x86-64 patch assembly presets, `.jxr` HDR → JPEG/PNG conversion, Sony NID preflight auditing, `game_offsets.hpp` & freestanding SPRX scaffolding) to the PC.
- **For ports and mods of older games:** a check that recognizes PS1, PS2, PS3, PS4, Xbox 360, N64 and PC games and says which ways to the PS5 exist, fast upload of changed files, restart with crash report and picture, and measuring. It is the workbench, not a finished port: [docs/PORTING.md](docs/PORTING.md).
- **PS5 → PC Screenshot Bridge:** Streams the latest captured PS5 screenshot over TCP :9501 and converts HDR .jxr captures to JPEG/PNG on the host (a capture can be triggered without touching the console through the virtual controller: open the pad and press Create; verified on Stormboy, firmware 13.60).

> **For AI agents (read this first):** you can look at the game and play it yourself. Press buttons with `ps5_pad_send` / `ps5_pad_and_see` and take a screenshot with `ps5_grab_screenshot`; one virtual controller is connected when needed and stays connected. SPRX plugins can be injected into PS4 (`CUSA*`) and PS5 (`PPSA*`) game processes. Do not ask the user to take screenshots or press buttons for you. Full rules: [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md).

**The short version with an AI:** send `ps5_mod_env.elf` to the console (port 9021), connect your AI tool (Claude, Codex, Cursor, Gemini) to the MCP server `host/ps5_ai_bridge.py --mcp` with the 6-digit PIN, and ask it for what you want in plain words, for example "find the address of my health in this game" or "make a plugin that does X and test it". The agent starts and plays the game with the virtual controller, looks at screenshots, scans memory and tests patches by itself. Setup steps are in [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md).

![PS5 Mod Env WebUI](docs/webui.png)
![Scanner with the floating controller](docs/webui-controller.png)

## Requirements

- A jailbroken PS5 that can run payloads through `elfldr` (port 9021). Memory read/write, the scanner, FTP and the WebUI need nothing more. Remote calls, hooks, breakpoints, watchpoints, backtraces and plugin injection also need **kstuff** (ptrace) for your firmware. On 14.xx pick one that turns ASLR off ([which one](docs/FIRMWARE_COMPATIBILITY.md#which-kstuff-and-aslr)).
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

> **PIN:** on first start the daemon generates a 6-digit PIN and stores it in `/data/ps5_mod_env/config.json`. At every start a PS5 notification shows the address of the WebUI and the PIN, three times. Pass it to the bridge with `--api-key` or the `PS5_API_KEY` environment variable, enter it when the WebUI asks, and use it as the FTP password. Five wrong attempts from one address lock that address for 60 seconds. If you missed the notification, the PIN is also in `/data/ps5_mod_env/pin.log`.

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
- **Check that it runs:** `curl http://<PS5_IP>:9500/health` answers `{"ok":true,...,"status":"up","version":"1.3.3"}` about 50 seconds after sending the ELF.
- **Embedded WebUI:** Open `http://<PS5_IP>:9500/` in any browser (start games, find and save values, see the code behind them, hooks, patches, plugins, files, crash reports, live log, and a drawn controller that works on every page: [docs/USAGE.md](docs/USAGE.md)).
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
Once connected, the user only has to give a high-level goal (e.g., *"Find the player stamina address and make an XML patch"* or *"Find the function that starts the car and add a button combo"*). The AI can execute the full workflow autonomously using the [playbooks](docs/PLAYBOOKS.md).

### 3. Claude Code: install it as a plugin (tools and rules in every project)

```
/plugin marketplace add RandomLuckyG/ps5-mod-env
/plugin install ps5-mod-env@ps5-mod-env
```

It asks for the console's address and the PIN (kept in Claude Code's credential store, not in a settings file) and needs Python 3 on the PC. You get the `ps5_*` tools without the config of step 2, and a skill with the short rules: work on without stopping, notice a crash while waiting, use the controller and screenshots. Once a day the skill looks whether this repository has new rules. It only tells you what is new and how to update: the agent follows new rules after you updated, never straight from the download. The daemon on the console is still needed (step 1).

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

**Update:** `claude plugin marketplace update ps5-mod-env`, then `claude plugin update ps5-mod-env@ps5-mod-env`, then `/reload-plugins`.

### Reports: nothing is sent without your yes

When the skill finds a new bug in this project or a new firmware result, it can prepare a GitHub issue. It shows you the exact text and asks. Without a yes nothing is sent, and you can turn the offers off for good. What is in a report and what is not: [docs/REPORTS.md](docs/REPORTS.md).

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

## Documentation

| Page | What is in it |
|---|---|
| [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md) | The complete manual for an AI agent |
| [docs/PLAYBOOKS.md](docs/PLAYBOOKS.md) | Step by step: find a value, a struct, a function, search a big game, after a crash, ship a mod |
| [docs/API_REFERENCE.md](docs/API_REFERENCE.md) | All MCP tools, REST endpoints, ports, the binary stream, built-in guardrails |
| [docs/PORTING.md](docs/PORTING.md) | Bringing a game from another console or the PC to the PS5: tools, ways, 60 fps, lessons |
| [modding.md](.claude/skills/ps5-mod-env/references/modding.md), [porting.md](.claude/skills/ps5-mod-env/references/porting.md) | What the skill knows: kinds of mods, tools for each engine and console, frame generation |
| [consoles.md](.claude/skills/ps5-mod-env/references/consoles.md), [ps5-target.md](.claude/skills/ps5-mod-env/references/ps5-target.md) | In depth: each old console and its traps; the PS5 as the target, memory, Vulkan, speed, 60 fps |
| [emulators.md](.claude/skills/ps5-mod-env/references/emulators.md) | Old games on the PS5: which emulator, folders, settings, speed, patches and your own cheats |
| [docs/USAGE.md](docs/USAGE.md) | WebUI, XML patches, mod packages |
| [docs/VERIFIED_ON_HARDWARE.md](docs/VERIFIED_ON_HARDWARE.md) | What was tested on a console and with which games |
| [docs/FIRMWARE_COMPATIBILITY.md](docs/FIRMWARE_COMPATIBILITY.md) | Firmware table, the tester build, how to read its log |
| [LIMITATIONS.md](LIMITATIONS.md) | Open limits and details for everyday use |
| [PRIVACY.md](PRIVACY.md), [SECURITY.md](SECURITY.md) | What is stored and sent; the threat model |

## ⚠️ Known Limitations

What matters when you start. Details and causes: [LIMITATIONS.md](LIMITATIONS.md); open work: [TODO.md](TODO.md); evidence for what was fixed: [docs/FIXED_LIMITATIONS.md](docs/FIXED_LIMITATIONS.md).

- **Firmware:** only 13.60 has been tested.
- **One game at a time.** Close the running game and wait for `E_NO_ACTIVE_GAME` before you launch another.
- **One memory operation at a time**, no reads of `DEVICE` memory and no live scan of an executable image over 32 MB: these have hung the console. Search big games on the PC ([Playbook D](docs/PLAYBOOKS.md)).
- **File redirects and plugin hooks are off by default** (`vfs_apply`, `plugin_hooks` in `config.json`).
- **Hooks, remote calls, breakpoints and plugins need kstuff** for your firmware.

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

The source code is released under the [MIT License](LICENSE). The ready-made ELF files contain parts of the GPL-licensed ps5-payload-sdk and are distributed under GPL-3.0-or-later: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
