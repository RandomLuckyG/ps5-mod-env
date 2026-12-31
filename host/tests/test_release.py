"""Offline tests for ps5mod.release (no network, no console)."""
import hashlib
import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from ps5mod import release  # noqa: E402

ELF = {release.NORMAL: b"\x7fELF normal", release.TESTER: b"\x7fELF tester"}


LOG = ("ps5_mod_env firmware check\nfirmware : {fw} (raw 0x14420001)\ndaemon   : 1.4.0 (tester build)\ndate     : {date}\n\n[PASS] process list : ok\n{extra}\n"
       "RESULT: x passed - {result}\n")
PASSED, PART1 = "ALL TESTS PASSED.", "PART 1 OK, GAME PART NOT RUN (start any game and run the check again)."


def log(result=PASSED, fw="14.42", extra="", date="d1"):
    return LOG.format(fw=fw, result=result, extra=extra, date=date)


def github(tag="v1.4.0", elf=None, base=release.DOWNLOAD_PREFIX, table=("13.60",)):
    files = dict(elf or ELF)
    files[release.SUMS] = "".join(f"{hashlib.sha256(d).hexdigest()} *{n}\n" for n, d in ELF.items()).encode()
    assets = [{"name": n, "browser_download_url": f"{base}{tag}/{n}"} for n in files]

    def get(url):
        if url == release.TABLE_URL:
            if table is None:
                raise OSError("offline")
            return json.dumps({"verified": {f: "" for f in table}}).encode()
        if url.startswith(release.API):
            return json.dumps({"tag_name": tag, "assets": assets}).encode()
        return files[url.rsplit("/", 1)[1]]
    return get


class Console:
    def __init__(self, version=None, game=False, loader=True, starts=True, flavor="release", report=""):
        self.flavor, self.report = flavor, report
        self.version, self.game, self.loader, self.starts, self.sent = version, game, loader, starts, []

    def request_json(self, method, path):
        if self.version is None:
            raise OSError("no answer")
        if path == "/health":
            return {"ok": True, "data": {"version": self.version, "flavor": self.flavor}}
        if path == "/tester/report":
            return {"ok": True, "data": {"report": self.report}}
        return {"ok": True, "code": "E_OK"} if self.game else {"ok": False, "code": "E_NO_ACTIVE_GAME"}

    def send_payload(self, path, port):
        if not self.loader:
            return {"ok": False, "hint": "refused"}
        self.sent.append((path.name, port, path.read_bytes()))
        if self.starts:
            self.version = "1.4.0"
            self.flavor = "tester" if path.name == release.TESTER else "release"
        return {"ok": True}


