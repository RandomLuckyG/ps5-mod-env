"""The log recorder: nothing twice, gaps and restarts are written down, the right kind of loss, no PIN in the file."""
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import klog_record as kr  # noqa: E402


class FakeConsole:
    host, api_key, http_port = "192.0.2.7", "123456", 9500

    def __init__(self):
        self.log, self.alive, self.ring = [], True, 2048

    def add(self, *msgs):
        for m in msgs:
            self.log.append({"id": len(self.log) + 1, "source": "klog", "msg": m, "repeat": 1})

    def request_json(self, method, path, body=None, params=None, timeout=None):
        if not self.alive:
            return {"ok": False, "code": "E_NET", "hint": "timed out"}
        if path == "/console/status":
            return {"ok": True, "data": {"running": True, "title_id": "CUSA00001"}}
        kept = self.log[-self.ring:]
        return {"ok": True, "data": {"latest_id": len(self.log), "entries": [dict(e) for e in kept if e["id"] > params["since_id"]]}}


class Recorder(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.con = FakeConsole()
        self.ports = {}
        self.rec = kr.KlogRecorder(self.con, Path(self.dir.name), probe=lambda h, p: self.ports.get(p, "silent"))

    def text(self):
        return self.rec.file.read_text(encoding="utf-8")

    def test_every_line_once(self):
        self.con.add("one", "PIN is 123456 at 192.0.2.7")
        self.rec.poll()
        self.rec.poll()
        self.con.log[-1]["repeat"] = 5
        self.con.add("three")
        self.rec.poll()
        t = self.text()
        self.assertEqual([t.count(x) for x in ("klog one", "PIN is", "klog three")], [1, 1, 1])
        self.assertIn("5 times", t)
        self.assertNotIn("123456", t)
        self.assertNotIn("192.0.2.7", t)
        self.assertEqual((self.rec.lines, self.rec.gaps, self.rec.last_status["title_id"]), (3, 0, "CUSA00001"))

    def test_waits_in_the_daemon_when_it_can(self):
        asked = []
        plain = self.con.request_json

        def waiting(method, path, **kw):
            asked.append(kw.get("params") or {})
            r = plain(method, path, **kw)
            if r["ok"] and path == "/logs" and "after" in asked[-1]:
                r["data"]["waited"] = True
            return r
        self.con.add("a")
        self.rec.poll()
        self.assertFalse(self.rec.follows)
        with unittest.mock.patch.object(self.con, "request_json", waiting):
            self.con.add("b")
            self.rec.poll()
            self.assertTrue(self.rec.follows)
            self.assertEqual((asked[0]["after"], asked[0]["wait_ms"]), (1, kr.WAIT_MS))
            self.con.alive = False
            self.rec.poll()
        self.assertFalse(self.rec.follows)
        self.assertEqual(self.text().count("klog b"), 1)

    def test_gap(self):
        self.con.add("a")
        self.rec.poll()
        self.con.ring = 2
        self.con.add("b", "c", "d", "e")
        self.rec.poll()
        self.assertIn("2 lines missing", self.text())

    def test_restarted_daemon(self):
        """With fewer lines than before, and with more: both are a new log."""
        for n in (1, 9):
            self.con.log = []
            self.con.add(*[f"run{n} old{i}" for i in range(4)])
            self.rec.poll()
            old = self.rec.file
            self.con.log = []
            self.con.add(*[f"run{n} new{i}" for i in range(n)])
            self.rec.poll()
            self.assertNotEqual(self.rec.file, old)
            self.assertEqual(self.text().count(f"run{n} new"), n)

    def test_network_cut_keeps_the_place(self):
        self.con.add("a")
        self.rec.poll()
        self.con.alive = False
        for _ in range(3):
            self.assertFalse(self.rec.poll())
        self.assertEqual(self.rec.loss, "console_lost")
        self.con.alive = True
        self.con.add("b")
        self.assertTrue(self.rec.poll())
        t = self.text()
        self.assertEqual((t.count("klog a"), t.count("klog b"), self.rec.loss, self.rec.parts), (1, 1, "", 1))
        self.assertIn("answers again", t)

    def test_kind_of_loss(self):
        for daemon, loader, kind in (("refused", "open", "daemon_gone"), ("silent", "open", "daemon_gone"), ("refused", "refused", "connection_refused"),
                                     ("silent", "refused", "connection_refused"), ("silent", "silent", "console_lost")):
            self.assertEqual(kr.loss_kind(daemon, loader), kind)
            self.assertIn(kind, kr.LOSS)

    def test_old_files_are_limited_and_others_kept(self):
        d = Path(self.dir.name)
        for i in range(kr.MAX_FILES + 5):
            (d / f"klog-20260101-0000{i:02}.txt").write_text("x")
        (d / "klog-notes.txt").write_text("mine")
        self.rec.poll()
        self.assertEqual(len([p for p in d.iterdir() if kr.OWN_FILE.fullmatch(p.name)]), kr.MAX_FILES)
        self.assertTrue(self.rec.file.exists() and (d / "klog-notes.txt").exists())

    def test_noise_only_hidden_in_the_view(self):
        self.con.add("<118>[SceShellCore] FMEM 1.0/ 2.0 X", "useful")
        self.rec.poll()
        self.assertIn("FMEM", self.text())
        self.assertFalse(any("FMEM" in x for x in kr.read_tail(self.rec.file)))

    def test_tool(self):
        with unittest.mock.patch.object(bridge, "CACHE_DIR", Path(self.dir.name)), unittest.mock.patch.dict(bridge._klog, {"recorder": None}):
            self.assertEqual(bridge.handle_mcp_call(self.con, "ps5_klog_record", {"action": "read"})["code"], "E_FILE_NOT_FOUND")
            self.assertEqual(bridge.handle_mcp_call(self.con, "ps5_klog_record", {"action": "x"})["code"], "E_INVALID_ARG")
            self.con.add("hello")
            self.assertTrue(bridge.handle_mcp_call(self.con, "ps5_klog_record", {"action": "start"})["data"]["running"])
            self.assertFalse(bridge.handle_mcp_call(self.con, "ps5_klog_record", {"action": "stop"})["data"]["running"])
            self.assertIn("hello", bridge.handle_mcp_call(self.con, "ps5_klog_record", {"action": "read"})["data"]["lines"][-1])


if __name__ == "__main__":
    unittest.main()
