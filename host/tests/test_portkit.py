"""Folder check before a port, folder copy over FTP (against a small FTP server) and the memory measurement."""
import os
import socket
import struct
import sys
import tempfile
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import portkit  # noqa: E402


def elf(machine, etype=2, flags=0, big=False):
    e = ">" if big else "<"
    return (b"\x7fELF" + bytes((2, 2 if big else 1, 1)) + bytes(9) + struct.pack(e + "HHIQQQ", etype, machine, 1, 0, 0, 0)[:20]
            + struct.pack(e + "I", flags) + bytes(64)) if machine == 8 else \
        b"\x7fELF" + bytes((2, 2 if big else 1, 1)) + bytes(9) + struct.pack(e + "HHIQQQI", etype, machine, 1, 0, 0, 0, flags) + bytes(64)


def pe(dlls, machine=0x8664):
    """A PE file with one section that holds only the import table."""
    table, names = b"", b""
    at = 0x1000 + 20 * (len(dlls) + 1)
    for d in dlls:
        table += struct.pack("<IIIII", 0, 0, 0, at + len(names), 0)
        names += d.encode() + b"\0"
    body = table + bytes(20) + names
    dirs = [(0, 0)] * 16
    dirs[1] = (0x1000, len(table) + 20)
    opt = struct.pack("<H", 0x20B) + bytes(110) + b"".join(struct.pack("<II", *d) for d in dirs)
    head = b"MZ" + bytes(58) + struct.pack("<I", 64) + b"PE\0\0" + struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, len(opt), 0) + opt
    sec = b".rdata\0\0" + struct.pack("<IIII", len(body), 0x1000, len(body), 0x400) + bytes(16)
    return (head + sec).ljust(0x400, b"\0") + body


class Check(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)

    def put(self, name, data):
        p = self.dir / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)

    def test_consoles(self):
        for head, route in ((b"XEX2", "xbox360"), (b"\x4f\x15\x3d\x1d", "ps4"), (b"\x54\x14\xf5\xee", "ps5"), (b"SCE\0\0\0\0\x02", "ps3"),
                            (b"SCE\0\x03\0\0\0", "arm"), (b"PS-X EXE", "ps1"), (elf(8, flags=0x20924001), "ps2"), (elf(8, 0xFFA0), "psp"),
                            (elf(21, big=True), "ps3"), (elf(62), "linux-x64"), (elf(183), "arm"), (b"\x7fCNT", "ps4"), (b"CON ", "xbox360")):
            what, got = portkit.program_kind(head.ljust(portkit.HEAD, b"\0"))
            self.assertEqual(got, route, what)
            self.assertIn(route, portkit.ROUTES)
        self.assertEqual(portkit.program_kind(elf(62, etype=1)), ("", ""))
        packed = bytearray(elf(8).ljust(portkit.HEAD, b"\0"))             # packed homebrew: no flags, starts in the 32 MB
        packed[24:28], packed[36:40] = (0x1D0001C).to_bytes(4, "little"), bytes(4)
        self.assertEqual(portkit.program_kind(bytes(packed))[1], "ps2")
        packed[36:40] = (0x50001007).to_bytes(4, "little")                 # a Linux program
        self.assertEqual(portkit.program_kind(bytes(packed))[1], "")
        self.assertEqual(portkit.program_kind(b"\x7fPKG\x80\0\0\x01".ljust(portkit.HEAD, b"\0"))[1], "ps3")
        self.assertEqual(portkit.program_kind(b"hello"), ("", ""))

    def test_discs(self):
        def iso(start, system=b"PLAYSTATION", text=b"", size=0x20000):
            d = bytearray(size)
            d[start + 1:start + 6], d[start + 8:start + 8 + len(system)] = b"CD001", system
            d[0x12000:0x12000 + len(text)] = text
            return bytes(d)
        for data, route in ((iso(0x8000, text=b"BOOT2 = cdrom0:\\SLUS_000.00;1"), "ps2"), (iso(0x9318, text=b"BOOT = cdrom:\\SLUS_000.00;1"), "ps1"),
                            (iso(0x8000, b"PSP GAME   "), "psp"), (bytes(0x10000) + b"MICROSOFT*XBOX*MEDIA", "xbox360"), (iso(0x8000, b"WINDOWS"), ""),
                            (iso(0x9318, b"HOMEBREW").replace(bytes(40), b"Licensed  by          Sony Computer Ente", 1), "ps1")):
            self.put("a.iso", data)
            self.assertEqual(portkit.disc_kind(self.dir / "a.iso")[1], route)

    def test_pc_game(self):
        self.put("Game.exe", pe(["KERNEL32.dll", "d3d11.dll", "XINPUT1_4.dll", "steam_api64.dll"]))
        self.put("UnityPlayer.dll", pe(["OPENGL32.dll"]))
        self.put("EasyAntiCheat/a.txt", b"x")
        self.put("a/b/c/d/e/f/g/h/i/deep.txt", b"x")
        r = bridge.handle_mcp_call(None, "ps5_port_check", {"path": str(self.dir)})["data"]
        self.assertEqual([p["file"] for p in r["programs"]], ["Game.exe"])
        self.assertEqual(r["programs"][0]["needs"], ["Direct3D 11", "Steam", "Windows controller input"])
        self.assertEqual((list(r["ways"]), r["engines"], r["anti_cheat_or_drm"], r["library_count"]), (["pc-x64"], ["Unity"], ["Easy Anti-Cheat"], 1))
        self.assertIn("OpenGL", r["needs"])
        self.assertEqual(sum(v["count"] for v in r["problems"].values()), 1)

    def test_source_and_damaged(self):
        for i in range(3):
            self.put(f"src/{i}.cpp", b"#include <windows.h>\n#include <SDL2/SDL.h>\nvoid* p = mmap(0, 1, PROT_EXEC, 0, 0, 0);\n")
        self.put("old.exe", b"MZ" + bytes(600))
        r = portkit.port_check(self.dir)
        self.assertEqual(list(r["ways"]), ["source"])
        self.assertTrue({"Windows API", "SDL"} <= set(r["needs"]))
        self.assertTrue(any("JIT" in n for n in r["needs"]))
        self.assertIn("note", r["programs"][0])


