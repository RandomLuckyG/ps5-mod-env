import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from ps5mod.agent import Limits, Runner, find_changing_value_task  # noqa: E402
from ps5mod.agent.runner import validate_task  # noqa: E402


class FakeClient:
    """Stands in for PS5Client: records every call, answers from a script, never opens a socket."""

    def __init__(self, fail_path=None, fail_after=0, raise_path=None, total=1000, on_call=None):
        self.calls = []
        self.fail_path, self.fail_after, self.raise_path = fail_path, fail_after, raise_path
        self.total, self.on_call = total, on_call
        self.seen = {}
        self.scan_n = 0

    def request_json(self, method, path, body=None, params=None):
        self.calls.append((method, path, body))
        self.seen[path] = self.seen.get(path, 0) + 1
        if self.on_call:
            self.on_call(len(self.calls), path)
        if path == self.raise_path:
            raise RuntimeError("boom")
        if path == self.fail_path and self.seen[path] > self.fail_after:
            return {"ok": False, "code": "E_FAKE", "hint": "scripted failure", "data": {}}
        if path == "/scan/value":
            self.scan_n += 1
            return {"ok": True, "data": {"total_cached": max(1, self.total // (self.scan_n * 4)), "truncated": False,
                                         "matches": [{"addr": f"0x{0x1000 + i:x}"} for i in range(3)]}}
        if path == "/patch/probe":
            return {"ok": True, "data": {"id": 7}}
        if path == "/pad/open":
            return {"ok": True, "data": {"opened": True}}
        return {"ok": True, "data": {}}

    def grab_screenshot(self, out_path, trigger=True, crop=None, max_dim=1280):
        self.calls.append(("SHOT", str(out_path), None))
        return {"ok": True, "path": str(out_path)}

    def paths(self):
        return [c[1] for c in self.calls if c[0] != "SHOT"]


class Clock:
    def __init__(self):
        self.t = 0.0

    def now(self):
        return self.t

    def sleep(self, s):
        self.t += s


def run(task, client, d, limits=None, resume=False, clock=None):
    clock = clock or Clock()
    return Runner(client, Path(d), task, limits, clock=clock.now, sleep=clock.sleep).run(resume=resume)


def tail_cleanup(client):
    return [p for p in client.paths() if p in ("/pad/close", "/scan/reset", "/patch/rollback", "/watchpoint/clear")]


class Basics(unittest.TestCase):
    def test_find_changing_value_runs_and_cleans_up(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            res = run(find_changing_value_task(0x4000, rounds=2), c, d)
            self.assertEqual(res["status"], "done", res)
            ps = c.paths()
            self.assertEqual(ps[0], "/pad/open")
            self.assertEqual(ps[1], "/scan/value")
            self.assertIn("/pad/combo", ps)
            self.assertEqual(ps[-2:], ["/scan/reset", "/pad/close"])
            self.assertEqual(c.calls[1][2]["mode"], "unknown")
            self.assertNotIn("/mem/write", ps)
            events = [json.loads(line) for line in (Path(d) / "log.jsonl").read_text().splitlines()]
            self.assertEqual(events[0]["event"], "start")
            self.assertEqual(events[-1]["event"], "end")
            st = json.loads((Path(d) / "state.json").read_text())
            self.assertEqual(st["status"], "done")
            self.assertEqual(st["resources"], {"pad": False, "watch": [], "patches": [], "scan": False})

    def test_stops_early_when_candidates_are_few(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient(total=100)
            res = run(find_changing_value_task(0x4000, rounds=6, stop_at=50), c, d)
            self.assertEqual(res["status"], "done")
            self.assertLess(c.paths().count("/scan/value"), 1 + 2 * 6)

    def test_validate_task(self):
        self.assertTrue(validate_task({"steps": []}))
        self.assertTrue(validate_task({"steps": [{"op": "nope"}]}))
        self.assertTrue(validate_task({"steps": [{"id": "a", "op": "wait"}, {"id": "a", "op": "wait"}]}))
        self.assertTrue(validate_task({"steps": [{"op": "patch_probe"}]}))  # write without allow_writes
        self.assertFalse(validate_task({"allow_writes": True, "steps": [{"op": "patch_probe"}]}))
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(run({"steps": [{"op": "nope"}]}, FakeClient(), d)["status"], "invalid")

    def test_screenshot_and_read_steps(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            res = run({"steps": [{"id": "shot", "op": "screenshot"}, {"id": "r", "op": "read", "addr": "0x1000", "len": 8},
                                 {"id": "n", "op": "note", "text": "hi"}]}, c, d)
            self.assertEqual(res["status"], "done")
            self.assertTrue(res["results"]["shot"]["path"].endswith("shot.jpg"))


class Limit(unittest.TestCase):
    def test_step_limit(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            res = run({"steps": [{"op": "pad_open"}] + [{"op": "note"}] * 10}, c, d, Limits(max_steps=3))
            self.assertEqual(res["status"], "limit")
            self.assertIn("/pad/close", c.paths())

    def test_time_limit_applies_during_waits(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            res = run({"steps": [{"op": "pad_open"}, {"op": "wait", "ms": 50_000}, {"op": "note"}]}, c, d, Limits(max_seconds=5))
            self.assertEqual(res["status"], "limit")
            self.assertIn("time limit", res["reason"])
            self.assertIn("/pad/close", c.paths())

    def test_writes_are_off_by_default_and_capped(self):
        task = {"allow_writes": True, "steps": [{"id": "p1", "op": "patch_probe", "addr": "0x10", "new_hex": "90"},
                                                {"id": "p2", "op": "patch_probe", "addr": "0x20", "new_hex": "90"}]}
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            res = run(task, c, d)                       # default max_writes = 0
            self.assertEqual(res["status"], "limit")
            self.assertNotIn("/patch/probe", c.paths())
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            res = run(task, c, d, Limits(max_writes=1))
            self.assertEqual(res["status"], "limit")
            self.assertEqual(c.paths().count("/patch/probe"), 1)
            self.assertIn("/patch/rollback", c.paths())  # the applied patch is rolled back
            rb = [x for x in c.calls if x[1] == "/patch/rollback"][0]
            self.assertEqual(rb[2], {"id": 7})


class Safety(unittest.TestCase):
    def test_kill_switch_stops_and_cleans_up(self):
        with tempfile.TemporaryDirectory() as d:
            def on_call(n, path):
                if n == 3:
                    (Path(d) / "KILL").write_text("x")
            c = FakeClient(on_call=on_call)
            res = run(find_changing_value_task(0x4000, rounds=3), c, d)
            self.assertEqual(res["status"], "killed")
            self.assertEqual(c.paths()[-2:], ["/scan/reset", "/pad/close"])
            n = len(c.calls)
            res2 = run(find_changing_value_task(0x4000, rounds=3), FakeClient(), d)   # KILL still there: nothing runs
            self.assertEqual(res2["status"], "killed")
            self.assertGreater(n, 0)

    def test_failed_request_aborts_and_cleans_up(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient(fail_path="/scan/value", fail_after=1)
            res = run(find_changing_value_task(0x4000, rounds=3), c, d)
            self.assertEqual(res["status"], "failed")
            self.assertIn("E_FAKE", res["reason"])
            self.assertEqual(tail_cleanup(c)[-1], "/pad/close")
            self.assertEqual(c.paths().count("/scan/value"), 2)

    def test_exception_in_client_is_contained(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient(raise_path="/scan/value")
            res = run(find_changing_value_task(0x4000, rounds=1), c, d)
            self.assertEqual(res["status"], "failed")
            self.assertIn("boom", res["reason"])
            self.assertIn("/pad/close", c.paths())

    def test_cleanup_continues_when_one_step_fails(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient(raise_path="/scan/reset")
            res = run({"steps": [{"op": "pad_open"}, {"op": "scan", "mode": "unknown", "type": "u32"}]}, c, d)
            self.assertEqual(res["status"], "done")
            self.assertIn("/pad/close", c.paths())  # reset raised, pad still closed

    def test_expect_aborts_by_default(self):
        with tempfile.TemporaryDirectory() as d:
            res = run({"steps": [{"id": "s", "op": "scan", "mode": "unknown"}, {"op": "expect", "path": "s.total_cached", "cmp": "<=", "value": 1}]},
                      FakeClient(), d)
            self.assertEqual(res["status"], "failed")

    def test_no_pad_close_when_this_run_never_opened_it(self):
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            run({"steps": [{"op": "pad", "buttons": 1}]}, c, d)
            self.assertNotIn("/pad/close", c.paths())


class Resume(unittest.TestCase):
    def test_resume_after_kill_restarts_from_restart_point(self):
        with tempfile.TemporaryDirectory() as d:
            task = find_changing_value_task(0x4000, rounds=2)

            def on_call(n, path):
                if n == 6:
                    (Path(d) / "KILL").write_text("x")
            res = run(task, FakeClient(on_call=on_call), d)
            self.assertEqual(res["status"], "killed")
            (Path(d) / "KILL").unlink()
            c2 = FakeClient()
            res2 = run(task, c2, d, resume=True)
            self.assertEqual(res2["status"], "done", res2)
            # cleanup first, then the chain restarts at the "snap" step (unknown-value snapshot), not in the middle
            first_scan = [x for x in c2.calls if x[1] == "/scan/value"][0]
            self.assertEqual(first_scan[2]["mode"], "unknown")
            self.assertEqual(c2.paths()[-2:], ["/scan/reset", "/pad/close"])

    def test_interrupted_write_step_is_not_retried(self):
        task = {"allow_writes": True, "steps": [{"id": "p", "op": "patch_probe", "addr": "0x10", "new_hex": "90"}]}
        with tempfile.TemporaryDirectory() as d:
            (Path(d)).mkdir(exist_ok=True)
            import hashlib
            h = hashlib.sha256(json.dumps(task, sort_keys=True).encode()).hexdigest()[:16]
            (Path(d) / "state.json").write_text(json.dumps({
                "task": "", "task_hash": h, "status": "running", "next_index": 0, "steps": {"p": {"status": "started"}},
                "resources": {"pad": False, "watch": [], "patches": [7], "scan": False}, "writes": 1, "results": {}}))
            c = FakeClient()
            res = run(task, c, d, Limits(max_writes=5), resume=True)
            self.assertEqual(res["status"], "aborted")
            self.assertEqual(c.paths(), ["/patch/rollback"])      # the patch left behind is undone, nothing is re-applied

    def test_resume_with_other_task_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            run({"steps": [{"op": "note"}]}, FakeClient(), d, Limits(max_steps=0))   # stops immediately (limit)
            res = run({"steps": [{"op": "wait", "ms": 1}]}, FakeClient(), d, resume=True)
            self.assertEqual(res["status"], "invalid")

    def test_write_budget_survives_resume(self):
        task = {"allow_writes": True, "steps": [{"id": "p", "op": "patch_probe", "addr": "0x10", "new_hex": "90"}]}
        with tempfile.TemporaryDirectory() as d:
            c = FakeClient()
            self.assertEqual(run(task, c, d, Limits(max_writes=1))["status"], "done")
            self.assertEqual(run(task, FakeClient(), d, Limits(max_writes=1), resume=True)["status"], "done")  # already complete
            st = json.loads((Path(d) / "state.json").read_text())
            self.assertEqual(st["writes"], 1)


if __name__ == "__main__":
    unittest.main()
