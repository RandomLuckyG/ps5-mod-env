"""Offline tests for the skill's report script (no network, no console)."""
import contextlib
import hashlib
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


def call(i, name="ps5_api GET /perf", ok=True, code="E_OK", **fields):
    return {"id": i, "time": 1, "call": name, "ok": ok, "code": code, "fields": {"data." + k: v for k, v in fields.items()}}


FACTS = [call("h", "ps5_api GET /health", version="1.3.1"), call("p", fw_version="0x13600007")]
TEXT = dict(title="GET /perf returns zero", what="cpu_temp_c is 0", steps="call it", expected="a value")


class Report(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.home = Path(d.name)
        for name, value in (("HOME", self.home), ("ANSWERS", self.home / "answers.json"), ("OFF_FILE", self.home / "off")):
            p = unittest.mock.patch.object(report, name, value)
            p.start()
            self.addCleanup(p.stop)

    def firmware(self, text, fw="14.42", runs=2, cause="release", change="", **kw):
        (self.home / f"firmware-check-{fw}.txt").write_bytes((text + change).encode())
        entry = {"sha256": hashlib.sha256(text.encode()).hexdigest(), "runs": ["r"] * runs, "cause": cause}
        (self.home / "checks.json").write_text(json.dumps({fw: entry}), encoding="utf-8")
        return report.firmware_report(fw, **kw)

    def bug(self, calls, ids, fields=(), newest="v1.3.1-beta", **text):
        (self.home / "calls.jsonl").write_text("\n".join(json.dumps(c) for c in calls), encoding="utf-8")
        return report.bug_report(ids, list(fields), newest=newest, **{**TEXT, **text})

    def test_nothing_private_from_the_log(self):
        r = self.firmware(log(fail=True, extra="user someone 10.0.0.7\n"))
        self.assertEqual(r["status"], "ask", r)
        for bad in ("10.0.0.7", "123456", "/data", "secret", "someone", "PPSA00000", "12 entries", "2026-12-29"):
            self.assertNotIn(bad, r["title"] + r["body"])
        self.assertIn("[FAIL] PKG install (0x80940010 E_NET)", r["body"])
        self.assertIn("PS5 game", r["body"])

    def test_asks_only_for_a_new_result(self):
        self.assertEqual(self.firmware(log())["status"], "ask")
        self.assertEqual(self.firmware(log(), verified={"14.42"})["status"], "nothing_new")
        self.assertEqual(self.firmware(log(fail=True), verified={"14.42"})["status"], "nothing_new")
        self.assertEqual(self.firmware(log(game="none running (the game part was not run)"))["status"], "not_ready")
        self.assertEqual(self.firmware(log(skip=True))["status"], "not_ready")

    def test_a_failure_needs_two_runs_and_the_release_as_cause(self):
        self.assertEqual(self.firmware(log(fail=True), runs=1)["status"], "not_ready")
        self.assertEqual(self.firmware(log(fail=True), cause="kstuff")["status"], "not_ready")
        self.assertEqual(self.firmware(log(fail=True), cause="setup")["status"], "not_ready")

    def test_only_the_stored_log_of_that_firmware_counts(self):
        self.assertEqual(report.firmware_report("14.42")["status"], "not_ready")
        self.assertEqual(self.firmware(log(), change="[PASS] more : x\n")["status"], "not_ready")
        self.assertEqual(self.firmware(log(fw="14.40"))["status"], "not_ready")
        self.assertEqual(self.firmware("hello")["status"], "not_ready")

    def test_known_or_answered_is_not_asked_again(self):
        with tempfile.TemporaryDirectory() as d:
            first = report.finish(self.firmware(log(fail=True)), [], d)
            self.assertEqual(first["status"], "ask")
            self.assertEqual(Path(d, "ps5-mod-env-report.md").read_text(encoding="utf-8"), first["body"])
            old = [{"title": first["title"], "body": first["body"], "state": "closed", "html_url": "u"}]
            self.assertEqual(report.finish(self.firmware(log(fail=True)), old, d)["status"], "known")
            with contextlib.redirect_stdout(io.StringIO()):
                report.main(first["remember"]["no"][2:])
            self.assertEqual(report.finish(self.firmware(log(fail=True)), [], d)["status"], "known")
            self.assertEqual(report.finish(self.firmware(log()), [], d)["status"], "ask")

    def test_the_user_is_told_which_account_publishes(self):
        with tempfile.TemporaryDirectory() as d:
            r = report.finish(self.firmware(log()), [], d, "octo")
            self.assertIn("publicly from the GitHub account @octo", r["ask"])
            self.assertNotIn("octo", r["title"] + r["body"] + r["after_yes"]["or_open"])
            r = report.finish(self.firmware(log()), [], d)
            self.assertIn("No GitHub account", r["ask"])
            self.assertNotIn("command", r["after_yes"])

    def test_bug_is_built_from_recorded_answers(self):
        calls = FACTS + [call("a", cpu_temp_c=0), call("b", cpu_temp_c=0)]
        r = self.bug(calls, ["a", "b"], ["data.cpu_temp_c"])
        self.assertEqual(r["status"], "ask", r)
        self.assertIn("- Firmware: 13.60\n- Daemon: 1.3.1", r["body"])
        self.assertEqual(r["body"].count("data.cpu_temp_c=0"), 2)

    def test_bug_without_evidence_is_not_offered(self):
        two = [call("a", cpu_temp_c=0), call("b", cpu_temp_c=0)]
        self.assertEqual(self.bug(FACTS + two, ["a"], ["data.cpu_temp_c"])["status"], "not_ready")
        self.assertEqual(self.bug(FACTS + two, ["a", "a"], ["data.cpu_temp_c"])["status"], "not_ready")
        self.assertEqual(self.bug(FACTS + two, ["a", "zz"], ["data.cpu_temp_c"])["status"], "not_ready")
        self.assertEqual(self.bug(FACTS + two, ["a", "b"])["status"], "not_ready")
        self.assertEqual(self.bug(FACTS + two, ["a", "b"], ["data.other"])["status"], "not_ready")
        self.assertEqual(self.bug(two, ["a", "b"], ["data.cpu_temp_c"])["status"], "not_ready")
        self.assertEqual(self.bug(FACTS + two, ["a", "b"], ["data.cpu_temp_c"], newest="v1.4.0")["status"], "not_ready")
        mixed = [call("a", ok=False, code="E_X"), call("b")]
        self.assertEqual(self.bug(FACTS + mixed, ["a", "b"])["status"], "not_ready")
        setup = [call(i, ok=False, code="E_UNAUTHORIZED") for i in "ab"]
        self.assertEqual(self.bug(FACTS + setup, ["a", "b"])["status"], "not_ready")

    def test_bug_text_with_private_parts_is_refused(self):
        calls = FACTS + [call(i, ok=False, code="E_SCAN_FAILED") for i in "ab"]
        self.assertEqual(self.bug(calls, ["a", "b"])["status"], "ask")
        for bad in ("at 192.0.2.4", "PIN 123456", "me@example.com", r"C:\Users\someone", "/home/someone/x", "in CUSA00000", "http://x", "my password", "02:00:00:aa:bb:cc"):
            self.assertEqual(self.bug(calls, ["a", "b"], what=bad)["status"], "refused", bad)

    def test_similar_bugs_are_listed(self):
        calls = FACTS + [call(i, ok=False, code="E_SCAN_FAILED") for i in "ab"]
        issues = [{"title": "/perf returns zero on Pro", "body": None, "state": "open", "html_url": "u"}]
        self.assertEqual(len(report.finish(self.bug(calls, ["a", "b"]), issues, str(self.home))["similar"]), 1)

    def test_offers_can_be_turned_off(self):
        def run(*args):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                report.main(list(args))
            return json.loads(out.getvalue())
        with unittest.mock.patch.object(report, "fetch_verified") as net:
            self.assertEqual(run("setting"), {"offers": "on"})
            self.assertEqual(run("off"), {"offers": "off"})
            self.assertEqual(run("firmware", "14.42")["status"], "off")
            net.assert_not_called()
            self.assertEqual(run("on"), {"offers": "on"})
            self.assertEqual(run("firmware", "14.42")["status"], "not_ready")


if __name__ == "__main__":
    unittest.main()
