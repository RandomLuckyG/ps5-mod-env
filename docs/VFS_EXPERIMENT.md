# VFS redirect experiment (DONE: see docs/FIXED_LIMITATIONS.md item 2 and PLAN.md; this page is the original plan)

**Gate (owner, 2026-12-22): this experiment waits until console tests 1-9 in PLAN.md pass.**

**Gate status (2026-12-22): met.** Console tests 1-9 all passed (PLAN.md). The experiment itself is still NOT run: step 4 onwards can crash the game, so it needs the owner's explicit go for that one step.

Goal: make a game read `/app0/<file>` from `/data/mods/<id>/<file>`. Today `/vfs/*` only stores the table
(README, "Known Limitations"). Mod packages record `vfs` entries but never apply them.

## Why it is not built

It needs an interception of `open()` (and `openat`, `stat`, `fopen`->`open`, async I/O) inside the game process. The
only code-patching mechanism proven on a console is the daemon's inline hook with a private trampoline, applied to
game code. libkernel's `open` is shared by every thread of the game, runs in system-call context, and the game may have
anti-tamper. A guess here can crash the game, so no feature is built before the experiment below shows it works.

## Experiment (needs the owner and a console; one offline game)

1. Pick a game that reads a small known file at startup (find it with `GET /proc/files` while the game loads).
2. Back up its save (`POST /save/backup`).
3. Resolve libkernel `open` in the game (`POST /proc/dlsym {module:"libkernel", symbol:"open"}`).
4. Install a `ret`-style probe first: `POST /hook/install` with a detour that only counts calls, no redirect.
   Pass if the game keeps running for 5 minutes and the counter increases. Remove the hook (`/hook/remove`).
5. Detour that compares the path argument with one string and, only on equality, replaces the pointer with a second
   string kept in the trampoline page. Pass if `/proc/files` shows the redirected path and the changed content is seen.
6. Fail criteria: crash, hang, console reboot, or the game never calls the hooked `open` for that file (it may use
   another entry point or a different libkernel copy).

Outcome goes into PLAN.md. If it fails, `vfs` stays "recorded only" and the README says so.
