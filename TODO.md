# TODO: work that needs the console (owner is away from it)

**Order of work when the owner is at the console ("continue the process"):** (1) Part 1 session, Part 1 ELF only; (2) results into PLAN.md, owner approves (Gate 1); (3) replace the old v1.1.1 release with the tested ELF; (4) merge branch `review-fixes` through a pull request with green CI; (5) Part 2 experiments one at a time, each with the owner's approval of exact steps, risk and undo. Details: "CURRENT PROCESS" at the top of PLAN.md. Console address and PIN come only from the chat and go only into environment variables.


Rules: stop at the first failure, hang or crash; no retry, redeploy or reboot; never write the console IP or PIN to a file; the exact ELF
that was built and hashed for the release is the only one that may be deployed.
Everything that can be done on a PC is done first; this list only holds what must wait for the console.

## Part 1: v1.1.1 console tests (approved by the owner for the final ELF only)
- [ ] Record the final ELF: commit and SHA-256 (in `PLAN.md`), deploy exactly that file.
- [ ] Stormboy (CUSA14233): `test_api_contract.py --live`, `compat_check.py`, `ftp_integrity_live.py --yes`, `/mods/*` round trip,
      `hello` plugin (needs the daemon to have created `plugin_logs`), then `scan_snapshot_live.py --cap-mb 64 --yes` **5 times in a row**.
- [ ] Black Myth: Wukong: back up its saves first, then the live suite and `compat_check.py` only (nothing else).
- [ ] After the run: daemon warnings/errors from `GET /logs`, whether the game still runs, firmware version.

## Part 2: experiments (each one needs the owner's approval of exact steps, risk and undo, Stormboy first)
Nothing in this section may start before "GATE 1" (publish of v1.1.1) is approved and, per experiment, "GATE 2".
- [ ] 1. Large executable image: dump once, cache by title and version, scan on the PC (dump moves 250-550 MB; needs a stable connection).
- [ ] 2. VFS: harmless visible change to a file the game reads; which file version is used (`patch0` or base).
- [ ] 3. Direct memory: small reads from inside the game (mapping permissions first, small limits, timeout).
- [ ] 4. Crash address: catch the signal inside the game, record registers, pass it on.
- [ ] 5. SDK hooks: permission design, owner approval before building.
- [ ] 6. Optional challenge-response PIN login (PC work first; a console check at the end).
- [ ] Carried over: snapshot scan with a larger cap, interrupted large mod copy, notification visibility, PPSA PKG install, supervised research run.

## Final v1.1.1 ELF (deploy exactly this)

- Built from `main` at merge commit `6caeda8` (the build is not byte-reproducible, so a rebuild gives another hash; the first hash recorded earlier was lost when `dist/` was rebuilt). Saved copy: `../ps5-mod-env-artifacts/ps5_mod_env_part1_main_6caeda8.elf` (outside the repo), 1,083,528 bytes
- SHA-256 `843c22cad8bd740cf57fc5d2d9fb6aca9474715276ee52c6889a1641258ac084` (check with `sha256sum` before sending)

## How to run the sessions (runner: `host/tests/console_session.py`)

IP and PIN only through the environment (never in a file). Add `--dry-run` first to see the plan without touching anything.

```
PS5_HOST=<ip> PS5_PIN=<pin> python host/tests/console_session.py stormboy --elf <approved elf> --sha256 <approved sha> --deploy
PS5_HOST=<ip> PS5_PIN=<pin> python host/tests/console_session.py wukong --title-id <PPSA id> --yes-backup
PS5_HOST=<ip> PS5_PIN=<pin> python host/tests/console_session.py challenge   # Part 2 item 6, needs the part2 ELF
```

The runner stops at the first failure or a step that takes over 15 minutes, collects `/health`, `/proc/active`, `/perf` and the daemon log, and writes a redacted log under `host/cache/console_logs/`. Part 2 steps and risks: `docs/CONSOLE_EXPERIMENTS.md`.

## From an outside review (2026-12-23), in this order
- [ ] Finish the Part 1 console tests and publish (above).
- [ ] Console check of the page-protection restore (read of an execute-only page, then `GET /debug` / ptrace still usable); needs the ELF built from branch `review-fixes`.
- [ ] One complete recorded demo on an offline game: find a value, patch it, XML patch that works, driven by the agent (the supervised research run, checklist item 10, never ran).
- [ ] Patch porting on a real pair of dumps (needs two versions of one title; today only synthetic data).
- [ ] Real crash address (Part 2 item 4).
- [ ] 3-5 outside testers with other firmwares and games (all verification so far is firmware 13.60, one console).
- [ ] Freeze for now: Lua, VFS and new SDK features (95 API routes is a lot for one maintainer); Part 2 items 2 and 5 stay experiments only.

## Part 1 console session, 2026-12-23 (Stormboy, ELF SHA-256 843c22ca...ac084, firmware 13.60)

Real results so far (logs in host/cache/console_logs/, git-ignored):
- Passed: deploy, version 1.1.1, live suite (14 tests, 2 skipped on purpose), compat_check 19/20 (dump-eboot skipped on purpose), FTP integrity, mods round trip, hello plugin, snapshot scan 1 of 5 (64 MB cap, truncated flag correct).
- One compat_check run earlier failed once at `watchpoint/set` (E_NET, hint not recorded); two later runs passed it (hits=0, hits=4). Cause unknown, not reproduced. Watchpoint code was not changed in Part 1.
- **The console stopped answering during snapshot scan 2 of 5** (health, HTTP and elfldr port 9021 all timed out afterwards). Cause unknown. Daemon log and game state from the moment of the crash were not collected because the console was already unreachable.
- Not run: scans 3-5, Wukong. Part 1 is NOT verified on a console until 5 scans in a row pass.
- Runner fixes made on the PC: compat_check exit code ignores deliberate SKIPs; failures print the error hint.

