"""Offline tests for ps5mod.release (no network, no console)."""
import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from ps5mod import release  # noqa: E402

ELF = {release.NORMAL: b"\x7fELF normal", release.TESTER: b"\x7fELF tester"}


def github(tag="v1.4.0", elf=None, base=release.DOWNLOAD_PREFIX):
    files = dict(elf or ELF)
    files[release.SUMS] = "".join(f"{hashlib.sha256(d).hexdigest()} *{n}\n" for n, d in ELF.items()).encode()
    assets = [{"name": n, "browser_download_url": f"{base}{tag}/{n}"} for n in files]

    def get(url):
        if url.startswith(release.API):
            return json.dumps({"tag_name": tag, "assets": assets}).encode()
        return files[url.rsplit("/", 1)[1]]
    return get


class Console:
    def __init__(self, version=None, game=False, loader=True, starts=True):
        self.version, self.game, self.loader, self.starts, self.sent = version, game, loader, starts, []

    def request_json(self, method, path):
        if self.version is None:
            raise OSError("no answer")
        if path == "/health":
            return {"ok": True, "data": {"version": self.version, "flavor": "release"}}
        return {"ok": True, "code": "E_OK"} if self.game else {"ok": False, "code": "E_NO_ACTIVE_GAME"}

    def send_payload(self, path, port):
        if not self.loader:
            return {"ok": False, "hint": "refused"}
        self.sent.append((path.name, port, path.read_bytes()))
        if self.starts:
            self.version = "1.4.0"
        return {"ok": True}


class Release(unittest.TestCase):
    def run_install(self, console, firmware="13.60", get=None, **kw):
        with tempfile.TemporaryDirectory() as d:
            return release.install(console, firmware, Path(d), get=get or github(), sleep=lambda s: None, **kw)

    def test_right_build_for_the_firmware(self):
        for fw, name in (("13.60", release.NORMAL), ("13.6", release.NORMAL), ("14.42", release.TESTER), ("9.00", release.TESTER)):
            c = Console()
            r = self.run_install(c, fw)
            self.assertTrue(r["ok"], r)
            self.assertEqual(c.sent, [(name, 9021, ELF[name])])
            self.assertEqual(r["data"]["tested_on_this_firmware"], name == release.NORMAL)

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
