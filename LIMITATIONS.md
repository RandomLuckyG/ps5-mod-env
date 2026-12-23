# Limitations: root cause, evidence, fixes, smallest experiment, status

Status words: **open** (nothing proven), **PC work done** (built and tested on a PC, not on a console), **fixed** (passed on a console).
A limitation leaves the README only after it passed on a console. Nothing below is claimed to work on a PS5 unless it says "console".
Evidence comes from `PLAN.md` (console sessions on Stormboy, CUSA14233, firmware 13.60, 2026-12-22/23).

## 1. Large executable images are not scanned live

- **Root cause:** a live AOB scan reads the whole image through the kernel memory path (`mdbg_copyout` under one global lock). On big titles this is slow and, once, hung the daemon and the game. Direct-memory pages (VM type `DEVICE`) can hang the console, so they are skipped.
- **Evidence:** README "Known Limitations": `include_image: true` on a 210 MB title worked once and hung the next time. Live AOB scans refuse images over 32 MB. The cause of the hang was never isolated.
- **Possible fixes:** (a) dump the image once to the PC (FTP/HTTP, 250-550 MB), cache it by title id + version, scan on the PC and write only the found addresses back; (b) read in small, time-limited chunks (done for snapshot scans in 1.1.1).
- **Smallest experiment:** dump one small title's image once, compare its hash with a second dump, scan it on the PC for a known pattern and check the address with a 16-byte `/mem/read`.
- **Status: fixed for code patterns (2026-12-23, Stormboy fw 13.60).** `host/ps5mod/imagecache.py` dumps the image once, caches it by title id + version + image size (hash-checked), scans on the PC with `??` wildcards and can check each hit with one 16-byte `/mem/read`. Console results: Stormboy (24 MB): dump 3.1 s, scan found the pattern, live check passed; Wukong (520 MB): dump 85.6 s (6.1 MB/s), scan 4.5 s, 8 of 8 hits verified live, game still running. **Caveat:** two dumps of Stormboy were not byte-identical (506 bytes differ, all in the data tail from offset `0x15c4914`; code was identical), so a dump of the writable part is a snapshot; use it for code patterns. A second Wukong dump was not made. Live scans still refuse images over 32 MB by design.

## 2. VFS redirects are only recorded, not applied

- **Root cause:** nothing intercepts the game's file access. An inline hook on libkernel `open` is the only candidate and the only proof so far is that swapping the path pointer is survivable.
- **Evidence:** `docs/VFS_EXPERIMENT.md`, PLAN.md item "VFS step 5": the game kept running with the detour; the redirected copy was byte-identical on purpose, so "the game reads a CHANGED file" is NOT shown, and it is unknown whether the game uses `patch0` or the base file.
- **Possible fixes:** hook `open`/`openat` (and `stat`) with a path table; or replace the file on disk with a rollback (mod packages already do that for files they own).
- **Smallest experiment:** one small, harmless, visible change (for example a text/UI string file) in a game that reads it at start; redirect it; see the change on screen; remove the hook; see it disappear.
- **Status:** open. Needs Gate 2. If it passes it goes into mod packages, off by default, with full rollback.

## 3. Direct memory cannot be read through the kernel path

- **Root cause:** device/direct-memory mappings are not safe to copy with the kernel read path used for everything else; reads can stall the console.
- **Evidence:** README "Known Limitations" (several GB of game data live in `DEVICE` mappings; `allow_device: true` is refused by default).
- **Possible fixes:** read small blocks from inside the game process (a plugin that reads its own address space) instead of kernel copy; check the mapping permissions first; tiny limits and a timeout.
- **Smallest experiment:** a plugin reads 4 KB from a readable direct-memory page after the daemon verified the page protection from the VM map; log the result, no writes.
- **Status: fixed for small reads (2026-12-23, Stormboy CUSA14233, fw 13.60).** `sdk/experiments/dmread` + `host/ps5mod/dmread.py`: the host checks the VM map first (range inside ONE mapping, type DEVICE only, read bit set, at most 4096 bytes), then a read-only plugin reads the bytes inside the game in its own thread; every request has an id and the host waits for the answer with that id, with a timeout, and never retries. Console results (final version): the kernel path refuses `0x210400000` as designed; 7 in-game reads at 5 addresses in two DEVICE mappings (4096, 512 and 1024 bytes, 0.1-1.0 s each); repeated read of the same range byte-identical; on NORMAL memory the plugin's bytes equal the daemon's `/mem/read` bytes (256 bytes at the image base+0x1000); plugin stopped cleanly with the stop file; game stayed up throughout. **Honest limits:** bulk reading is not offered (4 KB per request); a page that stalls would hang only the plugin's thread (no such page was met, so the timeout path ran only in unit tests, not on a console). **Earlier problem, not explained:** with the first plugin version (one injection per read) the third injection failed with `E_LOADER_NOT_READY` and a later `/console/kill` left a stuck `eboot.bin` that needed a console reboot; in this final run a second injection into the same game worked, so repeated injection is not the cause by itself; the same stuck state had also happened once without any plugin.

