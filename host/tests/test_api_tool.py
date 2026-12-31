"""Offline tests for the ps5_api tool."""
import contextlib
import io
import json
import sys
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import ps5_ai_bridge as bridge  # noqa: E402


class Client:
    def __init__(self, status=200, raw=b"{}"):
        self.answer, self.calls = (status, raw), []

    def request_raw(self, method, path):
        self.calls.append((method, path))
        return self.answer

    def request_json(self, method, path, body=None):
        self.calls.append((method, path, body))
        return {"ok": True}


class Api(unittest.TestCase):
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

    def test_bad_arguments_are_not_sent(self):
        c = Client()
        for m, p in (("DELETE", "/x"), ("GET", "x"), ("GET", "//host/x"), ("GET", "/a b"), ("GET", "/a\r\nX: y"), ("GET", "")):
            self.assertEqual(bridge.api_call(c, m, p)["code"], "E_INVALID_ARG")
        self.assertEqual(c.calls, [])


if __name__ == "__main__":
    unittest.main()
