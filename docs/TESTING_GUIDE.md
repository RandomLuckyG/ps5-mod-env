# Help test ps5-mod-env

Everything in this project that is marked "verified on a console" was tested on **one console, one firmware (13.60) and one main
game**. Reports from other setups are the most useful contribution you can make. You do not need to write code.

## What helps most
- A different **firmware version** (anything other than 13.60) or a **PS5 model** other than the one in the reports.
- A different **game** (PS5 or PS4), especially a large one (image over 32 MB) and an offline one.
- Anything that **crashed, hung or behaved oddly**, with the exact steps.

## Before you start
- A jailbroken PS5 with `elfldr` listening on port 9021, and the game you want to test (offline is safest).
- **Back up your saves first.** You accept the risk of running homebrew on your console.
- Use only the ELF from the **latest GitHub release**, and check its SHA-256 against the value in the release notes.
- Your console IP and the 6-digit PIN are **private**: never paste them into an issue, a report, a screenshot or an AI chat that keeps logs.
  Use environment variables (`PS5_HOST`, `PS5_PIN`) for commands.

## The rules the tests follow
1. Read-only tests first. Nothing is written to a game's memory or installed without you saying yes.
2. **Stop at the first failure, hang or crash.** Do not retry in a loop, redeploy or reboot to "see if it works now". Collect the logs.
3. Memory tools run one at a time.

## What to run (from a checkout of this repository, Python 3 only, no packages needed)
```
python host/ps5_ai_bridge.py --host $PS5_HOST send-payload dist/ps5_mod_env.elf --port 9021   # or the ELF from the release
python host/tests/test_api_contract.py --live --host $PS5_HOST --api-key $PS5_PIN
python host/tests/compat_check.py --host $PS5_HOST --api-key $PS5_PIN          # with a game running
```
Optional, only if you agree to it: `host/tests/ftp_integrity_live.py ... --yes` (writes under `/data/ps5_mod_env/_ftp_test`) and
`host/tests/scan_snapshot_live.py ... --cap-mb 64 --yes` (writes a 64 MB temporary file).
A `SKIP` is fine. A `FAIL` is a finding.

## Letting an AI assistant guide you
Paste the prompt below into your AI assistant (with the repository available to it). Replace `<TAG>` and `<SHA256>` with the values from the release page.

```text
You are helping me test a PS5 homebrew tool, "ps5-mod-env" (https://github.com/RandomLuckyG/ps5-mod-env),
release <TAG>. I own the console, it is jailbroken, and I accept the risk. Guide me step by step and write a test report.
Do not guess.

SAFETY RULES (follow strictly):
1. Never ask me to paste my console IP or PIN into the report, and never write them in any file or log you create.
   Use the environment variables PS5_HOST and PS5_PIN in commands.
2. Download the ELF only from the GitHub release page and check its SHA-256 against <SHA256> before sending it.
3. STOP at the first failure, hang or crash. Do not retry, redeploy or reboot on your own. Collect GET /logs and GET /health and
   tell me what happened.
4. Read-only tests first. Never write to the game's memory or install anything without asking me.
5. Anything that changes the console (writing outside /data/ps5_mod_env, patching memory, rebooting): ask me first.
6. Run memory tools one at a time.

STEPS:
A. Read README.md, LIMITATIONS.md and this guide. Ask me for: console model, firmware version, the game (title id) and whether
   my saves are backed up.
B. Help me send the ELF to elfldr (port 9021), then check http://$PS5_HOST:9500/health. The PIN is shown in a console
   notification at the first start.
C. With the game running, run test_api_contract.py --live and compat_check.py (commands above) and show me the PASS/FAIL list.
D. Optional, only if I agree: ftp_integrity_live.py and scan_snapshot_live.py.
E. Write the report below without my IP, PIN, account names or save data.

REPORT:
- Console model / firmware:
- Game (title id, version), online or offline:
- ELF release tag, SHA-256 verified (yes/no):
- Each test: name, PASS/FAIL/SKIP, exact error code/message for failures:
- Did the game or the daemon crash, hang or need a restart? What was happening:
- Last 30 lines of GET /logs (IP and PIN removed):
- Anything surprising:
```

## Sending your report
Open an issue titled `Test report: <firmware> / <game>` and paste the report. For a crash, also attach the newest file from
`/data/ps5_mod_env/crashes/` after removing anything personal. If you are unsure whether something is private, leave it out.

## Other ways to help
- Fix a documentation line that does not match what you saw.
- Tell us a firmware where a limitation in `LIMITATIONS.md` behaves differently.
- Contribute code: see `CONTRIBUTING.md`.
