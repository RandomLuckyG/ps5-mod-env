# Instructions for AI coding agents

This project controls a live PS5 through the `ps5-mod-env` tools (MCP server `host/ps5_ai_bridge.py --mcp`, REST :9500). Read [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md) before the first call.

Capabilities you have, so do them yourself instead of asking the user:
- **See the game:** open the virtual controller (`ps5_pad_control open`), press Create, read the image with `ps5_grab_screenshot` (or use `ps5_pad_and_see`).
- **Play the game:** the virtual DualSense sends buttons, sticks and D-pad (`ps5_pad_send`, `POST /pad/combo`). Use it to move through menus and trigger what you are testing.
- **Plugins on PS4 and PS5 titles:** SPRX injection works on `CUSA*` and `PPSA*` game processes (`ps5_inject_sprx`).

- **Never wait blindly.** A crash does not wake you up: you only learn about it when you call a tool. Do not wait with a plain sleep and do not assume the game is still running after any wait or after a long step. Before the next action, check `ps5_snapshot` (the `game` field: is the title still running, same pid?) and `GET /console/crash` (a new crash report?). If the game is gone, stop pressing buttons (the pad would press on the home screen), tell the user, and read the crash report.

Safety rules that always apply: run memory tools one at a time, one game at a time, never write outside `/data/` or `/mnt/usb0/`, never store the console IP or PIN in a file or a log, and do not claim something works on a console without a real test.