class Release(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        p = unittest.mock.patch.object(release, "STATE_DIR", Path(d.name) / "state")
        p.start()
        self.addCleanup(p.stop)

    def run_install(self, console, firmware="13.60", get=None, **kw):
        with tempfile.TemporaryDirectory() as d:
            return release.install(console, firmware, Path(d), get=get or github(), sleep=lambda s: None, **kw)

    def test_right_build_for_the_firmware(self):
        for fw, name in (("13.60", release.NORMAL), ("13.6", release.NORMAL), ("14.42", release.TESTER), ("9.00", release.TESTER)):
            c = Console()
            r = self.run_install(c, fw)
            self.assertTrue(r["ok"], r)
            self.assertEqual(c.sent, [(name, 9021, ELF[name])])
            self.assertEqual(r["data"]["firmware_listed"], name == release.NORMAL)

    def test_a_firmware_added_to_the_table_needs_no_check(self):
        c = Console()
        self.assertTrue(self.run_install(c, "14.42", get=github(table=("13.60", "14.42")))["ok"])
        self.assertEqual(c.sent[0][0], release.NORMAL)

    def test_table_offline_uses_the_local_copy(self):
        c = Console()
        self.run_install(c, "13.60", get=github(table=None))
        self.assertEqual(c.sent[0][0], release.NORMAL)

    def test_check_then_normal_and_never_again(self):
        c = Console()
        self.assertTrue(self.run_install(c, "14.42")["ok"])
        self.assertEqual(self.run_install(c, "14.42")["code"], "E_CHECK_PENDING")
        c.report = log(PART1)
        self.assertEqual(self.run_install(c, "14.42")["data"]["check"], "part1")
        c.report, c.game = log(), True
        r = self.run_install(c, "14.42")
        self.assertEqual((r["code"], r["data"]["check"]), ("E_GAME_RUNNING", "passed"))
        self.assertTrue(r["data"]["report"])
        self.assertEqual((release.STATE_DIR / "firmware-check-14.42.txt").read_text(encoding="utf-8"), c.report)
        c.game = False
        r = self.run_install(c, "14.42")
        self.assertTrue(r["ok"] and r["data"]["sent"], r)
        self.assertEqual((c.sent[-1][0], c.flavor), (release.NORMAL, "release"))
        new = Console("1.3.0")   # a later update goes straight to the normal ELF
        self.assertTrue(self.run_install(new, "14.42", update=True)["ok"])
        self.assertEqual([x[0] for x in new.sent], [release.NORMAL])

    def test_failed_or_skipped_check_never_gets_the_normal_build(self):
        bad = log("SOME CHECKS FAILED.", extra="[FAIL] remote call : E_X")
        c = Console("1.4.0", flavor="tester", report=bad)
        r = self.run_install(c, "14.42")
        self.assertEqual((r["code"], r["data"]["failed"]), ("E_CHECK_FAILED", ["remote call"]))
        c.report = log("INCOMPLETE, NOT A FULL PASS (some checks were skipped).")
        self.assertEqual(self.run_install(c, "14.42")["code"], "E_CHECK_PENDING")
        self.assertEqual((c.sent, release.passed_here()), ([], {}))
        old = Console("1.3.0", flavor="tester", report=bad)   # a new release is checked again
        self.assertTrue(self.run_install(old, "14.42", update=True)["ok"])
        self.assertEqual(old.sent[0][0], release.TESTER)

    def failing(self, *lines, dates=("d1", "d2")):
        c = Console("1.4.0", flavor="tester")
        for d in dates:
            c.report = log("SOME CHECKS FAILED.", extra="\n".join(f"[FAIL] {x} : E_X" for x in lines), date=d)
            r = self.run_install(c, "14.42")
            self.assertEqual((r["code"], c.sent), ("E_CHECK_FAILED", []))
        return r

    def test_failure_is_reported_only_after_two_runs(self):
        self.assertFalse(self.failing("process list and app info", dates=("d1", "d1"))["data"]["report"])
        r = self.failing("process list and app info")
        self.assertEqual((r["data"]["cause"], r["data"]["report"]), ("release", True))
        self.assertFalse(self.failing("VM map of the game", dates=("d3",))["data"]["report"])   # another failure starts over

    def test_kstuff_and_setup_failures_are_not_the_release(self):
        for lines, cause in ((["private executable page in the game"], "kstuff"), (["remote call into the game (ptrace)", "FTP server answers"], "kstuff"),
                             (["HTTP server (9500) answers"], "setup"), (["remote call into the game (ptrace)", "VM map of the game"], "release"),
                             (["hook (ret_int) on the private page"], "release")):
            r = self.failing(*lines)
            self.assertEqual((r["data"]["cause"], r["data"]["report"]), (cause, cause == "release"), lines)

    def test_cause_names_match_the_daemon(self):
        src = (Path(__file__).resolve().parents[2] / "src/firmware_check.cpp").read_text(encoding="utf-8")
        for name in release.KSTUFF_CHECKS + release.SETUP_CHECKS:
            self.assertIn(f'add("{name}', src)

    def test_pass_after_the_user_fixed_kstuff(self):
        self.failing("remote call into the game (ptrace)")
        c = Console("1.4.0", flavor="tester", report=log(date="d9"))
        self.run_install(c, "14.42")
        self.assertEqual(c.sent[0][0], release.NORMAL)

    def test_wrong_firmware_from_the_user(self):
        c = Console("1.4.0", flavor="tester", report=log(fw="14.40"))
        self.assertEqual(self.run_install(c, "14.42")["code"], "E_FIRMWARE_MISMATCH")
        self.assertEqual(release.passed_here(), {})

    def test_published_table_is_in_the_docs(self):
        root = Path(__file__).resolve().parents[2]
        for fw in json.loads((root / "docs/compatibility.json").read_text(encoding="utf-8"))["verified"]:
            self.assertRegex(fw, r"^\d{1,2}\.\d{2}$")
            for doc in ("README.md", "docs/FIRMWARE_COMPATIBILITY.md"):
                self.assertIn(f"| {fw} |", (root / doc).read_text(encoding="utf-8"), doc)

    def test_firmware_is_required(self):
        c = Console()
        self.assertEqual(self.run_install(c, "")["code"], "E_INVALID_ARG")
        self.assertEqual(c.sent, [])

    def test_a_running_daemon_is_not_replaced_silently(self):
        c = Console("1.3.0")
        self.assertEqual(self.run_install(c)["code"], "E_ALREADY_RUNNING")
        self.assertEqual(c.sent, [])
        self.assertTrue(self.run_install(c, update=True)["data"]["sent"])

    def test_never_while_a_game_runs(self):
        c = Console("1.3.0", game=True)
        self.assertEqual(self.run_install(c, update=True)["code"], "E_GAME_RUNNING")
        self.assertEqual(c.sent, [])

    def test_newest_already_runs(self):
        c = Console("1.4.0")
        self.assertFalse(self.run_install(c, update=True)["data"]["sent"])
        self.assertEqual(c.sent, [])

    def test_wrong_checksum_or_foreign_address_is_never_sent(self):
        c = Console()
        bad = github(elf={**ELF, release.NORMAL: b"\x7fELF changed"})
        self.assertEqual(self.run_install(c, get=bad)["code"], "E_CHECKSUM")
        self.assertEqual(self.run_install(c, get=github(base="https://example.com/"))["code"], "E_RELEASE")
        self.assertEqual(c.sent, [])

    def test_no_loader_and_no_answer(self):
        self.assertEqual(self.run_install(Console(loader=False))["code"], "E_LOADER_UNREACHABLE")
        self.assertEqual(self.run_install(Console(starts=False))["code"], "E_NO_ANSWER")


if __name__ == "__main__":
    unittest.main()
