"""Offline tests for the skill's report script (no network, no console)."""
import contextlib
import importlib.util
import io
import json
import tempfile
import unittest
import unittest.mock
from pathlib import Path

PATH = Path(__file__).resolve().parents[2] / ".claude/skills/ps5-mod-env/scripts/report.py"
spec = importlib.util.spec_from_file_location("skill_report", PATH)
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


def log(fw="14.42", game="PPSA00000 PS5 (PPSA)", fail=False, skip=False, extra=""):
    return (f"ps5_mod_env firmware check\nfirmware : {fw} (raw 0x14420001)\ndaemon   : 1.3.1 (tester build)\n"
            f"date     : 2026-12-29 10:00 UTC\ngame     : {game}\n\n"
            "[PASS] HTTP server : http://10.0.0.7:9500 PIN 123456\n"
            f"[{'FAIL' if fail else 'PASS'}] PKG install : rc 0x80940010 E_NET /data/homebrew/secret user=someone\n"
            f"[{'SKIP' if skip else 'PASS'}] remote call : ok\n[INFO] apps : 12 entries\n{extra}")


class Report(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        p = unittest.mock.patch.object(report, "ANSWERS", Path(d.name) / "answers.json")
        p.start()
        self.addCleanup(p.stop)

    def test_an_answered_report_is_not_offered_again(self):
        with tempfile.TemporaryDirectory() as d:
            r = report.finish(report.firmware_report(log()), [], d)
            with contextlib.redirect_stdout(io.StringIO()):
                report.main(r["remember"]["no"][2:])
            again = report.finish(report.firmware_report(log()), [], d)
            self.assertEqual(again["status"], "known")
            self.assertEqual(report.finish(report.firmware_report(log(fail=True)), [], d)["status"], "ask")

    def test_a_firmware_in_the_table_is_nothing_new(self):
        self.assertEqual(report.firmware_report(log(), verified={"14.42"})["status"], "nothing_new")

    def test_nothing_private_from_the_log(self):
        r = report.firmware_report(log(fail=True, extra="user someone 10.0.0.7\n"))
        self.assertEqual(r["status"], "ask")
        for bad in ("10.0.0.7", "123456", "/data", "secret", "someone", "PPSA00000", "12 entries", "2026-12-29"):
            self.assertNotIn(bad, r["title"] + r["body"])
        self.assertIn("[FAIL] PKG install (0x80940010 E_NET)", r["body"])
        self.assertIn("PS5 game", r["body"])

    def test_asks_only_for_something_new(self):
        self.assertEqual(report.firmware_report(log())["status"], "ask")
        self.assertEqual(report.firmware_report(log(fw="13.60"))["status"], "nothing_new")
        self.assertEqual(report.firmware_report(log(fw="13.60", fail=True))["status"], "ask")
        self.assertEqual(report.firmware_report(log(game="none running (the game part was not run)"))["status"], "not_ready")
        self.assertEqual(report.firmware_report(log(skip=True))["status"], "not_ready")
        self.assertEqual(report.firmware_report("hello")["status"], "not_ready")

    def test_known_report_is_not_asked_again(self):
        with tempfile.TemporaryDirectory() as d:
            first = report.finish(report.firmware_report(log(fail=True)), [], d, "octo")
            self.assertEqual(first["status"], "ask")
            self.assertEqual(Path(first["after_yes"]["command"][-1]).read_text(encoding="utf-8"), first["body"])
            old = [{"title": first["title"], "body": first["body"], "state": "closed", "html_url": "u"}]
            self.assertEqual(report.finish(report.firmware_report(log(fail=True)), old, d)["status"], "known")
            self.assertEqual(report.finish(report.firmware_report(log()), old, d)["status"], "ask")

    def test_the_user_is_told_which_account_publishes(self):
        with tempfile.TemporaryDirectory() as d:
            r = report.finish(report.firmware_report(log()), [], d, "octo")
            self.assertIn("publicly from the GitHub account @octo", r["ask"])
            self.assertNotIn("octo", r["title"] + r["body"] + r["after_yes"]["or_open"])
            r = report.finish(report.firmware_report(log()), [], d)
            self.assertIn("No GitHub account", r["ask"])
            self.assertNotIn("command", r["after_yes"])

    def test_offers_can_be_turned_off(self):
        def run(*args):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                report.main(list(args))
            return json.loads(out.getvalue())
        bug = ("bug", "--firmware", "13.60", "--daemon", "1.3.1", "--title", "t", "--what", "a", "--steps", "b", "--expected", "c")
        with tempfile.TemporaryDirectory() as d, \
                unittest.mock.patch.object(report, "OFF_FILE", Path(d) / "x" / "reports-off"), \
                unittest.mock.patch.object(report, "signed_in", return_value=""), \
                unittest.mock.patch.object(report, "fetch_issues", return_value=[]) as net:
            self.assertEqual(run("setting"), {"offers": "on"})
            self.assertEqual(run("off"), {"offers": "off"})
            self.assertEqual(run(*bug)["status"], "off")
            net.assert_not_called()
            self.assertEqual(run("on"), {"offers": "on"})
            self.assertEqual(run(*bug)["status"], "ask")

    def test_bug_text_with_private_parts_is_refused(self):
        good = dict(firmware="13.60", daemon="1.3.1", title="GET /perf returns zero", what="cpu_temp_c is 0", steps="call it", expected="a value")
        self.assertEqual(report.bug_report(**good)["status"], "ask")
        for bad in ("at 192.0.2.4", "PIN 123456", "me@example.com", r"C:\Users\someone", "/home/someone/x", "in CUSA00000", "http://x", "my password", "02:00:00:aa:bb:cc"):
            self.assertEqual(report.bug_report(**{**good, "what": bad})["status"], "refused", bad)

    def test_similar_bugs_are_listed(self):
        with tempfile.TemporaryDirectory() as d:
            issues = [{"title": "/perf returns zero on Pro", "body": None, "state": "open", "html_url": "u"}]
            r = report.finish(report.bug_report("13.60", "1.3.1", "GET /perf returns zero", "a", "b", "c"), issues, d)
            self.assertEqual(len(r["similar"]), 1)


if __name__ == "__main__":
    unittest.main()
