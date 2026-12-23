# Plugin SDK: design and the console experiment

Status: **library 0.1 (EXPERIMENTAL, ABI may change in any release; plugins match only the exact same version) is built and its pure logic is unit-tested on PC. Nothing here has run on a console.**
Every capability below is tagged with how it was checked.

The version is 0.1 on purpose: nothing in the SDK has run on a console, so no compatibility is promised. 1.0 is reserved for
the release after the probe experiment below passes.

## What ships (sdk/)

| Piece | Where | Checked |
|---|---|---|
| Versioned C ABI | `sdk/include/ps5mod.h` (`PS5MOD_ABI_MAJOR/MINOR`, `ps5mod_check_abi`) | PC unit test, cross-compiles with the PS5 SDK |
| Pure helpers (log line, path, pattern parse/search, pad parse) | `sdk/src/ps5mod_core.h` | `tests/cpp/test_sdk_core.cpp`, also under ASan/UBSan |
| System layer (file log, notification, pad read) | `sdk/src/ps5mod.c` | Cross-compiles; imports pass the host NID auditor (`open close read write mkdir sceKernelSendNotificationRequest`). **Not run on a console** |
| Build template + examples | `sdk/Makefile`, `sdk/examples/hello` | Builds `.sprx` with the SDK. **Not loaded on a console** |
| Capability probe plugin | `sdk/experiments/probe` | Builds. **Not run** |
| Hooks (`ps5mod_hook_*`) | declared in the header | Return `PS5MOD_E_UNSUPPORTED` on purpose |

`ps5mod_capabilities()` reports only what the library implements (LOG, NOTIFY, AOB, PAD). `PS5MOD_CAP_HOOKS` stays
unset until the experiment below proves a mechanism.

## Constraints that shaped the API

* A plugin may import only libkernel names (the injector resolves nothing else). No libc, no sockets, no malloc.
  So the library has no allocation (static buffers), no printf (hand-written formatting) and one log file at a time.
* `mmap(PROT_EXEC)` from a plugin yields non-executable pages (see README), so the SDK cannot create trampolines
  itself. Anything that needs executable memory has to be done by the daemon.
* Log files go to `/data/ps5_mod_env/plugin_logs/<name>.log`; the path is built from a validated name
  (`[A-Za-z0-9_-]{1,32}`), so a plugin cannot be tricked into writing elsewhere through its name.
* Messages are cut at 480 bytes and control characters become `.`, so a plugin cannot forge extra log lines.

## Open question: hooks from a plugin

A plugin that wants "return 1 from the function at RVA 0x1234" has no way to patch code or build a trampoline.
The daemon can (`/hooks/install`, private trampoline page). The proposal is **daemon-mediated hooks**:

```
plugin --(file request)--> daemon --(existing hook engine)--> game code
```

Options for the request channel, from safest to most work:

1. **Request file** `/data/ps5_mod_env/plugin_requests/<pid>-<n>.json` written by the plugin, polled by the daemon.
   No network, no credentials in the plugin. The daemon only honours files whose name carries the PID of a process
   that currently has a loaded plugin registered through `/sprx/inject` (so a stray file does nothing), whose
   content passes the same validation as the REST call, and **only while the operator has enabled plugin hooks**
   (`config.json: "plugin_hooks": false` by default).
2. Loopback HTTP to `127.0.0.1:9500`: rejected. A plugin would need a socket (not importable) and the PIN baked
   into the binary; PINs rotate and would leak into every shared mod.
3. A UNIX domain socket: needs `socket`, not in the allowed import set.

Authentication model for option 1:

* The plugin never holds the PIN. Authority comes from the *operator* (who injected the plugin with the PIN) and
  from the daemon's own record of which PID/plugin it injected.
* Requests are subject to every existing guard: game-process lock, write whitelist, device-memory guard, first-write
  backup. A plugin hook can do nothing a PIN-authenticated `/hooks/install` call could not.
* Rate limit (e.g. 20 requests/s, 64 live hooks per plugin) and automatic removal of all hooks when the plugin's
  module is unloaded or the process exits.

**Status: implemented 2026-12-23 (`ret_int` only) and proven on a console** (`host/tests/plugin_hooks_probe.py`, 16 checks;
docs/FIXED_LIMITATIONS.md item 5). Request file `plugin_requests/<pid>-<n>.req` holds one line, `ret_int <16 hex rva> <16 hex value>` or
`remove <id>`; the answer file `<pid>-<n>.res` holds `OK <id>` or `ERR <disabled|invalid|refused|failed>`. The daemon
creates the directory (world-writable) at start; a daemon with `plugin_hooks` off answers `ERR disabled`, so the plugin
gets `PS5MOD_E_UNSUPPORTED` instead of a timeout. A plugin must call from its own thread (`module_start` runs inside the
daemon's remote call). Operator calls: `GET /plugin_hooks/status`, `POST /plugin_hooks/clear`.

## Console experiment (nothing runs until the operator approves it)

Prerequisites: a small offline game, the daemon running, `sdk/build/probe.sprx` built.

1. Upload `probe.sprx` to `/data/mods/<TitleID>/probe.sprx`, inject with `POST /sprx/inject` (NID audit passes on PC).
2. Read `/data/ps5_mod_env/plugin_logs/probe.log` with `GET /fs?path=...`.
3. Expected lines: `PASS 1 file log`, `PASS 2 notification` (a toast appears), `3 virtual pad file` is `FAIL` unless a pad
   was opened (`/pad/open`) and `/pad/combo` sent first, `PASS 4 pattern search`, then `abi` and `caps`.
4. Record the outcome per step in docs/PLAN_ARCHIVE.md. A step that fails keeps its capability bit cleared in a later release.

Risk: this loads a plugin into a running game (the same operation the daemon already offers). Use an offline game with
no online features, and keep the injection manual (`manual_map=false` first).

## Python side

`host/ps5mod/` is an importable package (`PS5Client`, `verify_sprx`, `convert_screenshot`); the CLI and MCP server
are thin users of it. `docs/openapi.json` is generated from the daemon sources (`tests/gen_openapi.py`) and checked
for drift by `tests/test_openapi.py`; it lists which fields each handler reads, not their semantics.
