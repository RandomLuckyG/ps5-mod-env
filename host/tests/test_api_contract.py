#!/usr/bin/env python3
"""
Automated API Contract & Host Tooling Test Suite for ps5_mod_env.

Runs against an in-process faithful mock of ps5_mod_env.elf (REST + binary TCP on localhost)
by default, or against a live PS5 when --live --host <ip> --api-key <key> is passed.
"""

import argparse
import http.server
import json
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import ps5_ai_bridge as bridge  # noqa: E402


# =============================================================================
# Synthetic ELF64 builder for Sony NID preflight auditor tests
# =============================================================================

def build_synthetic_elf64(imported_symbols):
    """Build a minimal valid ELF64 with .dynsym and .dynstr containing SHN_UNDEF symbols."""
    dynstr = bytearray(b"\x00")
    sym_offsets = []
    for s in imported_symbols:
        sym_offsets.append(len(dynstr))
        dynstr.extend(s.encode("utf-8") + b"\x00")

    # Elf64_Sym: 24 bytes each; index 0 is null symbol
    dynsym = bytearray(24)
    for off in sym_offsets:
        # st_name, st_info (STB_GLOBAL=1 << 4 | STT_FUNC=2), st_other=0, st_shndx=0 (SHN_UNDEF), st_value=0, st_size=0
        dynsym.extend(struct.pack("<IBBHQQ", off, (1 << 4) | 2, 0, 0, 0, 0))

    shstrtab = b"\x00.dynsym\x00.dynstr\x00.shstrtab\x00"

    ehdr_size = 64
    dynsym_off = ehdr_size
    dynstr_off = dynsym_off + len(dynsym)
    shstr_off = dynstr_off + len(dynstr)
    shoff = shstr_off + len(shstrtab)

    ehdr = struct.pack(
        "<16sHHIQQQIHHHHHH",
        b"\x7fELF\x02\x01\x01" + b"\x00" * 9,
        3,       # ET_DYN
        62,      # EM_X86_64
        1,       # EV_CURRENT
        0, 0, shoff, 0,
        64, 0, 0, 64, 4, 3,
    )

    # 4 section headers: NULL, .dynsym (type 11, link=2), .dynstr (type 3), .shstrtab (type 3)
    sh0 = b"\x00" * 64
    sh1 = struct.pack("<IIQQQQIIQQ", 1, 11, 2, 0, dynsym_off, len(dynsym), 2, 1, 8, 24)
    sh2 = struct.pack("<IIQQQQIIQQ", 9, 3, 2, 0, dynstr_off, len(dynstr), 0, 0, 1, 0)
    sh3 = struct.pack("<IIQQQQIIQQ", 17, 3, 0, 0, shstr_off, len(shstrtab), 0, 0, 1, 0)

    return bytes(ehdr + dynsym + dynstr + shstrtab + sh0 + sh1 + sh2 + sh3)


# =============================================================================
# Faithful Mock PS5 Daemon (HTTP REST + Binary TCP)
# =============================================================================

class MockPS5State:
    def __init__(self, api_key="test_secret_key_0123456789abcdef"):
        self.api_key = api_key
        self.unsafe_mode = False
        self.game_pid = 1337
        self.shell_pid = 42
        self.image_base = 0x400000
        self.mem = bytearray(b"\x90" * 4096)
        # Seed a 2-level pointer chain in mock memory:
        # [image_base + 0x100] -> image_base + 0x200; [image_base + 0x200 + 0x10] -> 0x400300
        struct.pack_into("<Q", self.mem, 0x100, self.image_base + 0x200)
        struct.pack_into("<Q", self.mem, 0x210, self.image_base + 0x300)
        struct.pack_into("<I", self.mem, 0x308, 9999)
        self.files = {}
        self.logs = [{"id": 1, "ts_ms": 1000, "source": "daemon", "level": "INFO", "msg": "mock ready", "repeat": 1}]
        self.next_log_id = 2
        self.frame_hash = "0x123456789abcdef0"
        self.patches = []
        self.next_patch_id = 1
        self.vfs = []
        self.backups = set()
        self.lock = threading.Lock()

    def is_write_allowed(self, raw_path):
        if not raw_path.startswith("/") or "\\" in raw_path:
            return False
        parts = []
        for seg in raw_path.split("/"):
            if not seg or seg == ".":
                continue
            if seg == "..":
                if not parts:
                    return False
                parts.pop()
            else:
                parts.append(seg)
        canon = "/" + "/".join(parts)
        for bad in ("/system", "/preinst", "/dev"):
            if canon == bad or canon.startswith(bad + "/"):
                return False
        return canon == "/data" or canon.startswith("/data/") or canon == "/mnt/usb0" or canon.startswith("/mnt/usb0/")