class FtpServer:
    """Just enough FTP, with the LIST format of the daemon."""

    def __init__(self, root):
        self.root, self.stored = Path(root), []
        self.sock = socket.create_server(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        say = lambda t: c.sendall((t + "\r\n").encode())  # noqa: E731
        cwd, data = "/", None
        say("220 hi")
        with c, c.makefile("r", encoding="utf-8", newline="\r\n") as lines:
            for line in lines:
                cmd, _, arg = line.strip().partition(" ")
                full = arg if arg.startswith("/") else cwd.rstrip("/") + "/" + arg
                real = self.root / full.lstrip("/")
                if cmd == "CWD":
                    ok = real.is_dir()
                    cwd = full if ok else cwd
                    say("250 ok" if ok else "550 no such folder")
                elif cmd in ("PASV", "EPSV"):
                    data = socket.create_server(("127.0.0.1", 0))
                    p = data.getsockname()[1]
                    say(f"227 ok (127,0,0,1,{p >> 8},{p & 255})" if cmd == "PASV" else f"229 ok (|||{p}|)")
                elif cmd in ("LIST", "RETR", "STOR"):
                    if cmd == "STOR" and not real.parent.is_dir():
                        say("553 no folder")
                        continue
                    say("150 go")
                    d, _ = data.accept()
                    if cmd == "LIST":
                        for p in (self.root / cwd.lstrip("/")).iterdir():
                            d.sendall(f"{'d' if p.is_dir() else '-'}rwxr-xr-x 1 root wheel {p.stat().st_size:12d} Jan 01 00:00 {p.name}\r\n".encode())
                    elif cmd == "RETR":
                        d.sendall(real.read_bytes())
                    else:
                        got = b""
                        while chunk := d.recv(65536):
                            got += chunk
                        real.write_bytes(got)
                        self.stored.append(full)
                    d.close()
                    data.close()
                    say("226 done")
                elif cmd == "MKD":
                    if real.exists() or not real.parent.is_dir():
                        say("550 no")
                    else:
                        real.mkdir()
                        say("257 made")
                elif cmd == "SIZE":
                    say(f"213 {real.stat().st_size}")
                elif cmd == "QUIT":
                    say("221 bye")
                    return
                else:
                    say("331 pass" if cmd == "USER" else "230 ok" if cmd == "PASS" else "200 ok")


class Sync(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.con, self.pc = self.dir / "console", self.dir / "pc"
        (self.con / "data").mkdir(parents=True)
        (self.pc / "sub dir").mkdir(parents=True)
        (self.pc / "a.bin").write_bytes(b"12345")
        (self.pc / "sub dir" / "b b.txt").write_bytes(b"hello")
        self.srv = FtpServer(self.con)
        self.addCleanup(self.srv.sock.close)

    def sync(self, direction="put", remote="/data/game", local=None, **kw):
        return portkit.sync_folder(lambda: bridge.ftp_connect("127.0.0.1", "0", self.srv.port), direction, local or self.pc, remote, self.dir / "state", **kw)

    def test_only_changes(self):
        self.assertEqual(self.sync(dry_run=True)["data"]["files_to_copy"], 2)
        self.assertEqual(self.srv.stored, [])
        r = self.sync()
        self.assertEqual((r["code"], r["data"]["copied"], r["data"]["more"]), ("E_OK", 2, False))
        self.assertEqual((self.con / "data/game/sub dir/b b.txt").read_bytes(), b"hello")
        self.assertEqual(self.sync()["data"]["copied"], 0)
        p = self.pc / "a.bin"
        p.write_bytes(b"54321")                          # same size, newer
        os.utime(p, ns=(1, p.stat().st_mtime_ns + 10**9))
        self.assertEqual(self.sync()["data"]["first_files"], ["a.bin"])
        self.assertEqual((self.con / "data/game/a.bin").read_bytes(), b"54321")

    def test_back_to_the_pc(self):
        self.sync()
        r = self.sync("get", local=self.dir / "copy")
        self.assertEqual(r["data"]["copied"], 2)
        self.assertEqual((self.dir / "copy/sub dir/b b.txt").read_bytes(), b"hello")
        self.assertEqual(self.sync("get", local=self.dir / "copy")["data"]["copied"], 0)

    def test_in_parts_and_forbidden(self):
        self.assertTrue(self.sync(max_s=-1)["data"]["more"])
        for bad in ("/system/x", "/data/../system", "/data", "/mnt/usb0/"):
            self.assertEqual(self.sync(remote=bad)["code"], "E_PATH_FORBIDDEN")
            self.assertEqual(self.sync("get", remote=bad)["code"], "E_PATH_FORBIDDEN")
        self.assertEqual(self.srv.stored, [])


class Perf(unittest.TestCase):
    class Con:
        def __init__(self, ends=99):
            self.n, self.ends = 0, ends

        def request_json(self, method, path):
            if path == "/console/status":
                self.n += 1
                run = self.n <= self.ends
                return {"ok": True, "data": {"running": run, "pid": 7 if run else -1, "last_run": {"reason": "crash"}}}
            return {"ok": True, "data": {"game_rss_bytes": (100 + self.n) << 20, "soc_temp_c": 50 + self.n, "cpu_temp_c": 40}}

    def test_ends_with_the_game(self):
        with tempfile.TemporaryDirectory() as d:
            r = portkit.perf_record(self.Con(3), 60, out_path=Path(d) / "x" / "p.csv", sleep=lambda s: None)["data"]
            self.assertEqual(len((Path(d) / "x" / "p.csv").read_text().splitlines()), 4)
        self.assertEqual((r["samples"], r["ended"], r["game_mib"]["first"], r["game_mib"]["highest"], r["soc_c_highest"]),
                         (3, "the game ended: crash", 101.0, 103.0, 53))
        self.assertEqual(portkit.perf_record(self.Con(0), 5)["code"], "E_NO_ACTIVE_GAME")


if __name__ == "__main__":
    unittest.main()