## 4. Crash reports have no fault address (fixed)

- **Root cause:** on firmware 13.60 the kernel log only says `# signal: 4 (SIGILL)`; the daemon sees the crash after the process is gone.
- **Evidence:** PLAN.md console item 12: the report has `fault_rip` 0x0 and no registers; the mapper can only list what was active (confidence 0.20, "co-occurrence only").
- **Possible fixes:** catch the signal inside the game (a plugin installs a `sigaction` handler that writes registers and the fault address to `plugin_logs`, then passes the signal on to the old handler); or attach with ptrace from the daemon.
- **Smallest experiment:** the existing bad-hook test (`ud2`) with the handler plugin loaded; success = the log has `rip` equal to the trampoline address and the game still dies the same way.
- **Status: fixed (2026-12-23, Stormboy CUSA14233, fw 13.60), no plugin needed.** The kernel itself prints a full crash dump to the kernel log (`# signal:` or `# exception:`, thread, `# fault address:`, `# registers:`, `# backtrace:`, `# dynamic libraries:`). The old daemon looked for `rip=` and never matched it. `src/crash_dump.hpp` now parses that dump (tested on two real dumps in `tests/fixtures/`), and the report is built only after the dump has finished streaming (the first line used to trigger a report that was still empty). Console results with the daemon only: (1) SIGILL in a game thread: `/console/crash` returned `signal 4 (SIGILL)`, `fault_rip 0x21038418b` (the `ud2` the plugin had logged), 28 registers; (2) a game thread reading libkernel's execute-only code: `exception 0xa0020328 (SYSTEM_XO_VIOLATION)`, `fault_addr 0x80000c3f0`, `fault_module libkernel.sprx`, registers; this crash is not a POSIX signal, so the in-game `crashlog` plugin (also in `sdk/experiments/crashlog`, optional) cannot see it, but the kernel dump does. The crash mapper (`python -m ps5mod.crash`) shows signal, fault address and the XO-violation note. Not covered: crashes that kill the whole console (kernel panic: the dump is not written for those), and a dump pushed out of the 2500-line klog buffer before it is read.

## 5. Plugins cannot install hooks

- **Root cause:** by design the SDK refuses in-process hooks; a hook can crash the game and a plugin has no permission model.
- **Evidence:** `docs/SDK_DESIGN.md` (hooks declared, unsupported); `hello` and `probe` plugins ran on the console without hooks.
- **Possible fixes:** a capability list in the plugin manifest (`hook:<module>:<symbol>`), enabled per plugin by the owner, with the daemon doing the install and removal.
- **Smallest experiment:** none until the design is approved.
- **Status:** design written, **waiting for the owner's approval; nothing is built.** Design: `docs/SDK_DESIGN.md` section "Open question: hooks from a plugin" (daemon-mediated hooks: the plugin writes a request file, the daemon applies it through its existing hook engine only while `config.json plugin_hooks` is true, only for PIDs of plugins it injected itself, rate-limited, all hooks removed when the plugin unloads or the game exits).

## 6. The PIN travels in every request

- **Root cause:** `X-API-Key` carries the 6-digit PIN in clear text over HTTP.
- **Evidence:** `src/net_server.cpp`, README. A passive observer on the LAN can read it.
- **Possible fixes:** challenge-response login (built, see below). Honest limit: a 6-digit PIN has 10^6 values, so one recorded challenge and response still allow an offline guess. The login stops replay and keeps the PIN off the wire; it does not make the PIN secret against a recorder. A longer secret would be needed for that.
- **Built (PC):** `GET /auth/challenge` returns a one-time nonce (30 s, single use, at most 64 open). The client sends `X-Auth-Response: <nonce>:<hex HMAC-SHA256(PIN, nonce LF METHOD LF path)>`. Wrong responses count toward the existing lockout. `X-API-Key` keeps working. Python client: `PS5Client(..., challenge_login=True)`. Not covered: the binary stream (:9501), FTP, and request bodies over 64 KB (they still need the PIN).
- **Tests:** SHA-256 and HMAC against RFC test vectors, nonce reuse/expiry/limit, MAC binding to PIN/nonce/method/path (`tests/cpp/test_auth_challenge.cpp`, `host/tests/test_challenge_login.py`).
- **Smallest console experiment:** after deploy, `GET /auth/challenge`, then one signed `GET /health`-like authenticated call, a replay of the same header (must be 401), and one old-style PIN call (must still work).
- **Status: partly fixed (2026-12-23, Stormboy CUSA14233, fw 13.60, ELF `e9c48f0d…ada8` from `787296a`).** Passed on the console: nonce issued, signed request accepted without the PIN header, replay rejected with 401, old `X-API-Key` login still works. Still true: HTTP only (binary :9501, FTP and bodies over 64 KB still need the PIN), and the PIN can be brute-forced offline from one recorded exchange, so this removes the clear PIN from every request but is not strong authentication. The old method stays the default.