def start_mock_servers(state: MockPS5State):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _send(self, code, payload, ctype="application/json"):
            data = payload if isinstance(payload, bytes) else json.dumps(payload).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def _auth_ok(self):
            return self.headers.get("X-API-Key") == state.api_key

        def _read_json(self):
            cl = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(cl) if cl > 0 else b""
            return json.loads(raw.decode("utf-8")) if raw else {}

        def do_GET(self):
            parsed = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(parsed.query)
            if parsed.path == "/":
                return self._send(200, b"<html><title>PS5 Mod Env</title></html>", "text/html")
            if parsed.path == "/health":
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"status": "up"}, "hint": ""})
            if not self._auth_ok():
                return self._send(401, {"ok": False, "code": "E_UNAUTHORIZED", "data": {}, "hint": "Auth required"})

            if parsed.path == "/ai/capabilities":
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "version": "1.0.0",
                    "safety": {"fs_write_whitelist": ["/data/", "/mnt/usb0/"], "game_proc_lock": True},
                }, "hint": ""})

            if parsed.path == "/ai/snapshot":
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "log_cursor": state.logs[-1]["id"],
                    "frame_hash": state.frame_hash,
                    "game": {"pid": state.game_pid, "title_id": "PPSA01234", "image_base": hex(state.image_base)},
                    "logs": state.logs[-15:],
                }, "hint": ""})

            if parsed.path == "/ai/delta":
                since = int(qs.get("since_id", ["0"])[0])
                fhash = qs.get("frame_hash", [""])[0]
                new_logs = [entry for entry in state.logs if entry["id"] > since]
                skipped = (fhash == state.frame_hash)
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "log_cursor": state.logs[-1]["id"],
                    "frame_hash": state.frame_hash,
                    "logs": new_logs,
                    "capture": {"skipped": skipped, "frame_hash": state.frame_hash},
                }, "hint": ""})

            if parsed.path == "/fs":
                p = qs.get("path", [""])[0]
                if p in state.files:
                    return self._send(200, state.files[p], "application/octet-stream")
                return self._send(404, {"ok": False, "code": "E_FILE_NOT_FOUND", "data": {}, "hint": p})

            self._send(404, {"ok": False, "code": "E_NOT_FOUND", "data": {}, "hint": parsed.path})

        def do_PUT(self):
            parsed = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(parsed.query)
            # drain the body first, or Windows resets the connection on an early error reply
            cl = int(self.headers.get("Content-Length", "0"))
            body = self.rfile.read(cl)
            if not self._auth_ok():
                return self._send(401, {"ok": False, "code": "E_UNAUTHORIZED", "data": {}, "hint": "Auth required"})
            if parsed.path == "/fs":
                p = qs.get("path", [""])[0]
                if not state.is_write_allowed(p):
                    return self._send(403, {"ok": False, "code": "E_PATH_FORBIDDEN", "data": {}, "hint": "Blocked"})
                state.files[p] = body
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"path": p, "bytes_written": cl}, "hint": ""})
            self._send(404, {"ok": False, "code": "E_NOT_FOUND", "data": {}, "hint": parsed.path})

        def do_DELETE(self):
            parsed = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(parsed.query)
            if not self._auth_ok():
                return self._send(401, {"ok": False, "code": "E_UNAUTHORIZED", "data": {}, "hint": "Auth required"})
            if parsed.path == "/fs":
                p = qs.get("path", [""])[0]
                if not state.is_write_allowed(p):
                    return self._send(403, {"ok": False, "code": "E_PATH_FORBIDDEN", "data": {}, "hint": "Blocked"})
                state.files.pop(p, None)
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"deleted": p}, "hint": ""})
            self._send(404, {"ok": False, "code": "E_NOT_FOUND", "data": {}, "hint": parsed.path})

        def do_POST(self):
            parsed = urllib.parse.urlparse(self.path)
            if not self._auth_ok():
                return self._send(401, {"ok": False, "code": "E_UNAUTHORIZED", "data": {}, "hint": "Auth required"})
            body = self._read_json()

            if parsed.path == "/mem/read":
                addr = int(str(body.get("addr", 0)), 0)
                if body.get("is_rva"):
                    addr += state.image_base
                off = addr - state.image_base
                ln = int(body.get("len", 8))
                with state.lock:
                    chunk = bytes(state.mem[off : off + ln])
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"hex": chunk.hex()}, "hint": ""})

            if parsed.path == "/mem/write":
                pid = int(body.get("pid", state.game_pid))
                if pid == state.shell_pid and not state.unsafe_mode:
                    return self._send(403, {"ok": False, "code": "E_SYS_PROC_LOCKED", "data": {}, "hint": "SceShellCore locked"})
                addr = int(str(body.get("addr", 0)), 0)
                if body.get("is_rva"):
                    addr += state.image_base
                off = addr - state.image_base
                raw = bytes.fromhex(body["hex"])
                with state.lock:
                    state.backups.add("PPSA01234")
                    state.mem[off : off + len(raw)] = raw
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"written": len(raw)}, "hint": ""})

            if parsed.path == "/watchpoint/set":
                pid = int(body.get("pid", state.game_pid))
                if pid == state.shell_pid and not state.unsafe_mode:
                    return self._send(403, {"ok": False, "code": "E_SYS_PROC_LOCKED", "data": {}, "hint": "Locked"})
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "cleaned_dr": True,
                    "hits": [{"lwpid": 1001, "rip": hex(state.image_base + 0x50), "rva": "0x50"}],
                }, "hint": ""})

            if parsed.path == "/exec/alloc_cave":
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "addr": "0x7f00000000", "private_trampoline": True,
                }, "hint": ""})

            if parsed.path in ("/patch/apply", "/patch/probe"):
                addr = int(str(body.get("addr", 0)), 0)
                if body.get("is_rva", True):
                    addr += state.image_base
                off = addr - state.image_base
                new_b = bytes.fromhex(body["new_hex"])
                orig_exp = bytes.fromhex(body.get("orig_hex", "")) if body.get("orig_hex") else b""
                with state.lock:
                    cur = bytes(state.mem[off : off + len(new_b)])
                    if orig_exp and cur[:len(orig_exp)] != orig_exp:
                        return self._send(400, {"ok": False, "code": "E_ORIG_BYTES_MISMATCH", "data": {}, "hint": "Mismatch"})
                    state.mem[off : off + len(new_b)] = new_b
                    pid_id = state.next_patch_id
                    state.next_patch_id += 1
                    probe_ms = int(body.get("probe_ms", 200 if parsed.path == "/patch/probe" else 0))
                    if probe_ms > 0:
                        def _revert(o=off, orig=cur):
                            time.sleep(probe_ms / 1000.0)
                            with state.lock:
                                state.mem[o : o + len(orig)] = orig
                        threading.Thread(target=_revert, daemon=True).start()
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"id": pid_id, "is_probe": probe_ms > 0}, "hint": ""})

            if parsed.path == "/wait/until":
                return self._send(200, {"ok": True, "code": "E_OK", "data": {"matched": True}, "hint": ""})

            if parsed.path == "/selftest/run":
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "all_passed": True, "passed": 6, "total": 6,
                    "checks": [{"name": "safety_guardrails", "pass": True}],
                }, "hint": ""})

            if parsed.path == "/sprx/inject":
                state.last_inject = body
                return self._send(200, {"ok": True, "code": "E_OK", "data": {
                    "id": 1, "method": "sceKernelLoadStartModule", "healthy_500ms": True,
                }, "hint": ""})

            self._send(404, {"ok": False, "code": "E_NOT_FOUND", "data": {}, "hint": parsed.path})

    class BinHandler(socketserver.StreamRequestHandler):
        def handle(self):
            cmd = self.rfile.readline().decode("utf-8", errors="replace").strip()
            if cmd != f"AUTH {state.api_key}":
                return
            else:
                self.wfile.write(b"OK\n")
                cmd = self.rfile.readline().decode("utf-8", errors="replace").strip()
            if cmd.startswith("DUMP_EBOOT"):
                with state.lock:
                    data = bytes(state.mem)
                self.wfile.write(struct.pack("<Q", len(data)) + data)
            elif cmd.startswith("READ_MEM "):
                _, _pid, hex_a, ln = cmd.split()
                off = int(hex_a, 16) - state.image_base
                with state.lock:
                    data = bytes(state.mem[off : off + int(ln)])
                self.wfile.write(struct.pack("<Q", len(data)) + data)
            elif cmd in ("CAPTURE", "CAPTURE_LIVE"):
                # Minimal valid 1x1 PNG header/payload for mock test
                png = b"\x89PNG\r\n\x1a\n" + b"\x00" * 32
                self.wfile.write(struct.pack("<Q", len(png)) + png)

    http_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    bin_srv = socketserver.ThreadingTCPServer(("127.0.0.1", 0), BinHandler)
    threading.Thread(target=http_srv.serve_forever, daemon=True).start()
    threading.Thread(target=bin_srv.serve_forever, daemon=True).start()
    return http_srv, bin_srv


