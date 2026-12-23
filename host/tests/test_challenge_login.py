"""Challenge-response login, client side: a local server plays the daemon's part (nonce, single use, MAC check)."""

import http.server
import json
import socket
import sys
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from ps5mod.client import PS5Client, challenge_mac  # noqa: E402

PIN = "123456"


class FakeDaemon(http.server.BaseHTTPRequestHandler):
    nonces: set = set()
    seen_headers: list = []

    def log_message(self, *a):
        pass

    def _send(self, code, obj):
        data = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/auth/challenge":
            nonce = "%032x" % (len(FakeDaemon.nonces) + 0xabc000)
            FakeDaemon.nonces.add(nonce)
            return self._send(200, {"ok": True, "data": {"nonce": nonce}})
        FakeDaemon.seen_headers.append(dict(self.headers))
        resp = self.headers.get("X-Auth-Response", "")
        if resp and ":" in resp:
            nonce, mac = resp.split(":", 1)
            if nonce in FakeDaemon.nonces and mac == challenge_mac(PIN, nonce, "GET", path):
                FakeDaemon.nonces.discard(nonce)
                return self._send(200, {"ok": True, "data": {"path": path}})
        if self.headers.get("X-API-Key") == PIN:
            return self._send(200, {"ok": True, "data": {"path": path, "via": "pin"}})
        return self._send(401, {"ok": False, "code": "E_UNAUTHORIZED"})


class ChallengeLogin(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = http.server.HTTPServer(("127.0.0.1", 0), FakeDaemon)
        cls.port = cls.srv.server_address[1]
        threading.Thread(target=cls.srv.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls):
        cls.srv.shutdown()

    def setUp(self):
        FakeDaemon.nonces.clear()
        FakeDaemon.seen_headers.clear()

    def test_reference_vector(self):
        # the same constant is asserted in tests/cpp/test_auth_challenge.cpp
        self.assertEqual(challenge_mac("123456", "00112233445566778899aabbccddeeff", "GET", "/health"),
                         "6ee86f61e87c87f780f553477f6546a63d6e450039266ffeaf3e3f8e6ed4fae5")

    def test_pin_never_sent_and_login_works(self):
        c = PS5Client("127.0.0.1", PIN, http_port=self.port, challenge_login=True)
        r = c.request_json("GET", "/proc/active?x=1")
        self.assertTrue(r["ok"])
        self.assertEqual(r["data"]["path"], "/proc/active")
        hdr = FakeDaemon.seen_headers[-1]
        self.assertNotIn("X-API-Key", hdr)
        self.assertNotIn(PIN, json.dumps(hdr))

    def test_wrong_pin_rejected(self):
        c = PS5Client("127.0.0.1", "000000", http_port=self.port, challenge_login=True)
        self.assertEqual(c.request_json("GET", "/proc/active")["code"], "E_UNAUTHORIZED")

    def test_replay_rejected(self):
        c = PS5Client("127.0.0.1", PIN, http_port=self.port, challenge_login=True)
        self.assertTrue(c.request_json("GET", "/a")["ok"])
        used = FakeDaemon.seen_headers[-1]["X-Auth-Response"]
        import urllib.error
        import urllib.request
        req = urllib.request.Request(f"http://127.0.0.1:{self.port}/a", headers={"X-Auth-Response": used})
        with self.assertRaises(urllib.error.HTTPError):
            urllib.request.urlopen(req)

    def test_old_pin_login_still_works(self):
        c = PS5Client("127.0.0.1", PIN, http_port=self.port)
        r = c.request_json("GET", "/proc/active")
        self.assertEqual(r["data"]["via"], "pin")


SECRET = "ab" * 16


class FakeBinary:
    """Plays the binary stream's login: CHALLENGE -> nonce, AUTHR nonce:mac -> OK (HMAC with the secret, method BIN, path /)."""

    def __init__(self, key):
        self.key = key
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(1)
        self.port = self.sock.getsockname()[1]
        self.result = None
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        c, _ = self.sock.accept()
        f = c.makefile("rwb")
        assert f.readline().strip() == b"CHALLENGE"
        nonce = f"{0x1234567:032x}"
        c.sendall((nonce + "\n").encode())
        line = f.readline().decode().strip()
        ok = line == f"AUTHR {nonce}:{challenge_mac(self.key, nonce, 'BIN', '/')}"
        self.result = ok
        c.sendall(b"OK\n" if ok else b"")
        if ok:
            f.readline()                  # the command
            c.sendall((0).to_bytes(8, "little"))
        c.close()


class FakeFtp:
    def __init__(self):
        self.sent = []

    def sendcmd(self, cmd):
        self.sent.append(cmd)
        return "200 " + "ab" * 16 if cmd == "SITE CHALLENGE" else "230 ok"

    def login(self, user, pw):
        self.sent.append(f"LOGIN {user} {pw}")


class StrongSecret(unittest.TestCase):
    def test_ftp_login_by_challenge(self):
        f = FakeFtp()
        PS5Client("127.0.0.1", PIN, secret=SECRET).ftp_login(f)
        nonce = "ab" * 16
        self.assertEqual(f.sent[0], "SITE CHALLENGE")
        self.assertEqual(f.sent[2], f"PASS r:{nonce}:{challenge_mac(SECRET, nonce, 'FTP', '/')}")
        self.assertNotIn(PIN, " ".join(f.sent))

    def test_ftp_login_by_pin_by_default(self):
        f = FakeFtp()
        PS5Client("127.0.0.1", PIN).ftp_login(f)
        self.assertEqual(f.sent, [f"LOGIN anonymous {PIN}"])

    def test_secret_implies_challenge_login_and_is_the_key(self):
        c = PS5Client("127.0.0.1", PIN, secret=SECRET)
        self.assertTrue(c.challenge_login)
        self.assertEqual(c._mac_key(), SECRET)
        self.assertNotEqual(challenge_mac(SECRET, "00" * 16, "GET", "/x"), challenge_mac(PIN, "00" * 16, "GET", "/x"))

    def test_binary_stream_login_with_secret(self):
        fb = FakeBinary(SECRET)
        c = PS5Client("127.0.0.1", PIN, bin_port=fb.port, secret=SECRET)
        self.assertEqual(c.bin_stream_command("DUMP_EBOOT"), b"")
        self.assertTrue(fb.result)

    def test_binary_stream_wrong_secret_rejected(self):
        fb = FakeBinary(SECRET)
        c = PS5Client("127.0.0.1", PIN, bin_port=fb.port, secret="cd" * 16)
        with self.assertRaises(ConnectionError):
            c.bin_stream_command("DUMP_EBOOT")
        self.assertFalse(fb.result)


if __name__ == "__main__":
    unittest.main()
