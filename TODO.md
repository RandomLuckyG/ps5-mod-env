# TODO: work that needs the console (owner is away from it)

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

- Source commit: "release as 1.1.1" (see `git log`), `dist/ps5_mod_env.elf`, 1,083,528 bytes
- SHA-256 `461280bac7c7be9e45fd9220dc3a7f30bad0bec6391f8300e6a2cdee1e28f741` (check with `sha256sum` before sending)
