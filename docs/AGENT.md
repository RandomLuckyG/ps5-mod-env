# Research runner (host side)

A scripted, deterministic runner for "find the value that changes when I press X" style work. It uses only existing
daemon endpoints (so the PIN, write whitelist, game-process lock and device-memory guard stay in force) and has no
language model in the loop; an LLM driver would be a thin layer that writes the task file.

Status: **tested on a PC against a fake client only. It has never been pointed at a console.**

## Run

```
python -m ps5mod.agent task.json --host <PS5_IP> --api-key <PIN> --run-dir runs/try1 \
       --max-steps 60 --max-seconds 300 [--max-writes 0] [--resume]
```

Stop it at any time by creating the file `runs/try1/KILL` (or set `PS5MOD_AGENT_KILL` to a path); it stops before the
next step and during waits, then cleans up.

## Task file

```json
{"name": "demo", "allow_writes": false, "steps": [
  {"id": "pad_open", "op": "pad_open"},
  {"id": "snap", "op": "scan", "mode": "unknown", "type": "u32", "restart_point": true},
  {"id": "press", "op": "pad", "buttons": 16384, "hold_ms": 100, "delay_ms": 400},
  {"id": "changed", "op": "scan", "mode": "changed", "type": "u32"},
  {"id": "few", "op": "expect", "path": "changed.total_cached", "cmp": "<=", "value": 20, "stop_if_true": true},
  {"id": "shot", "op": "screenshot"}
]}
```

Ops: `pad_open`, `pad_close`, `pad` (`/pad/combo`), `screenshot`, `wait`, `scan` (`/scan/value`), `scan_aob`, `read`
(`/mem/read`), `watch` (`/watchpoint/set`), `patch_probe` (needs `"allow_writes": true` in the task AND `--max-writes N`),
`expect`, `note`. `python -c "from ps5mod.agent import find_changing_value_task"` builds the example above.

## Guarantees (all tested)

* Limits: steps, seconds, writes (default 0). A write is counted before it is attempted and the count survives `--resume`.
* Every run ends with cleanup: patches rolled back, watchpoints cleared, scan session reset, pad closed (only if this run
  opened it). Cleanup errors are logged and never stop the remaining cleanup steps.
* `state.json` (atomic, after every step) and `log.jsonl` (one JSON event per request, expectation and cleanup).
* `--resume` cleans up first, then restarts from the latest step marked `restart_point` (a scan refinement chain cannot
  survive the cleanup); an implicit `pad_open` is replayed if the skipped steps had opened the pad. A run interrupted
  inside a write step is aborted, not retried.

## Console experiment (supervised, the owner picks the game)

Offline single-player game in a quiet place (a menu or a paused state), save backed up. Task: `find_changing_value_task`
with a harmless button (for example D-pad Right = 0x20), `rounds=3`, `--max-steps 40 --max-seconds 180`, `--max-writes 0`.
Pass: ends `done`, `scan/reset` and `pad/close` appear in `log.jsonl`, the candidate list shrinks. Risks to watch: the
"who is using this controller" screen, a game stall during `unknown` snapshots (large games; the default cap is 64 MB), and
non-determinism (values that change every frame never settle).

The runner drives the same virtual pad and screenshots that an interactive agent uses: see "CAPABILITIES YOU HAVE" in [AI_AGENT_GUIDE.md](../AI_AGENT_GUIDE.md).
