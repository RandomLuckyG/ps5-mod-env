# Instructions for AI coding agents

This project controls a live PS5 through the `ps5-mod-env` tools (MCP server `host/ps5_ai_bridge.py --mcp`, REST :9500). Read [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md) before the first call.

Capabilities you have, so do them yourself instead of asking the user:
- **See the game:** open the virtual controller (`ps5_pad_control open`), press Create, read the image with `ps5_grab_screenshot` (or use `ps5_pad_and_see`).
- **Play the game:** the virtual DualSense sends buttons, sticks and D-pad (`ps5_pad_send`, `POST /pad/combo`). Use it to move through menus and trigger what you are testing.
- **Plugins on PS4 and PS5 titles:** SPRX injection works on `CUSA*` and `PPSA*` game processes (`ps5_inject_sprx`).

- **Install the daemon:** when it does not answer, `ps5_install_daemon` downloads the newest release and sends the right ELF for the firmware (ask the user for the firmware once; replace a running daemon only after the user agrees).

- **Do not stop after every step.** Keep a task list; after a conclusion start the next task in the same turn. Blocked on one task: write the question down and go on with another. Ask only for what cannot be undone, can lose data, is published, or needs a person at the console.
- **Reports:** for a new bug in this project or a new firmware result, prepare an issue with `.claude/skills/ps5-mod-env/scripts/report.py`, show the text and ask. Never publish it without a clear yes.
- **Never wait blindly.** A crash does not wake you up: you only learn about it when you call a tool. Wait with `ps5_wait_event` (it answers at once when the game exits or crashes; needs a daemon newer than 1.3.0), not with a plain sleep, and do not assume the game is still running after any wait or after a long step. Before the next action, check `ps5_snapshot` (the `game` field: is the title still running, same pid?) and `GET /console/crash` (a new crash report?). If the game is gone, stop pressing buttons (the pad would press on the home screen), tell the user, and read the crash report.
- **Before a relaunch** read `GET /console/crash` and copy the game's or plugin's own log: most of them are overwritten at the start.

Working on another project with these tools (a port, a mod)? Its agent does not see this file. Install the plugin or the skill (README, Quick Start step 3), or link to `AI_AGENT_GUIDE.md` from that project's own agent file.

Safety rules that always apply: run memory tools one at a time, one game at a time, never write outside `/data/` or `/mnt/usb0/`, never store the console IP or PIN in a file or a log, and do not claim something works on a console without a real test.