## Console rule found 2026-12-23: one game at a time
With kstuff + shadowmount+ only one game can run. Launching Black Myth: Wukong (PPSA23226) through `POST /console/launch` while Stormboy (CUSA14233) was running failed with `sceLncUtilLaunchApp rc=0x80940010`, closed Stormboy, and a manual start of Wukong then hung at its splash screen. Rule (README, AI_AGENT_GUIDE.md): the agent closes the running game first (`POST /console/kill`), waits for `E_NO_ACTIVE_GAME`, then launches; this order is NOT verified on a console. Idea (not done): make `/console/launch` refuse while a game is running. The Wukong part of the Part 1 console tests is NOT done yet.

## Part 1 console results, final (2026-12-23) — waiting for owner approval (GATE 1)
ELF: `ps5_mod_env_part1_fix_ea7e9c0.elf`, 1,083,528 bytes, SHA-256 `f6d7745d8f1f72222589f7474a12141165409034e5efc3e4b59e726b3971ccd5`, built from branch `part1-stack-fix` commit `ea7e9c0` (main `6caeda8` + 4 MB client stacks). Not byte-reproducible; the copy is in `../ps5-mod-env-artifacts/`.
- Stormboy (CUSA14233, fw 13.60): 66 checks passed, 0 failed: live suite, compat_check 19/20 (dump skipped on purpose), FTP integrity, mods round trip, hello plugin, **5 snapshot scans of 64 MB in a row**.
- Black Myth: Wukong (PPSA23226): save backup, live suite, compat_check 19/20 (dump skipped on purpose): all passed.
- Bug found and fixed on the console: 1 MB client-thread stacks (the build of main `6caeda8`) broke the daemon after the second 64 MB scan, 3 runs of 3; first 1.1.1 beta 5/5, default stack 5/5, 4 MB 5/5. Exact cause unknown.
- Unknown / open: one compat_check `watchpoint/set` E_NET early on (not reproduced, 3 later passes); the live suite failed 2 checks when started within seconds of a deploy (daemon answers /health before system queries work; passed on repeat); several old daemon copies stay alive on the console until a reboot; the first console crash (whole console unreachable during scan 2) was probably the same bug but is not proven.

## Part 2 console results (2026-12-23, Stormboy CUSA14233, fw 13.60)
ELF from `review-fixes` `787296a`: `ps5_mod_env_review_fixes_787296a.elf`, SHA-256 `e9c48f0d391660bb36a0e05ccdd5a1962861aa33dc27535053cc9cdeeb36ada8`.
- Experiment 6 (challenge login): PASSED (see LIMITATIONS.md item 6).
- Page-protection restore: a read of an execute-only page and a write of the same bytes onto an r-x page both succeeded and no VMA changed its protection. Not proven: whether the XOM read fallback was actually used (the normal kernel read may have succeeded first); the write path needs PROT_WRITE so it ran its restore.
- Full Stormboy session on this ELF: all steps passed, including 5 snapshot scans in a row.
- Game switch: closing Wukong with `POST /console/kill` left no process, and launching Stormboy afterwards worked (close-then-launch verified once).

## Part 2, item 1 (image cache) console result, 2026-12-23
Stormboy and Wukong, ELF `e9c48f0d…ada8`: dump 3.1 s / 85.6 s, PC scan 0.2 s / 4.5 s, all hits verified live. Two Stormboy dumps differ in 506 data-tail bytes (code identical). Open: second Wukong dump not compared; a dump while the game is loading may be incomplete (not tested).

## Part 2, item 4 (crash address) console result, 2026-12-23
Plugin `crashlog` in Stormboy: thread crash (ud2 in a new game thread) logged rip == fault address == the ud2 address, all registers, game died with SIGILL. Injector-thread crash logged too. NOT captured: the bad hook on `open` (kernel `signo: 0xa0020328`, handler silent). Open: why; whether the game replaces our handler; whether `sceKernelInstallExceptionHandler` would catch that case.
Result 2026-12-23: the daemon alone now reports signal/exception, fault address, registers, backtrace and modules from the kernel crash dump (SIGILL and SYSTEM_XO_VIOLATION verified on Stormboy). The 'bad hook on open' crash was an XO violation (hook read execute-only libkernel code), which is why the plugin handler stayed silent. Limitation 4: fixed.

Future idea (not planned): /capture returns JPEG XR (4K, HDR). A PC-side helper (Windows WIC or imagecodecs) could return a downscaled PNG for the MCP bridge. Decoding inside the daemon was rejected (large decoder library, 30+ MB per frame, untestable without the console).

## Big items left over (2026-12-23)
- **VFS in the daemon and in mod packages (limitation 2, large):** the redirect is proven on a console with the PC-side detour (`host/ps5mod/vfs_hook.py`). Still to do: port the cave builder to C++ (several entries), apply it from the daemon when a game starts and the config switch `vfs_apply` (default off) is on, remove it on mod disable / game exit, and unit-test the C++ output against the Python golden bytes. The hook must be installed BEFORE the game opens the file (the game keeps files open), so it has to be applied right after launch; titles that open their files during the first seconds cannot be redirected this way.
- **FTP with an encrypted login (limitation 6):** FTP sends the PIN in clear text; FTPS or an FTP login by challenge is a larger change.
- **Plugin hooks (limitation 5):** design in `docs/SDK_DESIGN.md`, waiting for the owner's approval.
- **Image cache of the writable data part (limitation 1):** code patterns are covered; a snapshot of changing data is not.
