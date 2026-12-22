"""Deterministic research runner: pad presses, screenshots, scans, reads, watchpoints and patch probes in a fixed order.

Rules (all enforced here, tested with a fake client in host/tests/test_agent.py):
* Only existing daemon endpoints are used, so the PIN, write whitelist, game-process lock and device-memory guard
  all stay in force. The runner never talks to the console unless the caller hands it a PS5Client.
* Hard limits: steps, wall-clock seconds, and writes (memory-changing steps; default 0 = none allowed).
* Kill switch: a file named KILL in the run directory (or the path in env PS5MOD_AGENT_KILL) stops the run before the
  next step and during waits.
* State file (state.json) is rewritten atomically after every step; log.jsonl gets one JSON line per event.
* Everything the run created is undone on success, failure, limit, kill or exception: patches rolled back, watchpoints
  cleared, the scan session reset, the virtual pad closed (only if this run opened it).
* Resume: cleanup first, then continue from the most recent step marked "restart_point" (default: the first step), because a
  scan refinement chain cannot survive the cleanup. A run interrupted inside a write step is NOT retried.
"""
import hashlib
import json
import os
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

WRITE_OPS = {"patch_probe"}
KNOWN_OPS = {"pad_open", "pad_close", "pad", "screenshot", "wait", "scan", "scan_aob", "read", "watch", "patch_probe", "expect", "note"}
MAX_WAIT_MS = 60_000


@dataclass
class Limits:
    max_steps: int = 200
    max_seconds: float = 600.0
    max_writes: int = 0


class Stop(Exception):
    def __init__(self, status: str, reason: str):
        super().__init__(reason)
        self.status, self.reason = status, reason


def load_task(path: Path) -> Dict[str, Any]:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def validate_task(task: Dict[str, Any]) -> List[str]:
    errs: List[str] = []
    steps = task.get("steps")
    if not isinstance(steps, list) or not steps:
        return ["task needs a non-empty steps list"]
    seen = set()
    for i, s in enumerate(steps):
        sid = s.get("id", f"s{i}")
        if sid in seen:
            errs.append(f"duplicate step id {sid}")
        seen.add(sid)
        if s.get("op") not in KNOWN_OPS:
            errs.append(f"step {sid}: unknown op {s.get('op')!r}")
        if s.get("op") in WRITE_OPS and not task.get("allow_writes"):
            errs.append(f"step {sid}: {s['op']} changes memory but the task does not set allow_writes")
    return errs


def find_changing_value_task(button_mask: int, rounds: int = 4, value_type: str = "u32", hold_ms: int = 100,
                             settle_ms: int = 400, stop_at: int = 20, name: str = "find-changing-value") -> Dict[str, Any]:
    """"Find the value that changes when pressing a button": unknown-value snapshot, then alternate press / no press
    and keep what changed / what stayed. Read-only. Needs a game in the foreground and the pad opened by this run."""
    steps: List[Dict[str, Any]] = [
        {"id": "pad_open", "op": "pad_open"},
        {"id": "snap", "op": "scan", "mode": "unknown", "type": value_type, "restart_point": True},
    ]
    for r in range(rounds):
        steps.append({"id": f"press{r}", "op": "pad", "buttons": button_mask, "hold_ms": hold_ms, "delay_ms": settle_ms})
        steps.append({"id": f"changed{r}", "op": "scan", "mode": "changed", "type": value_type})
        steps.append({"id": f"idle{r}", "op": "wait", "ms": settle_ms})
        steps.append({"id": f"same{r}", "op": "scan", "mode": "unchanged", "type": value_type})
        steps.append({"id": f"stop{r}", "op": "expect", "path": f"same{r}.total_cached", "cmp": "<=", "value": stop_at, "on_fail": "continue",
                      "stop_if_true": True})
    return {"name": name, "allow_writes": False, "steps": steps}


