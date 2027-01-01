"""Offline tests for the ps5_api tool."""
import contextlib
import io
import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import ps5_ai_bridge as bridge  # noqa: E402


class Client:
    host, api_key = "192.0.2.7", ""

    def __init__(self, status=200, raw=b"{}"):
        self.answer, self.calls = (status, raw), []

    def request_raw(self, method, path):
        self.calls.append((method, path))
        return self.answer

    def request_json(self, method, path, body=None):
        self.calls.append((method, path, body))
        return {"ok": True}


class Api(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.state = Path(d.name) / "s"
        p = unittest.mock.patch.object(bridge.daemon_release, "STATE_DIR", self.state)
        p.start()
        self.addCleanup(p.stop)

    def test_record_keeps_facts_and_no_secrets(self):
        answer = {"ok": True, "code": "E_OK", "data": {"cpu": 0, "api_key": "123456", "pc": "10.0.0.7", "text": "x" * 500, "perf": {"fw_version": "0x1"}}}
        for _ in range(bridge.call_record.MAX_CALLS + 5):
            bridge.call_record.record(self.state, "ps5_api", {"method": "GET", "path": "/perf?key=123456"}, answer)
        raw = (self.state / "calls.jsonl").read_text(encoding="utf-8")
        self.assertEqual(len(raw.splitlines()), bridge.call_record.MAX_CALLS)
        for bad in ("123456", "10.0.0.7", "xxx"):
            self.assertNotIn(bad, raw)
        last = json.loads(raw.splitlines()[-1])
        self.assertEqual((last["call"], last["fields"]), ("ps5_api GET /perf", {"data.cpu": 0, "data.perf.fw_version": "0x1"}))

    def test_json_passes_through(self):
        c = Client(raw=json.dumps({"ok": False, "code": "E_NO_ACTIVE_GAME"}).encode())
        self.assertEqual(bridge.api_call(c, "GET", "/console/crash")["code"], "E_NO_ACTIVE_GAME")
        self.assertTrue(bridge.api_call(c, "POST", "/scan/value", {"mode": "exact"})["ok"])
        self.assertEqual(c.calls[-1], ("POST", "/scan/value", {"mode": "exact"}))

    def test_long_log_keeps_its_end(self):
        r = bridge.api_call(Client(raw=b"a" * 70000 + b"END"), "GET", "/fs?path=/data/x.log")
        self.assertTrue(r["ok"] and r["data"]["cut"] and r["data"]["text"].endswith("END"))
        self.assertEqual(len(r["data"]["text"]), bridge.API_TEXT_LIMIT)

    def test_binary_and_errors(self):
        self.assertEqual(bridge.api_call(Client(raw=b"\x7fELF\0\0"), "GET", "/fs?path=/x")["code"], "E_BINARY")
        self.assertEqual(bridge.api_call(Client(404, b"gone"), "GET", "/x")["code"], "E_HTTP_404")

    def test_a_failing_tool_does_not_end_the_server(self):
        class Off:
            def __getattr__(self, name):
                def refuse(*a, **k):
                    raise ConnectionRefusedError("refused")
                return refuse
        calls = [("ps5_api", {"method": "GET", "path": "/health"}), ("ps5_verify_sprx", {"path": "no-such-file"}), ("ps5_verify_sprx", {})]
        lines = [json.dumps({"id": i, "method": "tools/call", "params": {"name": n, "arguments": a}}) for i, (n, a) in enumerate(calls)]
        out = io.StringIO()
        with unittest.mock.patch.object(sys, "stdin", io.StringIO("\n".join(lines))), contextlib.redirect_stdout(out):
            bridge.run_mcp_stdio(Off())
        codes = [json.loads(json.loads(x)["result"]["content"][0]["text"])["code"] for x in out.getvalue().splitlines()]
        self.assertEqual(codes, ["E_NET", "E_FILE_NOT_FOUND", "E_INVALID_ARG"])
        self.assertEqual(len((self.state / "calls.jsonl").read_text(encoding="utf-8").splitlines()), 3)

    def test_ping_notifications_and_nonsense(self):
        lines = ['{"id": 1, "method": "ping"}', '{"method": "notifications/cancelled", "params": {}}', "[1]", "{", '{"id": 2, "method": "x/y"}']
        out = io.StringIO()
        with unittest.mock.patch.object(sys, "stdin", io.StringIO("\n".join(lines))), contextlib.redirect_stdout(out):
            bridge.run_mcp_stdio(Client())
        ping, unknown = (json.loads(x) for x in out.getvalue().splitlines())
        self.assertEqual((ping["id"], ping["result"]), (1, {}))
        self.assertEqual((unknown["id"], unknown["error"]["code"]), (2, -32601))

    def test_failed_download_keeps_the_old_file(self):
        class Ftp:
            data, size_ = b"new", 3

            def size(self, remote):
                return self.size_

            def retrbinary(self, cmd, cb, blocksize):
                cb(self.data[:2])
                if self.data == b"new!":
                    raise OSError("550")
                cb(self.data[2:3])

            def quit(self):
                pass
        ftp, old = Ftp(), self.state / "old.bin"
        old.parent.mkdir(parents=True, exist_ok=True)
        with unittest.mock.patch.object(bridge, "ftp_connect", lambda *a: ftp):
            def get(**kw):
                return bridge.handle_mcp_call(Client(), "ps5_ftp_transfer", {"direction": "get", "local": str(old), "remote": "/data/x", **kw})
            old.write_bytes(b"old")
            ftp.data = b"new!"
            self.assertRaises(OSError, get)
            self.assertEqual(old.read_bytes(), b"old")
            ftp.data, ftp.size_ = b"new", 9
            self.assertEqual(get()["code"], "E_SIZE_MISMATCH")
            self.assertEqual(old.read_bytes(), b"old")
            ftp.size_ = 3
            self.assertTrue(get()["ok"])
            self.assertEqual(old.read_bytes(), b"new")
            self.assertEqual(get(direction="up")["code"], "E_INVALID_ARG")
        self.assertEqual([p.name for p in old.parent.glob("old*")], ["old.bin"])

    def test_bad_arguments_are_not_sent(self):
        c = Client()
        for m, p in (("DELETE", "/x"), ("GET", "x"), ("GET", "//host/x"), ("GET", "/a b"), ("GET", "/a\r\nX: y"), ("GET", "")):
            self.assertEqual(bridge.api_call(c, m, p)["code"], "E_INVALID_ARG")
        self.assertEqual(c.calls, [])


if __name__ == "__main__":
    unittest.main()