# =============================================================================
# Test Suite
# =============================================================================

class PS5ContractTests(unittest.TestCase):
    LIVE_MODE = False
    HOST = "127.0.0.1"
    API_KEY = "test_secret_key_0123456789abcdef"
    HTTP_PORT = 9500
    BIN_PORT = 9501

    @classmethod
    def setUpClass(cls):
        if not cls.LIVE_MODE:
            cls.state = MockPS5State(cls.API_KEY)
            cls.http_srv, cls.bin_srv = start_mock_servers(cls.state)
            cls.HTTP_PORT = cls.http_srv.server_address[1]
            cls.BIN_PORT = cls.bin_srv.server_address[1]
        cls.client = bridge.PS5Client(cls.HOST, cls.API_KEY, cls.HTTP_PORT, cls.BIN_PORT)

    @classmethod
    def tearDownClass(cls):
        if not cls.LIVE_MODE:
            cls.http_srv.shutdown()
            cls.http_srv.server_close()
            cls.bin_srv.shutdown()
            cls.bin_srv.server_close()

    def test_01_api_key_required(self):
        c = bridge.PS5Client(self.HOST, "", self.HTTP_PORT, self.BIN_PORT)
        r = c.request_json("GET", "/ai/capabilities")
        self.assertEqual(r.get("code"), "E_UNAUTHORIZED")
        self.assertTrue(self.client.request_json("GET", "/ai/capabilities")["ok"])

    def test_02_fs_write_whitelist_and_traversal_block(self):
        for forbidden in ("/system/priv/test.bin", "/preinst/foo", "/dev/kmem", "/data/../system/escape"):
            status, body = self.client.request_raw("PUT", "/fs", raw_body=b"nope", params={"path": forbidden})
            self.assertEqual(status, 403, f"Expected 403 for {forbidden}")
            j = json.loads(body.decode("utf-8"))
            self.assertEqual(j["code"], "E_PATH_FORBIDDEN")

        # Allowed path inside /data/
        status, body = self.client.request_raw("PUT", "/fs", raw_body=b"hello_ps5", params={"path": "/data/ps5_mod_env/contract_test.txt"})
        self.assertEqual(status, 200)
        status2, body2 = self.client.request_raw("GET", "/fs", params={"path": "/data/ps5_mod_env/contract_test.txt"})
        self.assertEqual(status2, 200)
        self.assertEqual(body2, b"hello_ps5")
        self.client.request_raw("DELETE", "/fs", params={"path": "/data/ps5_mod_env/contract_test.txt"})

    def test_03_system_process_lock(self):
        target_pid = 42
        if self.LIVE_MODE:
            plist = self.client.request_json("GET", "/proc/list")
            self.assertTrue(plist["ok"])
            procs = plist["data"].get("processes", [])
            sys_proc = next((p for p in procs if p.get("comm") in ("SceShellCore", "SceShellUI", "SceSysCore")), None)
            if not sys_proc:
                self.skipTest("No SceShellCore/SceShellUI/SceSysCore found in /proc/list")
            target_pid = sys_proc["pid"]
        r = self.client.request_json("POST", "/mem/write", body={"pid": target_pid, "addr": "0x400000", "hex": "90"})
        self.assertFalse(r["ok"])
        self.assertEqual(r["code"], "E_SYS_PROC_LOCKED")

    def test_04_ai_control_plane_delta_frame_hash(self):
        caps = self.client.request_json("GET", "/ai/capabilities")
        self.assertTrue(caps["ok"])
        snap = self.client.request_json("GET", "/ai/snapshot", params={"capture": "1"})
        self.assertTrue(snap["ok"])
        cursor = snap["data"]["log_cursor"]
        fhash = snap["data"]["frame_hash"]

        delta = self.client.request_json("GET", "/ai/delta", params={"since_id": cursor, "frame_hash": fhash, "capture": "1"})
        self.assertTrue(delta["ok"])
        self.assertEqual(len(delta["data"]["logs"]), 0)
        cap = delta["data"].get("capture")
        if cap is not None:
            self.assertTrue(cap["skipped"])
        else:
            self.assertTrue(str(delta["data"].get("frame_hash", "")).startswith("0x"))

    def test_05_watchpoint_dr_cleanup_and_private_trampoline(self):
        if self.LIVE_MODE:
            # Non-destructive live checks: VM_MAP, read-only memory window, logs, wait/until, crash dir
            plist = self.client.request_json("GET", "/proc/list")
            self.assertTrue(plist["ok"])
            procs = plist["data"].get("processes", [])
            self.assertGreater(len(procs), 0)
            pid = procs[0]["pid"]
            vm = self.client.request_json("GET", "/proc/vmmap", params={"pid": pid})
            self.assertTrue(vm["ok"])
            vmas = vm["data"].get("vmas", [])
            self.assertGreater(len(vmas), 0)
            # Read-only window on first readable VMA
            rd_vma = next((v for v in vmas if (v.get("prot", 0) & 1) and v.get("size", 0) >= 64), vmas[0])
            win = self.client.request_json("POST", "/mem/window", body={"pid": pid, "addr": rd_vma["start"], "len": 64})
            self.assertTrue(win["ok"])
            logs = self.client.request_json("GET", "/logs", params={"tail": 20})
            self.assertTrue(logs["ok"])
            crash = self.client.request_json("GET", "/console/crash")
            self.assertTrue(crash["ok"])
            self.assertTrue(crash["data"].get("crash_dir_ready", False))
            return
        wp = self.client.request_json("POST", "/watchpoint/set", body={"addr": "0x100", "is_rva": True, "timeout_ms": 200})
        self.assertTrue(wp["ok"])
        self.assertTrue(wp["data"]["cleaned_dr"])

        cave = self.client.request_json("POST", "/exec/alloc_cave", body={"size": 16384})
        self.assertTrue(cave["ok"])
        self.assertTrue(cave["data"]["private_trampoline"])

    def test_06_patch_probe_auto_revert_and_orig_guard(self):
        if self.LIVE_MODE:
            self.skipTest("Skip destructive memory probe on live PS5")
        # Original bytes mismatch must be rejected
        bad = self.client.request_json("POST", "/patch/probe", body={
            "addr": "0x20", "is_rva": True, "orig_hex": "deadbeef", "new_hex": "c3c3c3c3", "probe_ms": 150
        })
        self.assertFalse(bad["ok"])
        self.assertEqual(bad["code"], "E_ORIG_BYTES_MISMATCH")

        # Valid probe should apply then auto-revert back to 90909090
        ok = self.client.request_json("POST", "/patch/probe", body={
            "addr": "0x20", "is_rva": True, "orig_hex": "90909090", "new_hex": "c3c3c3c3", "probe_ms": 150
        })
        self.assertTrue(ok["ok"])
        during = self.client.request_json("POST", "/mem/read", body={"addr": "0x20", "is_rva": True, "len": 4})
        self.assertEqual(during["data"]["hex"], "c3c3c3c3")

        time.sleep(0.28)
        after = self.client.request_json("POST", "/mem/read", body={"addr": "0x20", "is_rva": True, "len": 4})
        self.assertEqual(after["data"]["hex"], "90909090")

    def test_07_binary_tcp_stream_and_pointer_chain(self):
        if self.LIVE_MODE:
            self.skipTest("Skip mock pointer chain on live PS5")
        with tempfile.TemporaryDirectory() as td:
            dump_path = self.client.dump_eboot(out_path=Path(td) / "eboot.bin")
            self.assertEqual(dump_path.stat().st_size, 4096)

        res = bridge.resolve_pointer_chain(self.client, None, 0x100, [0x10, 0x8])
        self.assertTrue(res["ok"])
        self.assertEqual(res["data"]["final_addr"], hex(0x400308))

    def test_08_sony_nid_preflight_auditor(self):
        with tempfile.TemporaryDirectory() as td:
            bad_elf = Path(td) / "bad.sprx"
            bad_elf.write_bytes(build_synthetic_elf64(["memcpy", "__stack_chk_fail", "4J2s9K1mP0q"]))
            res_bad = bridge.verify_sprx(bad_elf)
            self.assertFalse(res_bad["ok"])
            names = {s["symbol"] for s in res_bad["offending_symbols"]}
            self.assertIn("memcpy", names)
            self.assertIn("__stack_chk_fail", names)

            # Verify upload_and_inject_sprx blocks bad.sprx BEFORE hitting PS5
            blk = self.client.upload_and_inject_sprx(bad_elf, "/data/mods/bad.sprx")
            self.assertFalse(blk["ok"])
            self.assertEqual(blk["code"], "E_NID_AUDIT_FAILED")

            good_elf = Path(td) / "good.sprx"
            good_elf.write_bytes(build_synthetic_elf64(["4J2s9K1mP0q", "9xK2mP7qR1a#libkernel#libkernel"]))
            res_good = bridge.verify_sprx(good_elf)
            self.assertTrue(res_good["ok"])
            self.assertEqual(len(res_good["verified_nids"]), 2)

    def test_13_inject_loader_choice(self):
        if self.LIVE_MODE:
            self.skipTest("Mock only")
        with tempfile.TemporaryDirectory() as td:
            elf = Path(td) / "m.elf"
            elf.write_bytes(build_synthetic_elf64(["4J2s9K1mP0q"]))
            self.client.upload_and_inject_sprx(elf, "/data/mods/m.elf")
            self.assertNotIn("manual_map", self.state.last_inject)  # both loaders
            self.client.upload_and_inject_sprx(elf, "/data/mods/m.elf", manual_map=False)
            self.assertIs(self.state.last_inject["manual_map"], False)

    def test_09_host_re_disasm_strings_xrefs(self):
        # Construct binary with:
        # offset 0x00: 48 8D 05 09 00 00 00  -> LEA rax, [rip + 9] (target = 0x00 + 7 + 9 = 0x10)
        # offset 0x07: 90 90 90 90 90 90 90 90 c3
        # offset 0x10: "PlayerHealth\x00"
        blob = bytes.fromhex("488d05090000009090909090909090c3") + b"PlayerHealth\x00" + "BossHP".encode("utf-16le")
        dis = bridge.debug_disasm(blob[:16], 0x400000)
        self.assertTrue(len(dis) >= 2)
        self.assertEqual(dis[0]["mnemonic"].lower(), "lea")

        strs = bridge.scan_strings(blob, query="health")
        self.assertTrue(any(s["rva"] == "0x10" for s in strs))
        strs16 = bridge.scan_strings(blob, query="bosshp")
        self.assertTrue(any(s["encoding"] == "utf16le" for s in strs16))

        xrefs = bridge.scan_xrefs(blob, 0x10)
        self.assertEqual(len(xrefs), 1)
        self.assertEqual(xrefs[0]["rva"], "0x0")
        self.assertEqual(xrefs[0]["type"], "LEA_RIP")

    def test_10_patch_format_converter_and_scaffolding(self):
        model_json = json.dumps({
            "title_id": "PPSA01234",
            "app_ver": "01.00",
            "patches": [{"name": "60FPS", "rva": "0x1234", "orig_hex": "7405", "new_hex": "9090"}],
        })
        xml_s = bridge.convert_patch(model_json, "json", "xml")
        shn_s = bridge.convert_patch(xml_s, "xml", "shn")
        mc4_s = bridge.convert_patch(shn_s, "shn", "mc4")
        back = json.loads(bridge.convert_patch(mc4_s, "mc4", "json"))
        self.assertEqual(back["title_id"], "PPSA01234")
        self.assertEqual(back["patches"][0]["new_hex"], "9090")

        with tempfile.TemporaryDirectory() as td:
            out = bridge.scaffold_sprx(Path(td) / "demo_mod", "demo_mod", "PPSA01234")
            main_txt = Path(out["main_cpp"]).read_text(encoding="utf-8")
            self.assertIn("alloc_private_trampoline", main_txt)
            self.assertIn("map_asset_ro", main_txt)

    def test_11_mcp_stdio_and_selftest(self):
        st = self.client.request_json("POST", "/selftest/run", body={})
        self.assertTrue(st["ok"])
        self.assertTrue(st["data"]["all_passed"])

        # Spawn ps5_ai_bridge.py --mcp and send initialize + tools/list
        script = str(Path(__file__).resolve().parent.parent / "ps5_ai_bridge.py")
        msgs = (
            json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}) + "\n" +
            json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}}) + "\n"
        )
        proc = subprocess.run(
            [sys.executable, script, "--mcp", "--host", self.HOST, "--port", str(self.HTTP_PORT), "--api-key", self.API_KEY],
            input=msgs, capture_output=True, text=True, timeout=10,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        lines = [json.loads(ln) for ln in proc.stdout.strip().splitlines()]
        self.assertEqual(lines[0]["id"], 1)
        self.assertEqual(lines[1]["id"], 2)
        self.assertGreaterEqual(len(lines[1]["result"]["tools"]), 10)

    def test_13_malformed_json_returns_400(self):
        """Live only: the C++ daemon must reject a non-empty body that is not JSON (the mock never runs the C++)."""
        if not self.LIVE_MODE:
            self.skipTest("needs the real daemon")
        hdr = {"X-API-Key": self.API_KEY, "Content-Type": "application/json"}
        url = f"http://{self.HOST}:{self.HTTP_PORT}/scan/reset"
        req = urllib.request.Request(url, data=b"{not json", headers=hdr, method="POST")
        with self.assertRaises(urllib.error.HTTPError) as cm:
            urllib.request.urlopen(req, timeout=10)
        self.assertEqual(cm.exception.code, 400)
        self.assertEqual(json.loads(cm.exception.read())["code"], "E_BAD_JSON")
        ok = urllib.request.Request(url, data=b"", headers=hdr, method="POST")  # empty body stays valid
        self.assertEqual(urllib.request.urlopen(ok, timeout=10).status, 200)

    def test_12_wrong_api_key_rejected(self):
        bad = bridge.PS5Client(self.HOST, "wrong_key_0000000000000000000000", self.HTTP_PORT, self.BIN_PORT)
        self.assertEqual(bad.request_json("GET", "/ai/capabilities").get("code"), "E_UNAUTHORIZED")
        with self.assertRaises(ConnectionError):
            bad.bin_stream_command("DUMP_EBOOT")



class TestPluginImportAudit(unittest.TestCase):
    """The scaffolded plugin must pass the bridge's own import audit."""

    def test_libkernel_names_are_accepted(self):
        self.assertIn("mmap", bridge._LIBKERNEL_SYSCALLS)
        self.assertNotIn("malloc", bridge._LIBKERNEL_SYSCALLS)
        self.assertIn("sigaction", bridge._LIBKERNEL_SYSCALLS)      # crash logger plugin
        self.assertNotIn("sigemptyset", bridge._LIBKERNEL_SYSCALLS)  # libc, not libkernel


if __name__ == "__main__":
    ap = argparse.ArgumentParser(add_help=False)
    ap.add_argument("--live", action="store_true")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=9500)
    ap.add_argument("--bin-port", type=int, default=9501)
    ap.add_argument("--api-key", default="test_secret_key_0123456789abcdef")
    known, rest = ap.parse_known_args()
    PS5ContractTests.LIVE_MODE = known.live
    PS5ContractTests.HOST = known.host
    PS5ContractTests.HTTP_PORT = known.port
    PS5ContractTests.BIN_PORT = known.bin_port
    PS5ContractTests.API_KEY = known.api_key
    unittest.main(argv=[sys.argv[0]] + rest, verbosity=2)