def _get_path(results: Dict[str, Any], path: str) -> Any:
    cur: Any = results
    for part in path.split("."):
        if isinstance(cur, dict) and part in cur:
            cur = cur[part]
        else:
            return None
    return cur


class Runner:
    def __init__(self, client: Any, run_dir: Path, task: Dict[str, Any], limits: Optional[Limits] = None,
                 clock: Callable[[], float] = time.monotonic, sleep: Callable[[float], None] = time.sleep):
        self.c = client
        self.dir = Path(run_dir)
        self.task = task
        self.limits = limits or Limits()
        self.clock, self.sleep = clock, sleep
        self.steps = [dict(s, id=s.get("id", f"s{i}")) for i, s in enumerate(task.get("steps", []))]
        self.task_hash = hashlib.sha256(json.dumps(task, sort_keys=True).encode()).hexdigest()[:16]
        self.state: Dict[str, Any] = {}
        self.results: Dict[str, Any] = {}
        self._t0 = 0.0

    # ---- files ----
    def _log(self, event: str, **kw: Any) -> None:
        rec = {"t": round(time.time(), 3), "event": event, **kw}
        with open(self.dir / "log.jsonl", "a", encoding="utf-8") as fh:
            fh.write(json.dumps(rec, sort_keys=True) + "\n")

    def _save(self) -> None:
        tmp = self.dir / "state.json.tmp"
        tmp.write_text(json.dumps(self.state, indent=1, sort_keys=True), encoding="utf-8")
        os.replace(tmp, self.dir / "state.json")

    def _killed(self) -> bool:
        if (self.dir / "KILL").exists():
            return True
        env = os.environ.get("PS5MOD_AGENT_KILL")
        return bool(env) and Path(env).exists()

    def _check_stop(self) -> None:
        if self._killed():
            raise Stop("killed", "kill switch")
        if self.clock() - self._t0 > self.limits.max_seconds:
            raise Stop("limit", f"time limit {self.limits.max_seconds}s")

    def _wait(self, ms: int) -> None:
        end = self.clock() + min(max(ms, 0), MAX_WAIT_MS) / 1000.0
        while self.clock() < end:
            self._check_stop()
            self.sleep(min(0.2, max(0.0, end - self.clock())))

    # ---- running ----
    def run(self, resume: bool = False) -> Dict[str, Any]:
        self.dir.mkdir(parents=True, exist_ok=True)
        errs = validate_task(self.task)
        if errs:
            return {"status": "invalid", "errors": errs}
        start = 0
        if resume and (self.dir / "state.json").exists():
            self.state = json.loads((self.dir / "state.json").read_text(encoding="utf-8"))
            if self.state.get("task_hash") != self.task_hash:
                return {"status": "invalid", "errors": ["state.json belongs to a different task"]}
            if self.state.get("status") == "done":
                return {"status": "done", "note": "already complete"}
            self.results = self.state.get("results", {})
            self._log("resume", from_status=self.state.get("status"))
            self._cleanup()  # whatever the interrupted run left behind
            interrupted = [i for i, s in enumerate(self.steps) if self.state["steps"].get(s["id"], {}).get("status") == "started"]
            if interrupted and self.steps[interrupted[0]]["op"] in WRITE_OPS:
                self.state.update(status="aborted", reason="interrupted inside a write step; not retried automatically")
                self._save()
                return self._summary()
            at = min(interrupted[0] if interrupted else self.state.get("next_index", 0), len(self.steps) - 1)
            while at > 0 and not self.steps[at].get("restart_point"):
                at -= 1
            start = at
            for s in self.steps[start:]:
                self.state["steps"].pop(s["id"], None)
            pad_open = False
            for s in self.steps[:start]:
                if s["op"] == "pad_open":
                    pad_open = True
                elif s["op"] == "pad_close":
                    pad_open = False
            resume_pad = pad_open
        else:
            resume_pad = False
            self.state = {"task": self.task.get("name", ""), "task_hash": self.task_hash, "status": "running", "next_index": 0, "steps": {},
                          "resources": {"pad": False, "watch": [], "patches": [], "scan": False}, "writes": 0, "results": {}}
        self.state["status"] = "running"
        self._t0 = self.clock()
        self._log("start", task=self.state["task"], first_step=start, limits=vars(self.limits))
        try:
            if resume_pad:  # cleanup closed the pad that the skipped setup steps had opened
                self._do({"id": "resume_pad_open", "op": "pad_open"})
            i = start
            while i < len(self.steps):
                self._check_stop()
                if i - start >= self.limits.max_steps:
                    raise Stop("limit", f"step limit {self.limits.max_steps}")
                step = self.steps[i]
                self.state["next_index"] = i
                self.state["steps"][step["id"]] = {"status": "started"}
                self._save()
                stop_run = self._do(step)
                self.state["steps"][step["id"]]["status"] = "done"
                self.state["results"] = self.results
                self.state["next_index"] = i + 1
                self._save()
                if stop_run:
                    break
                i += 1
            self.state["status"] = "done"
        except Stop as e:
            self.state.update(status=e.status, reason=e.reason)
            self._log("stop", status=e.status, reason=e.reason)
        except Exception as e:  # never leave a half-finished run without cleanup
            self.state.update(status="failed", reason=f"{type(e).__name__}: {e}")
            self._log("error", error=self.state["reason"])
        finally:
            self._cleanup()
            self.state["results"] = self.results
            self._save()
            self._log("end", status=self.state["status"])
        return self._summary()

    def _summary(self) -> Dict[str, Any]:
        return {"status": self.state.get("status"), "reason": self.state.get("reason", ""), "writes": self.state.get("writes", 0),
                "steps_done": sum(1 for v in self.state.get("steps", {}).values() if v.get("status") == "done"),
                "results": self.results, "run_dir": str(self.dir)}

    # ---- one step ----
    def _req(self, step: Dict[str, Any], method: str, path: str, body: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        r = self.c.request_json(method, path, body=body)
        self._log("request", step=step["id"], method=method, path=path, ok=bool(r.get("ok")), code=r.get("code"))
        if not r.get("ok") and not step.get("allow_fail"):
            raise Stop("failed", f"step {step['id']}: {path} -> {r.get('code')} {r.get('hint', '')}".strip())
        return r

    def _do(self, step: Dict[str, Any]) -> bool:
        op, sid = step["op"], step["id"]
        res = self.state["resources"]
        out: Dict[str, Any] = {}
        if op in WRITE_OPS:
            if self.state["writes"] >= self.limits.max_writes:
                raise Stop("limit", f"write limit {self.limits.max_writes} (patch_probe needs max_writes >= 1)")
            self.state["writes"] += 1
            self._save()  # the budget survives a crash: a write is counted before it is attempted
        if op == "pad_open":
            r = self._req(step, "POST", "/pad/open", {})
            res["pad"] = True
            out = {"opened": (r.get("data") or {}).get("opened")}
        elif op == "pad_close":
            self._req(step, "POST", "/pad/close", {})
            res["pad"] = False
        elif op == "pad":
            body = {k: step[k] for k in ("buttons", "hold_ms", "delay_ms", "lx", "ly", "rx", "ry", "l2", "r2", "user_id") if k in step}
            self._req(step, "POST", "/pad/combo", body)
        elif op == "screenshot":
            shots = self.dir / "shots"
            shots.mkdir(exist_ok=True)
            r = self.c.grab_screenshot(shots / f"{sid}.jpg")
            self._log("screenshot", step=sid, ok=bool(r.get("ok")), path=r.get("path"))
            if not r.get("ok") and not step.get("allow_fail"):
                raise Stop("failed", f"step {sid}: screenshot failed ({r.get('code')})")
            out = {"path": r.get("path")}
        elif op == "wait":
            self._wait(int(step.get("ms", 0)))
        elif op == "scan":
            body = {k: step[k] for k in ("mode", "type", "value", "value_max", "max_results", "pid", "snapshot_cap_mb") if k in step}
            r = self._req(step, "POST", "/scan/value", body)
            res["scan"] = True
            d = r.get("data") or {}
            out = {"total_cached": d.get("total_cached"), "truncated": d.get("truncated"), "sample": [m.get("addr") for m in (d.get("matches") or [])[:16]]}
        elif op == "scan_aob":
            r = self._req(step, "POST", "/scan/aob", {k: step[k] for k in ("pattern", "max_results", "pid", "start", "end") if k in step})
            d = r.get("data") or {}
            out = {"count": d.get("count"), "sample": [m.get("addr") for m in (d.get("matches") or [])[:16]]}
        elif op == "read":
            r = self._req(step, "POST", "/mem/read", {k: step[k] for k in ("addr", "len", "is_rva", "pid") if k in step})
            out = {"hex": (r.get("data") or {}).get("hex")}
        elif op == "watch":
            r = self._req(step, "POST", "/watchpoint/set", {k: step[k] for k in ("addr", "is_rva", "size", "access", "timeout_ms", "pid") if k in step})
            res["watch"] = res["watch"] + [step.get("pid")]
            out = {"hits": (r.get("data") or {}).get("hits")}
        elif op == "patch_probe":
            r = self._req(step, "POST", "/patch/probe", {k: step[k] for k in ("name", "addr", "is_rva", "orig_hex", "new_hex", "aob_fallback", "probe_ms", "pid") if k in step})
            pid = (r.get("data") or {}).get("id")
            if pid is not None:
                res["patches"] = res["patches"] + [pid]
            out = {"patch_id": pid}
        elif op == "expect":
            val = _get_path(self.results, step["path"])
            cmpop = step.get("cmp", "==")
            want = step.get("value")
            try:
                ok = {"==": val == want, "!=": val != want, "<=": val is not None and val <= want, ">=": val is not None and val >= want,
                      "<": val is not None and val < want, ">": val is not None and val > want}[cmpop]
            except (KeyError, TypeError):
                ok = False
            out = {"value": val, "ok": ok}
            self.results[sid] = out
            self._log("expect", step=sid, value=val, cmp=cmpop, want=want, ok=ok)
            if step.get("stop_if_true") and ok:
                return True
            if not ok and step.get("on_fail", "abort") == "abort":
                raise Stop("failed", f"expectation {step['path']} {cmpop} {want} not met (got {val})")
            return False
        elif op == "note":
            self._log("note", step=sid, text=str(step.get("text", ""))[:500])
        self.results[sid] = out
        return False

    # ---- cleanup ----
    def _cleanup(self) -> None:
        res = self.state.get("resources") or {}
        log = self._log

        def attempt(what: str, fn: Callable[[], Any]) -> None:
            try:
                r = fn()
                ok = not isinstance(r, dict) or bool(r.get("ok", True))
                log("cleanup", what=what, ok=ok)
            except Exception as e:
                log("cleanup", what=what, ok=False, error=f"{type(e).__name__}: {e}")

        for pid in list(res.get("patches", [])):
            attempt(f"rollback patch {pid}", lambda pid=pid: self.c.request_json("POST", "/patch/rollback", body={"id": pid}))
        if res.get("watch"):
            attempt("clear watchpoints", lambda: self.c.request_json("POST", "/watchpoint/clear", body={}))
        if res.get("scan"):
            attempt("reset scan", lambda: self.c.request_json("POST", "/scan/reset", body={}))
        if res.get("pad"):
            attempt("close pad", lambda: self.c.request_json("POST", "/pad/close", body={}))
        self.state["resources"] = {"pad": False, "watch": [], "patches": [], "scan": False}
