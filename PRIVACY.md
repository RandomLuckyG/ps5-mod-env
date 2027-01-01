# Privacy

This page covers the Claude Code plugin, the PC tools (`host/`), the agent skill and the daemon of ps5-mod-env. It describes what the code in this repository does. Last checked against the code: 2026-12-31.

**In short:** there is no telemetry, no analytics and no server of this project. The tools talk to your console over your own network and to GitHub. Nothing is published without your yes. Your AI provider sees what the tools answer.

## Internet requests

All of them go to GitHub, over HTTPS. The PC tools send no other internet requests, and no internet address was found in the source of the daemon.

| When | Host | What |
|---|---|---|
| The skill's look for news, at most once a day (`update_check.py`) | `raw.githubusercontent.com`, `api.github.com` | Reads the published skill files and the name of the newest release. The text is shown as information; nothing is installed. |
| Installing or updating the daemon (`ps5_install_daemon`, `install-daemon`) | `raw.githubusercontent.com`, `api.github.com`, `github.com`, `release-assets.githubusercontent.com` | Reads the compatibility table and the release, downloads the ELF and its checksums. Your firmware version is not sent. |
| Preparing a report (`report.py`) | `raw.githubusercontent.com`, `api.github.com` | Reads the compatibility table, the newest release and the existing issues, to see whether it is already known. With the GitHub CLI `gh` installed, it asks `gh` which account is signed in, so that the question can name it. |
| Publishing a report, only after your yes | `api.github.com` or your browser | Creates a public GitHub issue from your own account. |

GitHub sees your IP address and a fixed program name such as `ps5-mod-env-bridge`, like for any download. The requests contain no console address, PIN, game or identifier. GitHub's own [privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement) applies. Installing and updating the plugin itself is done by Claude Code, not by this code.

## Traffic to the console

The bridge connects to the address you entered: HTTP `:9500`, binary stream `:9501`, FTP `:1337`, and the payload loader on `:9021` (`:9020`, `:9022` and `:9023` are tried when no port is given).

**This traffic is not encrypted, and the PIN travels with it in clear text by default.** Anyone who can read your network traffic can read it. Use it on a network you trust and never forward the ports to the internet. More, and an optional login that does not send the PIN: [SECURITY.md](SECURITY.md).

## What is stored on the PC

| Where | What |
|---|---|
| `~/.ps5-mod-env/calls.jsonl` | The last 300 tool calls: time, tool name (for `ps5_api` also the endpoint, without its parameters), result code, and up to 80 short values of the answer (numbers and texts up to 60 characters). This can include game names, title ids, file paths on the console and values read from memory. IPv4 addresses, 6-digit numbers and fields named like a key, PIN, password, user or account are left out. It is evidence for bug reports and is never uploaded. |
| `~/.ps5-mod-env/` (other files) | Firmware check logs of your console (`firmware-check-*.txt`, with the game that ran, and `checks.json`), firmwares that passed (`passed-firmwares.json`), your answers to report offers (`report-answers.json`), the "no reports" setting (`reports-off`), the date of the last look for news (`last-update-check`) |
| Plugin: `~/.claude/plugins/data/<plugin id>/`. Without the plugin: `host/cache/` and `host/profiles/`, or the folders in `PS5MOD_CACHE` and `PS5MOD_PROFILES` | Downloaded releases, screenshots, recordings of the console's log (`klog/`, the last 20 files, without the PIN and the console's address; they can hold game and account names), lists of copied files (`sync/`), dumps of game images, and profiles (offsets, patterns and symbols per title) |
| A path you or the agent chose | Screenshots, files copied over FTP, generated plugin projects |
| The system's temporary folder | The text of a prepared report (`ps5-report-*`), which stays there; short-lived files for conversion and disassembly, deleted after use |

## The PIN and the console's address

- **Claude Code plugin:** the PIN is marked as sensitive, so Claude Code keeps it in its credential store. The address is not marked as sensitive and is kept in Claude Code's `settings.json`. Both are handed to the bridge as environment variables.
- **Other clients** (Codex, Gemini CLI, a hand-written MCP config): the PIN is in that client's settings file, usually as plain text.
- **On the console:** in clear text in `/data/ps5_mod_env/config.json` and `/data/ps5_mod_env/pin.log`.

The bridge does not write the PIN or the address to a file of its own.

## What is stored on the console

Under `/data/ps5_mod_env/`: settings and PIN, logs, crash reports, the firmware check and automatic save backups. Mods and patches you install are in `/data/mods/` and `/data/user/patches/`.

## Your AI provider

The agent works by reading tool results. Everything a tool returns goes to the AI service you use, under that service's terms: console and game state, memory values, logs, file contents the agent reads, and screenshots it opens. A screenshot can show your user name or messages on the screen. This project has no influence on what that service stores.

## Reports

A report is offered only for a new bug in this project or a new firmware result. You see the exact text first, and it is published only after a clear yes to that text. It holds the firmware, the daemon version, and the checks or recorded answers. The script refuses text that looks like an address, PIN, email, path, title id, link or key; read the text yourself as well, because no filter is perfect. The issue is public and shows your GitHub user name. Turn the offers off with `python .claude/skills/ps5-mod-env/scripts/report.py off`. Details: [docs/REPORTS.md](docs/REPORTS.md).

## Delete your data

1. **PC:** delete the folder `~/.ps5-mod-env`. This also forgets the "no reports" setting and which firmwares passed the check.
2. **Plugin:** `claude plugin uninstall ps5-mod-env@ps5-mod-env`. Claude Code deletes the plugin's data folder with the last installation, unless you choose to keep it.
3. **Without the plugin:** delete `host/cache/` and `host/profiles/` in the clone, the copied skill folder, and the entry with the PIN in your client's settings.
4. **Console:** delete `/data/ps5_mod_env/` over FTP and restart the console. **Your automatic save backups are in there:** copy `backups/` first if you want to keep them.
5. **A published report:** ask for its removal in GitHub Issues. Copies made by others cannot be recalled.

## Contact

Questions about privacy: [GitHub Issues](https://github.com/RandomLuckyG/ps5-mod-env/issues). An issue is public, so leave out personal details. Security problems: see [SECURITY.md](SECURITY.md).
