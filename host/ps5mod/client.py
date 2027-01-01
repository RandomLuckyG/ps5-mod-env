"""REST + binary TCP client for the ps5_mod_env daemon (stdlib only)."""

import ftplib
import hmac
import hashlib
import json
import os
import socket
import struct
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any, Dict, Optional, Tuple

from .screenshot import changed_percent, convert_screenshot
from .sprx_audit import verify_sprx

# Downloaded images land here; override with PS5MOD_CACHE (an installed package has no repo folder next to it).
CACHE_DIR = Path(os.environ.get("PS5MOD_CACHE") or (Path(__file__).resolve().parent.parent / "cache"))


def challenge_mac(pin: str, nonce: str, method: str, path: str) -> str:
    """HMAC-SHA256(PIN, nonce LF METHOD LF path), the proof the daemon checks (src/auth_challenge.hpp)."""
    msg = f"{nonce}\n{method}\n{path}".encode()
    return hmac.new(pin.encode("utf-8"), msg, hashlib.sha256).hexdigest()


class PS5Client:
    def __init__(self, host: str, api_key: str = "", http_port: int = 9500, bin_port: int = 9501, timeout: float = 15.0,
                 challenge_login: bool = False, secret: str = ""):
        self.host = host
        self.api_key = api_key
        # True: do not send the PIN; ask GET /auth/challenge for a nonce and send X-Auth-Response (HTTP, bodies of any
        # size, and the binary stream :9501; FTP still uses the PIN). Default False = old behaviour.
        self.challenge_login = challenge_login
        # Optional config.json "auth_secret" of the console (32..128 hex chars): the HMAC key instead of the PIN. Implies
        # challenge_login. With it a recorded login cannot be brute-forced offline.
        self.secret = secret
        if secret:
            self.challenge_login = True
        self.http_port = http_port
        self.bin_port = bin_port
        self.timeout = timeout
        self._silent = False      # the last request got no answer: knock first, so that an unreachable console costs 3 s

    @property
    def base_url(self) -> str:
        return f"http://{self.host}:{self.http_port}"

    def _auth_headers(self, method: str, path: str) -> Dict[str, str]:
        if not self.api_key and not self.secret:
            return {}
        if not self.challenge_login:
            return {"X-API-Key": self.api_key}
        try:
            with urllib.request.urlopen(self.base_url + "/auth/challenge", timeout=self.timeout) as resp:
                nonce = json.loads(resp.read().decode("utf-8"))["data"]["nonce"]
        except Exception:
            return {"X-API-Key": self.api_key}   # daemon without the feature: fall back to the PIN
        return {"X-Auth-Response": f"{nonce}:{challenge_mac(self._mac_key(), nonce, method, path)}"}

    def _mac_key(self) -> str:
        return self.secret or self.api_key

    def _bin_login(self, sock: "socket.socket") -> None:
        """Log in on the binary stream: challenge response when challenge_login is on, else AUTH <PIN>."""
        if not (self.api_key or self.secret):
            return
        if self.challenge_login:
            sock.sendall(b"CHALLENGE\n")
            buf = b""
            while not buf.endswith(b"\n"):
                c = sock.recv(1)
                if not c:
                    raise ConnectionError("PS5 closed the binary stream during the challenge")
                buf += c
            nonce = buf.strip().decode()
            sock.sendall(f"AUTHR {nonce}:{challenge_mac(self._mac_key(), nonce, 'BIN', '/')}\n".encode())
        else:
            sock.sendall(f"AUTH {self.api_key}\n".encode())
        try:
            ack = self._recv_exact(sock, 3)
        except EOFError:
            ack = b""  # the daemon closes the socket on a wrong login or while locked out
        if ack != b"OK\n":
            raise ConnectionError("PS5 rejected the login (wrong PIN or secret, or locked out for 60 s)")

    def ftp_login(self, ftp: "ftplib.FTP") -> None:
        """Log in on an ftplib.FTP that is already connected: challenge login (SITE CHALLENGE, PASS r:<nonce>:<mac>) when
        challenge_login/secret is set, else USER anonymous / PASS <PIN>."""
        if not self.challenge_login:
            ftp.login("anonymous", self.api_key)
            return
        nonce = ftp.sendcmd("SITE CHALLENGE")[4:].strip()
        ftp.sendcmd("USER anonymous")
        ftp.sendcmd(f"PASS r:{nonce}:{challenge_mac(self._mac_key(), nonce, 'FTP', '/')}")

    def request_json(self, method: str, path: str, body: Optional[Dict[str, Any]] = None,
                     params: Optional[Dict[str, Any]] = None, timeout: Optional[float] = None) -> Dict[str, Any]:
        try:
            self._knock(timeout or self.timeout)
        except OSError as e:
            self._silent = True
            return {"ok": False, "code": "E_NET", "data": {}, "hint": str(e)}
        url = self.base_url + path
        if params:
            q = urllib.parse.urlencode({k: v for k, v in params.items() if v is not None})
            if q:
                url += ("&" if "?" in url else "?") + q
        headers: Dict[str, str] = self._auth_headers(method, path.split("?", 1)[0])
        data = None
        if body is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(body).encode("utf-8")
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=timeout or self.timeout) as resp:
                raw = resp.read().decode("utf-8", errors="replace")
                self._silent = False
                return json.loads(raw)
        except urllib.error.HTTPError as e:
            try:
                raw = e.read().decode("utf-8", errors="replace")
            finally:
                e.close()
            try:
                return json.loads(raw)
            except Exception:
                return {"ok": False, "code": f"E_HTTP_{e.code}", "data": {}, "hint": raw}
        except Exception as e:
            self._silent = True
            return {"ok": False, "code": "E_NET", "data": {}, "hint": str(e)}

    def _knock(self, timeout: float) -> None:
        """Raises OSError after 3 s when nobody is there, before a request with a long timeout waits for it."""
        if self._silent or timeout > 20:
            socket.create_connection((self.host, self.http_port), timeout=3).close()

    def request_raw(self, method: str, path: str, raw_body: Optional[bytes] = None,
                    params: Optional[Dict[str, Any]] = None) -> Tuple[int, bytes]:
        status, body, _ = self.request_full(method, path, raw_body, params)
        return status, body

    def request_full(self, method: str, path: str, raw_body: Optional[bytes] = None, params: Optional[Dict[str, Any]] = None,
                     timeout: Optional[float] = None) -> Tuple[int, bytes, Dict[str, str]]:
        self._knock(timeout or self.timeout)
        url = self.base_url + path
        if params:
            q = urllib.parse.urlencode({k: v for k, v in params.items() if v is not None})
            if q:
                url += ("&" if "?" in url else "?") + q
        headers: Dict[str, str] = self._auth_headers(method, path.split("?", 1)[0])
        if raw_body is not None:
            headers["Content-Type"] = "application/octet-stream"
        req = urllib.request.Request(url, data=raw_body, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=timeout or self.timeout) as resp:
                return resp.status, resp.read(), dict(resp.headers.items())
        except urllib.error.HTTPError as e:
            try:
                return e.code, e.read(), dict(e.headers.items())
            finally:
                e.close()

    # Binary TCP Stream (port 9501 - authenticated with AUTH <key>)
    def bin_stream_command(self, cmd: str) -> bytes:
        with socket.create_connection((self.host, self.bin_port), timeout=self.timeout) as sock:
            self._bin_login(sock)
            sock.sendall((cmd.strip() + "\n").encode("utf-8"))
            hdr = self._recv_exact(sock, 8)
            length = struct.unpack("<Q", hdr)[0]
            if length == 0:
                return b""
            return self._recv_exact(sock, length)

    def grab_screenshot(self, out_path: Path, trigger: bool = True,
                        crop: Optional[Tuple[int, int, int, int]] = None,
                        max_dim: int = 1280, open_pad: bool = True) -> Dict[str, Any]:
        """Screenshot of the console as a picture on the PC. trigger: take a new one. It uses the virtual pad that is
        connected; open_pad: open one when there is none (and leave it connected). An old picture is never returned as a
        new one: the answer is E_NO_NEW_CAPTURE and no file is written."""
        import time as _time
        t0 = _time.perf_counter()
        status, raw, headers = self.request_full("GET", "/capture/live", params={
            "trigger": "1" if trigger else "0", "open_pad": "1" if trigger and open_pad else "0"}, timeout=max(self.timeout, 45))
        if status != 200 or not raw:
            try:
                return json.loads(raw.decode("utf-8"))
            except ValueError:
                return {"ok": False, "code": "E_NO_CAPTURE", "hint": "No screenshot captured from PS5"}
        fresh = {"1": True, "0": False}.get(headers.get("X-Capture-Fresh", ""))      # None: daemon older than 1.3.3
        age = headers.get("X-Capture-Age")
        about = {"fresh": fresh, "age_s": int(age) if age and age.isdigit() else None}
        if trigger and fresh is False:
            return {"ok": False, "code": "E_NO_NEW_CAPTURE", "data": about,
                    "hint": "The console made no new screenshot; the newest one is old and was not saved. Is the virtual pad open (GET /pad/status)? "
                            "If it is, POST /pad/reset and try once more; some screens block screenshots"}

        # Detect source format by magic bytes
        if raw[:8] == b"\x89PNG\r\n\x1a\n":
            src_ext = ".png"
        elif raw[:3] == b"\xff\xd8\xff":
            src_ext = ".jpg"
        else:
            src_ext = ".jxr"

        out_path.parent.mkdir(parents=True, exist_ok=True)
        need_convert = (src_ext != out_path.suffix.lower()) or (crop is not None) or (max_dim > 0 and src_ext == ".jxr")
        if not need_convert:
            out_path.write_bytes(raw)
            ms = (_time.perf_counter() - t0) * 1000
            return {"ok": True, "path": str(out_path), "format": src_ext.lstrip("."), "bytes": len(raw),
                    "latency_ms": round(ms, 1), "changed_percent": changed_percent(out_path), **about}

        with tempfile.NamedTemporaryFile(suffix=src_ext, delete=False) as tf:
            tf.write(raw)
            tmp = Path(tf.name)
        try:
            conv = convert_screenshot(tmp, out_path, crop=crop, max_dim=max_dim)
            ms = (_time.perf_counter() - t0) * 1000
            if conv.get("ok"):
                return {"ok": True, "path": str(out_path), "src_format": src_ext.lstrip("."),
                        "bytes": out_path.stat().st_size,
                        "backend": conv.get("backend"), "latency_ms": round(ms, 1),
                        "changed_percent": changed_percent(out_path), **about}
            # Fallback: save raw bytes with original extension if converter unavailable
            raw_out = out_path.with_suffix(src_ext)
            raw_out.write_bytes(raw)
            return {"ok": True, "path": str(raw_out), "src_format": src_ext.lstrip("."),
                    "bytes": len(raw), "note": conv.get("error", "saved raw"),
                    "latency_ms": round(ms, 1), **about}
        finally:
            try:
                tmp.unlink()
            except OSError:
                pass

    @staticmethod
    def _recv_exact(sock: socket.socket, n: int) -> bytes:
        buf = bytearray()
        while len(buf) < n:
            chunk = sock.recv(min(65536, n - len(buf)))
            if not chunk:
                raise EOFError(f"Unexpected EOF after {len(buf)}/{n} bytes")
            buf.extend(chunk)
        return bytes(buf)

    def send_payload(self, local_path: Path, port: int = 0, output_s: float = 0) -> Dict[str, Any]:
        """Send an .elf or .bin payload to the PS5 loader (auto-detects 9021/9020/9022/9023 if port=0). output_s: stay
        connected that long and return what the payload prints (elfldr sends it back on the same connection)."""
        data = local_path.read_bytes()
        ports = [port] if port > 0 else [9021, 9020, 9022, 9023]
        last_err = ""
        for p in ports:
            try:
                with socket.create_connection((self.host, p), timeout=4.0) as s:
                    s.sendall(data)
                    answer: Dict[str, Any] = {"ok": True, "port": p, "bytes": len(data), "file": str(local_path)}
                    if output_s > 0:
                        answer.update(self._payload_output(s, min(output_s, 60.0)))
                return answer
            except Exception as e:
                last_err = str(e)
        return {"ok": False, "code": "E_LOADER_UNREACHABLE", "hint": f"Tried ports {ports}: {last_err}"}

    @staticmethod
    def _payload_output(s: socket.socket, seconds: float) -> Dict[str, Any]:
        """Never raises: the payload was sent already, and another try would start it twice."""
        out, ended, end = b"", False, time.monotonic() + seconds
        try:
            s.shutdown(socket.SHUT_WR)
            while len(out) < 256 * 1024 and time.monotonic() < end:
                s.settimeout(max(0.05, end - time.monotonic()))
                chunk = s.recv(65536)
                if not chunk:
                    ended = True
                    break
                out += chunk
        except OSError:
            pass
        return {"output": out.decode("utf-8", errors="replace"), "payload_ended": ended}

    def dump_eboot(self, pid: Optional[int] = None, out_path: Optional[Path] = None) -> Path:
        CACHE_DIR.mkdir(parents=True, exist_ok=True)
        dest = out_path or (CACHE_DIR / f"eboot_{pid or 'active'}.bin")
        part = dest.with_name(dest.name + ".part")
        cmd = f"DUMP_EBOOT {pid}" if pid else "DUMP_EBOOT"
        # Streamed to disk: an image can be hundreds of MB, and a short transfer is an error
        with socket.create_connection((self.host, self.bin_port), timeout=max(self.timeout, 60)) as sock:
            self._bin_login(sock)
            sock.sendall((cmd + "\n").encode("utf-8"))
            left = struct.unpack("<Q", self._recv_exact(sock, 8))[0]
            if left == 0:
                raise RuntimeError("dump_eboot failed: no eboot image (is a game running?)")
            with open(part, "wb") as fh:
                while left:
                    chunk = sock.recv(min(left, 1 << 20))
                    if not chunk:
                        raise ConnectionError(f"dump_eboot cut short, {left} bytes missing")
                    fh.write(chunk)
                    left -= len(chunk)
        part.replace(dest)
        return dest

    def upload_and_inject_sprx(self, local_sprx: Path, remote_path: str,
                               pid: Optional[int] = None, manual_map: Optional[bool] = None,
                               skip_nid_audit: bool = False) -> Dict[str, Any]:
        """manual_map: None = system loader, then the manual mapper; True = manual mapper; False = system loader only."""
        if not skip_nid_audit:
            audit = verify_sprx(local_sprx)
            if not audit["ok"]:
                return {
                    "ok": False,
                    "code": "E_NID_AUDIT_FAILED",
                    "data": audit,
                    "hint": "Blocked SPRX upload/injection: unresolved libc/C++ symbols found instead of Sony NIDs",
                }
        status, body = self.request_raw("PUT", "/fs", raw_body=local_sprx.read_bytes(), params={"path": remote_path})
        if status != 200:
            try:
                return json.loads(body.decode("utf-8"))
            except Exception:
                return {"ok": False, "code": f"E_UPLOAD_{status}", "data": {}, "hint": body.decode("utf-8", errors="replace")}
        payload: Dict[str, Any] = {"path": remote_path}
        if manual_map is not None:
            payload["manual_map"] = manual_map
        if pid is not None:
            payload["pid"] = pid
        return self.request_json("POST", "/sprx/inject", body=payload)
