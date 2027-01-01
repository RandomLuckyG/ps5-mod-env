"""Restart of a game in one call, and a wait that ends when the whole console goes down."""
import sys
import tempfile
import time
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import screenshot  # noqa: E402


class Console:
    host, http_port, api_key = "192.0.2.7", 9500, ""

    def __init__(self, running="", event="timeout"):
        self.title, self.event, self.sent, self.ending = running, event, [], 0

    def request_json(self, method, path, body=None, params=None, timeout=None):
        self.sent.append(path)
        d = {}
        if path == "/console/status":
            d = {"running": bool(self.title), "ending": self.ending > 0, "title_id": self.title}
            self.ending -= 1
        elif path == "/console/kill":
            self.title, self.ending = "", 2
        elif path == "/console/launch":
            self.title = body["title_id"]
        elif path == "/watch":
            if self.event == "again":
                self.event = "timeout"
                return {"ok": True, "code": "E_OK", "data": {"event": "exit", "reason": "exit", "crash": None, "status": {}}}
            if self.event == "exit":
                self.title = ""
            d = {"event": self.event, "reason": "crash" if self.event == "crash" else "", "crash": None, "status": {}}
        return {"ok": True, "code": "E_OK", "data": d}

    def grab_screenshot(self, path):
        self.sent.append("shot")
        return {"ok": True}


class Restart(unittest.TestCase):
    def run_it(self, con, **kw):
        with unittest.mock.patch.object(bridge.time, "sleep"):
            return bridge.handle_mcp_call(con, "ps5_game_restart", {"title_id": "CUSA00001", **kw})

    def test_closes_waits_launches_looks(self):
        con = Console("CUSA00001")
        r = self.run_it(con)
        self.assertEqual((r["code"], r["data"]["closed"], r["data"]["event"]), ("E_OK", "CUSA00001", "running"))
        order = [p for p in con.sent if p != "/console/status"]
        self.assertEqual(order, ["/console/kill", "/console/crash", "/console/launch", "/watch", "shot"])

    def test_nothing_runs(self):
        con = Console()
        self.assertTrue(self.run_it(con, screenshot=False)["ok"])
        self.assertNotIn("/console/kill", con.sent)
        self.assertNotIn("shot", con.sent)

    def test_other_game_is_not_closed(self):
        con = Console("PPSA00002")
        self.assertEqual(self.run_it(con)["code"], "E_GAME_RUNNING")
        self.assertEqual(con.sent, ["/console/status"])
        self.assertTrue(self.run_it(con, close_other=True)["ok"])

    def test_title_that_starts_itself_again(self):
        r = self.run_it(Console(event="again"))
        self.assertEqual((r["code"], r["data"]["event"], r["data"]["started_itself_again"]), ("E_OK", "running", 1))
        self.assertEqual(self.run_it(Console(event="exit"))["code"], "E_GAME_ENDED")

    def test_crash_is_not_ok(self):
        con = Console(event="crash")
        self.assertEqual(self.run_it(con)["code"], "E_GAME_ENDED")
        self.assertNotIn("shot", con.sent)


class Recorder:
    loss, file = "", None

    def running(self):
        return True


class ConsoleGone(unittest.TestCase):
    def test_wait_ends_early_with_the_log(self):
        rec = Recorder()

        class Dead(Console):
            def request_json(self, *a, **k):
                rec.loss = "console_lost"
                time.sleep(20)

        with tempfile.TemporaryDirectory() as d:
            rec.file = Path(d) / "klog-x.txt"
            rec.file.write_text("the last words\n", encoding="utf-8")
            with unittest.mock.patch.object(bridge, "_klog", {"recorder": rec, "auto": True}), \
                    unittest.mock.patch.object(bridge, "_net", {"failures": 0}), \
                    unittest.mock.patch.object(bridge.klog_record, "port_state", return_value="silent"):
                t = time.monotonic()
                r = bridge.safe_mcp_call(Dead(), "ps5_wait_event", {"timeout": 300})
                self.assertLess(time.monotonic() - t, 5)
        self.assertEqual((r["code"], r["data"]["kind"]), ("E_CONSOLE_UNREACHABLE", "console_lost"))
        self.assertEqual(r["data"]["klog_last_lines"], ["the last words"])

    def test_recorder_starts_by_itself(self):
        started = []
        with unittest.mock.patch.object(bridge.klog_record.KlogRecorder, "start", lambda self: started.append(1)):
            for auto, name, n in ((False, "ps5_mem_write", 0), (True, "ps5_apps_list", 0), (True, "ps5_mem_write", 1)):
                with unittest.mock.patch.object(bridge, "_klog", {"recorder": None, "auto": auto}):
                    bridge.record_before(Console(), name)
                    self.assertEqual(len(started), n)

    def test_names_exist(self):
        self.assertLessEqual(bridge.RECORD_BEFORE, {t["name"] for t in bridge.MCP_TOOLS})


@unittest.skipUnless(screenshot.HAS_PILLOW, "needs Pillow")
class Changed(unittest.TestCase):
    def test_percent(self):
        with tempfile.TemporaryDirectory() as d, unittest.mock.patch.object(screenshot, "_last", {"small": None}):
            p = Path(d) / "a.png"
            got = []
            for box in (None, None, (0, 0, 320, 360)):
                im = screenshot.Image.new("RGB", (640, 360), "black")
                if box:
                    im.paste("white", box)
                im.save(p)
                got.append(screenshot.changed_percent(p))
            self.assertEqual(got[:2], [None, 0.0])
            self.assertAlmostEqual(got[2], 50, delta=3)


if __name__ == "__main__":
    unittest.main()
