"""One virtual pad that stays connected, and no old picture that looks like a new one."""
import http.server
import json
import socket
import sys
import tempfile
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402

PNG = b"\x89PNG\r\n\x1a\n" + b"\0" * 32


class Pad:
    """A daemon whose pad is closed at first."""

    def __init__(self, opens=True, refuse=None):
        self.open, self.opens, self.refuse, self.sent = False, opens, refuse, []

    def request_json(self, method, path, body=None, params=None, timeout=None):
        self.sent.append(path)
        if path == "/pad/open":
            if self.refuse:
                return {"ok": False, "code": self.refuse, "data": {}}
            self.open, self.timeout, self.body = self.opens, timeout, body
            return {"ok": True, "data": {"opened": self.opens, "detail": "x"}}
        return {"ok": True, "data": {"injected": True, "pressed": self.open}}


class PressTest(unittest.TestCase):
    def press(self, pad):
        return bridge.handle_mcp_call(pad, "ps5_pad_send", {"buttons": 64})

    def test_opens_once_and_stays_open(self):
        pad = Pad()
        for _ in range(3):
            self.assertTrue(self.press(pad)["data"]["pressed"])
        self.assertEqual(pad.sent, ["/pad/inject", "/pad/open", "/pad/inject", "/pad/inject", "/pad/inject"])
        self.assertGreater(pad.timeout, 30)
        self.assertTrue(pad.body["takeover"])

    def test_does_not_press_when_refused(self):
        self.assertEqual(self.press(Pad(refuse="E_USER_HAS_PAD"))["code"], "E_USER_HAS_PAD")
        self.assertEqual(self.press(Pad(opens=False))["code"], "E_VPAD")


class ScreenshotTest(unittest.TestCase):
    def grab(self, headers, status=200, body=PNG, **kw):
        seen = []

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                seen.append(self.path)
                self.send_response(status)
                for k, v in headers.items():
                    self.send_header(k, v)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        srv = http.server.HTTPServer(("127.0.0.1", 0), H)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        try:
            with tempfile.TemporaryDirectory() as d:
                out = Path(d) / "a.png"
                r = bridge.PS5Client("127.0.0.1", http_port=srv.server_port).grab_screenshot(out, max_dim=0, **kw)
                return r, out.exists(), seen[0]
        finally:
            srv.shutdown()
            srv.server_close()

    def test_fresh_and_old(self):
        r, saved, url = self.grab({"X-Capture-Fresh": "1", "X-Capture-Age": "0"})
        self.assertTrue(r["ok"] and r["fresh"] and saved and "open_pad=1" in url)
        r, saved, _ = self.grab({"X-Capture-Fresh": "0", "X-Capture-Age": "900"})
        self.assertEqual((r["ok"], r["code"], r["data"]["age_s"], saved), (False, "E_NO_NEW_CAPTURE", 900, False))
        r, saved, url = self.grab({"X-Capture-Fresh": "0", "X-Capture-Age": "900"}, trigger=False)   # asked for the old one
        self.assertTrue(r["ok"] and r["fresh"] is False and saved and "open_pad=0" in url)
        r, _, url = self.grab({}, open_pad=False)                                                    # an older daemon
        self.assertTrue(r["ok"] and r["fresh"] is None and "open_pad=0" in url)

    def test_refusal_is_passed_on(self):
        body = json.dumps({"ok": False, "code": "E_USER_HAS_PAD", "data": {}, "hint": ""}).encode()
        self.assertEqual(self.grab({}, 409, body)[0]["code"], "E_USER_HAS_PAD")


class PayloadOutput(unittest.TestCase):
    def send(self, seconds, end=True):
        srv = socket.create_server(("127.0.0.1", 0))
        got = []

        def loader():
            c, _ = srv.accept()
            with c:
                while chunk := c.recv(4096):
                    got.append(chunk)
                try:
                    c.sendall(b"hello from the payload\n")
                    if not end:
                        threading.Event().wait(1.5)
                except OSError:
                    pass

        t = threading.Thread(target=loader, daemon=True)
        t.start()
        with srv, tempfile.TemporaryDirectory() as d:
            elf = Path(d) / "x.elf"
            elf.write_bytes(b"E" * 9000)
            r = bridge.PS5Client("127.0.0.1").send_payload(elf, srv.getsockname()[1], seconds)
            t.join(5)
        self.assertEqual(len(b"".join(got)), 9000)
        return r

    def test_output(self):
        r = self.send(5)
        self.assertEqual((r["output"], r["payload_ended"]), ("hello from the payload\n", True))
        r = self.send(0.5, end=False)
        self.assertEqual((r["output"], r["payload_ended"]), ("hello from the payload\n", False))
        self.assertNotIn("output", self.send(0))


if __name__ == "__main__":
    unittest.main()
