# Firmware compatibility

| Firmware | Status |
|---|---|
| 13.60 | Verified |
| Every other firmware | Not checked: the install command sends the tester ELF first |

**How the table is used.** `install-daemon` and the skill read [`compatibility.json`](compatibility.json) from the `main` branch. A listed firmware gets the normal ELF in every release, without a check. Any other firmware is checked once with the tester ELF; after a complete pass that console gets the normal ELF from then on. A firmware that failed is checked again with the next release. Failures that only concern kstuff, a used port or access to `/data` belong to that console, not to the release: they are fixed there, checked again at once and never reported.

**Adding a firmware (maintainer):** after a report with a complete pass, add one line to `compatibility.json` and to the tables here and in the README, and push. It counts for everybody at once, no release is needed.

**Verified on a console: firmware 13.60 only** (PS4 and PS5 titles, kstuff + shadowmount+). On every other firmware the
daemon has not been run by the author, so nothing below is a claim that it works there. The tester build and its log
exist to turn "unknown" into "verified" quickly.

**Beta build with the newer SDK (v1.3.1 beta, offsets for 14.23, 14.40 and 14.42):** it was run on the same 13.60 console on 2026-12-29 and works there: the tester ELF passed 24 of 24 checks with a PS4 game running (`ALL TESTS PASSED`), and the normal ELF passed `compat_check` with 0 failures. **14.23, 14.40 and 14.42 have not been run by the author**; the beta stays a beta because of those.

**v1.3.2 beta:** the released files were run on the same 13.60 console on 2026-12-31: tester 24 of 24 with a PS4 game, normal ELF `compat_check` with 0 failures on a PS5 title.

**v1.3.3 beta:** the released files were run on the same 13.60 console on 2027-01-01: tester 24 of 24 with a PS4 game, normal ELF `compat_check` with 0 failures on a PS4 and a PS5 title.

## What depends on the firmware

| Area | Depends on | Risk on other firmwares |
|---|---|---|
| Kernel memory path, process list, VM maps, app info | Kernel offsets in ps5-payload-sdk (the SDK table covers 1.00 to 14.22 in v1.3.0 and up to 14.42 in the v1.3.1 beta, an entry existing is not proof it is right) | Medium. If an offset is wrong, these fail first; the check shows it |
| Remote call, hooks, breakpoints, watchpoints, backtrace, plugin injection | ptrace through kstuff | High. Needs a kstuff version that supports the firmware; without it memory read/write still works |
| Launch / kill / suspend games, PKG install | Sony libraries resolved by name at run time (libSceSystemService, libSceAppInstUtil) | Low to medium. A missing name makes only that feature report "unavailable" |
| Virtual pad, user service | Libraries linked into the payload (ScePad, SceUserService) | Medium. A missing import could stop the payload from loading at all |
| Crash reports | Format of the kernel crash dump (checked on 13.60 only) | Medium. Reports may be empty or partly parsed |
| Hook encoder | libkernel text protection (execute-only or readable) read at run time | Low |
| FTP, HTTP, binary servers, config, WebUI, mods, VFS redirects | Only normal file and socket calls | Low |

`install from an app folder` (sceAppInstUtilAppInstallTitleDir) is **not available on 13.60 either**; the daemon reports it as unavailable.

## Which kstuff, and ASLR

The daemon does **not** need a special kstuff for ASLR: it reads the game's real load address from the kernel, and offsets, XML patches, hooks and scans follow it. It needs a kstuff made for the firmware for remote calls, hooks, breakpoints, watchpoints and plugins.

| Firmware | kstuff |
|---|---|
| 13.60 and below | Any that works on the console. 13.60 is what this project runs on |
| 14.00 to 14.42 | Recommended: [kstuff-ng-p2k](https://github.com/Pharaoh2k/kstuff-ng-p2k/releases) 1.06.1 or newer, or a kstuff-ng release newer than v1.06. `kstuff-14xx.elf` of kstuff-ng v1.06 leaves ASLR on, and then cheats, trainers and launchers with fixed addresses fail |

The 14.xx line comes from the release notes of those projects (read on 2027-01-01). This project has no 14.xx console: neither that kstuff nor the daemon with ASLR on has been run by the author. On 14.xx these kstuff builds work without debug registers in the kernel; whether hardware watchpoints on a game work there is not known. The check's line "ASLR of the game" says what a console does. Background: [ps5-target.md](../.claude/skills/ps5-mod-env/references/ps5-target.md), "ASLR and kstuff".

## The tester ELF

Build: `make tester` gives `dist/ps5_mod_env_tester.elf`. It is the normal daemon with two differences: the opt-in features
(`vfs_apply`, `plugin_hooks`) default to on, and it runs the firmware check by itself.

1. Send the ELF to port 9021 as usual and wait about 50 seconds.
2. About 15 seconds after start the daemon runs **part 1** (no game needed, a few seconds) and shows a toast. If nothing
   failed it says `Part 1 of 2 OK (FW x.xx). NOW START ANY GAME and wait 30 seconds.`
3. Start any game yourself (the daemon never starts one). About 25 seconds after it appears the daemon runs **part 2**
   (game memory, a remote call into the game, a hook on a private page of the daemon's own, hook removal) and shows the
   final toast. The game's own code is not changed. The final toast is one of:
   - `ALL TESTS PASSED (FW x.xx). Please report it: <issues address>`: part 2 ran, nothing failed, nothing skipped.
   - `FW x.xx: P/T passed. FAILED: <first two failed checks> +N more. Report: <issues address>.`: something failed (if no game
     was running it also asks you to start one).
   - `INCOMPLETE, NOT A PASS (FW x.xx): ...`: nothing failed but something was skipped. This is not a pass.
   The log's `RESULT:` line says the same: `PART 1 OK, GAME PART NOT RUN`, `ALL TESTS PASSED`, `INCOMPLETE, NOT A FULL PASS` or
   `SOME CHECKS FAILED`, always with the counts. "All tests passed" never appears when the game part did not run.
4. The log is `/data/ps5_mod_env/firmware_check.txt`. Get it by FTP (port 1337, anonymous, the PIN as password) or from the
   WebUI Logs page (card "Firmware check"). `GET /tester/report` returns the same text; `POST /tester/run` runs it again.
   Every build (also the normal release) has the endpoint and the card.
5. Report it with the [firmware report form](https://github.com/RandomLuckyG/ps5-mod-env/issues/new?template=firmware_report.yml) (firmware, jailbreak, kstuff version, console model, game, the pasted log). One screenshot of the final toast is enough as a first report.

The log never contains the console address or the PIN. Each failed line is followed by its likely cause, and the end of the
log lists all problems with their likely causes.

## How to read the log

- Failures in the first block (kernel memory path, process list, VM map, module lookup): the SDK offsets for that firmware
  are the likely cause. Nothing that touches games will be reliable.
- Failures only in "private executable page", "remote call", "hook": kstuff is missing or does not support that firmware.
  Memory read/write, FTP, WebUI and mods that only write memory still work.
- Failures in "launch / close games" or "PKG install": Sony renamed or removed a function; only that feature is lost.
- All lines PASS on firmware X means the daemon's own functions work there. It still is not the same as testing every
  feature with a real game, and the author has not done that for X.

## Result on 13.60 (author's console, 2026-12-23)

Tester build 1.2.0 on a PS5 title (PPSA, kstuff + shadowmount+): **24 passed, 0 failed, 0 skipped**. Details of each
feature test are in the changelog and `docs/FIXED_LIMITATIONS.md`. Other firmwares: **not tested**.
