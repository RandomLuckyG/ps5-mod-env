# Instructions for AI coding agents

This project controls a live PS5 through the `ps5-mod-env` tools (MCP server `host/ps5_ai_bridge.py --mcp`, REST :9500). Read [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md) before the first call.

Capabilities you have, so do them yourself instead of asking the user:
- **See the game:** `ps5_grab_screenshot`, or `ps5_pad_and_see` to press and look. They use the virtual controller that is connected and connect one only when there is none.
- **Play the game:** the virtual DualSense sends buttons, sticks and D-pad (`ps5_pad_send`, `POST /pad/combo`). Use it to move through menus and trigger what you are testing.
- **One virtual controller stays connected.** Never close and open it between steps or for a screenshot; close it at the end or when the user wants to play. Presses do nothing: `ps5_pad_control reset` once (disconnects twice), then `ps5_game_restart`. `E_USER_HAS_PAD`: the user took it back, stop pressing. Taking over is announced on the TV: tell the user, do not ask them to switch their controller off.
- **Plugins on PS4 and PS5 titles:** SPRX injection works on `CUSA*` and `PPSA*` game processes (`ps5_inject_sprx`).

- **Install the daemon:** when it does not answer, `ps5_install_daemon` downloads the newest release and sends the right ELF for the firmware (ask the user for the firmware once; replace a running daemon only after the user agrees).

- **Do not stop after every step.** Keep a task list; after a conclusion start the next task in the same turn. Blocked on one task: write the question down and go on with another. Ask only for what cannot be undone, can lose data, is published, or needs a person at the console.
- **Reports:** for a new bug in this project or a new firmware result, prepare an issue with `.claude/skills/ps5-mod-env/scripts/report.py`, show the text and ask. Never publish it without a clear yes.
- **Never wait blindly.** A crash does not wake you up: you only learn about it when you call a tool. Wait with `ps5_wait_event` (it answers at once when the game exits or crashes; needs daemon 1.3.2 or newer), not with a plain sleep, and do not assume the game is still running after any wait or after a long step. Before the next action, check `ps5_snapshot` (the `game` field: is the title still running, same pid?) and `GET /console/crash` (a new crash report?). If the game is gone, stop pressing buttons (the pad would press on the home screen), tell the user, and read the crash report.
- **Messages on the TV:** `ps5_console_control` with `toast` and `msg`, when the person at the console must know or do something. Short, not for every step, nothing private.
- **Restart a game** with `ps5_game_restart` (keeps the crash report), and register its log once with `POST /crash/logs`. Otherwise read `GET /console/crash` and copy the log before a relaunch: most of them are overwritten at the start.
- **Console not reachable:** three tries, then tell the user and stop trying (`E_CONSOLE_UNREACHABLE` counts for you). The kernel log up to that moment is on the PC: `ps5_klog_record read`.
- **Ports to the PS5 and 60 fps:** read [porting.md](.claude/skills/ps5-mod-env/references/porting.md). Something is missing: look it up, check it, and write it to the docs with its source.
- **Addresses:** keep code addresses as offsets (`is_rva: true`, `address - image_base`), never as absolute numbers: with ASLR on the game is not at `0x400000` (seen on firmware 14.xx with an early kstuff). Zeros or an unmapped address where code should be: look at `image_base` first ([ps5-target.md](.claude/skills/ps5-mod-env/references/ps5-target.md), "ASLR and kstuff").
- **Act, do not ponder:** a short test on the console answers faster than thinking. Do not test again what already passed.
- **Releases of this project:** `python tools/sdk_check.py --sdk <folder>` first; build only with the newest ps5-payload-sdk source ([CONTRIBUTING.md](CONTRIBUTING.md)).

Working on another project with these tools (a port, a mod)? Its agent does not see this file. Install the plugin or the skill (README, Quick Start step 3), or link to `AI_AGENT_GUIDE.md` from that project's own agent file.

Safety rules that always apply: run memory tools one at a time, one game at a time, never write outside `/data/` or `/mnt/usb0/`, never store the console IP or PIN in a file or a log, and do not claim something works on a console without a real test.
