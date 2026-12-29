# Instructions for AI coding agents

This project controls a live PS5 through the `ps5-mod-env` tools (MCP server `host/ps5_ai_bridge.py --mcp`, REST :9500). Read [AI_AGENT_GUIDE.md](AI_AGENT_GUIDE.md) before the first call.

Capabilities you have, so do them yourself instead of asking the user:
- **See the game:** open the virtual controller (`ps5_pad_control open`), press Create, read the image with `ps5_grab_screenshot` (or use `ps5_pad_and_see`).
- **Play the game:** the virtual DualSense sends buttons, sticks and D-pad (`ps5_pad_send`, `POST /pad/combo`). Use it to move through menus and trigger what you are testing.
- **Plugins on PS4 and PS5 titles:** SPRX injection works on `CUSA*` and `PPSA*` game processes (`ps5_inject_sprx`).

Safety rules that always apply: run memory tools one at a time, one game at a time, never write outside `/data/` or `/mnt/usb0/`, never store the console IP or PIN in a file or a log, and do not claim something works on a console without a real test.
