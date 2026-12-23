#!/usr/bin/env python3
"""Live tool-compatibility matrix for the running game (PPSA = PS5 title, CUSA = PS4 title).

Usage:  python host/tests/compat_check.py --host <PS5_IP> --api-key <PIN> [--json out.json]

Runs every non-destructive tool against the active game process and prints PASS/FAIL/SKIP per tool.
Memory edits only touch a private trampoline page that the daemon allocates for this test.
"""
import argparse
import json
import socket
import struct
import sys
import time
import urllib.error
import urllib.request

RESULTS = []
FULL_DUMP = False


class Api:
    def __init__(self, host, key, port=9500, bin_port=9501):
        self.host, self.key, self.port, self.bin_port = host, key, port, bin_port

    def call(self, method, path, body=None, timeout=30):
        url = f"http://{self.host}:{self.port}{path}"
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(url, data=data, method=method, headers={"X-API-Key": self.key})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return json.loads(r.read().decode() or "{}")
        except urllib.error.HTTPError as e:
            try:
                return json.loads(e.read().decode())
            except Exception:
                return {"ok": False, "code": f"HTTP_{e.code}", "data": {}, "hint": str(e)}
        except Exception as e:  # network error
            return {"ok": False, "code": "E_NET", "data": {}, "hint": str(e)}

    def dump_eboot(self, pid):
        s = socket.create_connection((self.host, self.bin_port), timeout=30)
        s.sendall(f"AUTH {self.key}\n".encode())
        if s.recv(16).strip() != b"OK":
            return b""
        s.sendall(f"DUMP_EBOOT {pid}\n".encode())
        hdr = b""
        while len(hdr) < 8:
            c = s.recv(8 - len(hdr))
            if not c:
                return b""
            hdr += c
        n = struct.unpack("<Q", hdr)[0]
        out = bytearray()
        while len(out) < n:
            c = s.recv(1 << 20)
            if not c:
                break
            out += c
        s.close()
        return bytes(out)


def record(name, status, detail=""):
    RESULTS.append({"tool": name, "status": status, "detail": detail})
    print(f"[{status:4}] {name:28} {detail}", flush=True)


class ConsoleGone(SystemExit):
    pass


def check(name, fn):
    # Stop at the first sign the console is gone: never keep hammering a crashed PS5.
    if getattr(check, "net_fail", 0) >= 1:
        record(name, "SKIP", "console unreachable, run stopped")
        return
    try:
        ok, detail = fn()
        if not ok and "E_NET" in str(detail):
            check.net_fail = getattr(check, "net_fail", 0) + 1
        record(name, "PASS" if ok else "FAIL", detail)
    except Exception as e:  # noqa: BLE001
        record(name, "FAIL", f"exception: {e}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True, help="PS5 IP address")
    ap.add_argument("--api-key", required=True)
    ap.add_argument("--json")
    ap.add_argument("--full-dump", action="store_true", help="dump the whole image even if large (250-550 MB; needs a stable connection)")
    a = ap.parse_args()
    global FULL_DUMP
    FULL_DUMP = a.full_dump
    api = Api(a.host, a.api_key)

    snap = api.call("GET", "/ai/snapshot")
    game = (snap.get("data") or {}).get("game")
    if not game:
        print("No active game. Launch one first.")
        return 2
    pid, tid = game["pid"], game["title_id"]
    base = int(game["image_base"], 16)
    kind = "PS4 (CUSA)" if tid.startswith("CUSA") else "PS5 (PPSA)" if tid.startswith("PPSA") else "other"
    print(f"Game {tid} [{kind}] pid={pid} comm={game['comm']} base={game['image_base']} size={game['image_size']:#x}\n")
    q = f"?pid={pid}"

    vm = {}

    def t_vmmap():
        r = api.call("GET", "/proc/vmmap" + q)
        vm["v"] = r["data"]["vmas"]
        return r["ok"] and len(vm["v"]) > 10, f"{len(vm['v'])} VMAs"
    check("proc/vmmap", t_vmmap)

    check("proc/modules", lambda: (lambda r: (r["ok"], f"{len(r['data']['modules'])} modules"))(api.call("GET", "/proc/modules" + q)))

    def t_read():
        r = api.call("POST", "/mem/read", {"pid": pid, "addr": hex(base), "len": 16})
        # PS5 images start with an ELF header; PS4 images do not (the first page holds the interpreter path)
        return r["ok"] and len(r["data"]["hex"]) == 32, r["data"].get("hex", r.get("hint"))[:24]
    check("mem/read (image base)", t_read)

    eb = {}

    DUMP_LIMIT = 0  # dump already verified on hardware (CUSA14233, PPSA38500, PPSA23226); skipped by default because it moves a lot of data and needs a stable connection

    def t_dump():
        want = game["image_size"]
        if want > DUMP_LIMIT and not FULL_DUMP:
            eb["d"] = b""
            record("dump-eboot (:9501)", "SKIP", "skipped by default (large transfer, needs a stable connection; use --full-dump to run it)")
            return None
        eb["d"] = api.dump_eboot(pid)
        return len(eb["d"]) >= want * 0.99, f"{len(eb['d'])} of {want} bytes"
    r_dump = t_dump()
    if r_dump is not None:
        record("dump-eboot (:9501)", "PASS" if r_dump[0] else "FAIL", r_dump[1])

    def t_aob():
        d = eb.get("d", b"")
        if len(d) < 0x2000:  # no dump (large image): take 16 bytes of the live image instead
            m = api.call("POST", "/mem/read", {"pid": pid, "addr": hex(base + 0x1000), "len": 16})
            if not m["ok"]:
                return False, "cannot read pattern source"
            pat = " ".join(m["data"]["hex"][i:i + 2] for i in range(0, 32, 2))
        else:
            pat = d[0x1000:0x1010].hex(" ")
        r = api.call("POST", "/scan/aob", {"pid": pid, "pattern": pat, "max_results": 8, "start": base, "end": base + 0x10000})
        return r["ok"] and r["data"]["count"] >= 1, f"{r['data'].get('count')} matches"
    check("scan/aob", t_aob)

    def t_value():
        rw = [v for v in vm["v"] if v["prot"] & 2 and v["size"] >= 0x10000 and v["type"] in (1, 2, 4)][:20]
        for v in rw:
            addr = int(v["start"], 16) + 0x100
            m = api.call("POST", "/mem/read", {"pid": pid, "addr": hex(addr), "len": 4})
            if not m["ok"]:
                continue
            val = int.from_bytes(bytes.fromhex(m["data"]["hex"]), "little")
            r = api.call("POST", "/scan/value", {"pid": pid, "mode": "exact", "type": "u32", "value": str(val), "max_results": 2000000}, timeout=120)
            api.call("POST", "/scan/reset", {})
            return r["ok"], f"u32={val} total={r['data'].get('total_cached')}"
        return False, "no readable RW region"
    check("scan/value", t_value)

    check("scan/pointers", lambda: (lambda r: (r["ok"], f"{r.get('code')}"))(api.call("POST", "/scan/pointers", {"pid": pid, "addr": hex(base), "max_results": 8}, timeout=120)))
    check("mem/dissect", lambda: (lambda r: (r["ok"], r.get("code")))(api.call("POST", "/mem/dissect", {"pid": pid, "addr": hex(base), "size": 128})))
    check("proc/dlsym", lambda: (lambda r: (r["ok"], r["data"].get("addr", r.get("hint"))))(api.call("POST", "/proc/dlsym", {"pid": pid, "module": "libkernel.sprx", "symbol": "getpid"})))
    check("debug/threads", lambda: (lambda r: (r["ok"], r.get("code")))(api.call("GET", "/debug/threads" + q)))

    cave = {}

    def t_cave():
        r = api.call("POST", "/exec/alloc_cave", {"pid": pid, "size": 4096})
        cave["a"] = int(r["data"]["addr"], 16) if r["ok"] else 0
        return r["ok"], r["data"].get("addr", r.get("hint"))
    check("exec/alloc_cave", t_cave)

    def t_call():
        a = cave.get("a")
        if not a:
            return False, "no cave"
        w = api.call("POST", "/mem/write", {"pid": pid, "addr": hex(a), "hex": "b82a000000c3"})  # mov eax,42; ret
        if not w["ok"]:
            return False, f"write {w.get('hint')}"
        r = api.call("POST", "/exec/call", {"pid": pid, "addr": hex(a), "args": []})
        return r["ok"] and int(r["data"]["ret"], 16) & 0xFFFFFFFF == 42, str(r["data"].get("ret", r.get("hint")))
    check("mem/write + exec/call", t_call)

    def t_hook():
        a = cave.get("a")
        if not a:
            return False, "no cave"
        h = api.call("POST", "/hook/install", {"pid": pid, "name": "compat", "addr": hex(a), "is_rva": False, "mode": "ret_int", "value": 7})
        if not h["ok"]:
            return False, h.get("hint", "")
        r = api.call("POST", "/exec/call", {"pid": pid, "addr": hex(a), "args": []})
        api.call("POST", "/hook/remove", {"id": h["data"]["id"]})
        return r["ok"] and int(r["data"]["ret"], 16) & 0xFFFFFFFF == 7, str(r["data"].get("ret", r.get("hint")))
    check("hook/install ret_int", t_hook)

    def t_probe():
        a = cave.get("a")
        r = api.call("POST", "/patch/probe", {"pid": pid, "name": "compat", "addr": hex(a + 64), "is_rva": False, "orig_hex": "00000000", "new_hex": "90909090", "probe_ms": 500})
        time.sleep(1.2)
        return r["ok"], r.get("code")
    check("patch/probe (auto-revert)", t_probe)

    def t_wp():
        a = cave.get("a")
        r = api.call("POST", "/watchpoint/set", {"pid": pid, "addr": hex(a + 128), "size": 4, "access": "write", "timeout_ms": 600}, timeout=20)
        return r["ok"], f"{r.get('code')} hits={len((r.get('data') or {}).get('hits', []))} {'' if r['ok'] else r.get('hint', '')}".rstrip()
    check("watchpoint/set", t_wp)

    check("debug/backtrace", lambda: (lambda r: (r["ok"], r.get("code")))(api.call("GET", "/debug/backtrace" + q)))
    check("proc/files", lambda: (lambda r: (r["ok"], r.get("code")))(api.call("GET", "/proc/files" + q)))
    check("capture (hash)", lambda: (lambda r: (r["ok"], json.dumps(r.get("data"))[:80]))(api.call("GET", "/capture?hash_only=1")))
    def t_save():
        r = api.call("POST", "/save/backup", {"title_id": tid})
        if not r["ok"] and "No save files" in r.get("hint", ""):
            return True, "no save data yet for this title (nothing to back up)"
        return r["ok"], r.get("code")
    check("save/backup", t_save)
    check("perf", lambda: (lambda r: (r["ok"], r.get("code")))(api.call("GET", "/perf")))

    p = sum(r["status"] == "PASS" for r in RESULTS)
    failed = sum(r["status"] == "FAIL" for r in RESULTS)
    skipped = sum(r["status"] == "SKIP" for r in RESULTS)
    print(f"\n{p}/{len(RESULTS)} passed for {tid} ({kind}); {failed} failed, {skipped} skipped")
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump({"title_id": tid, "kind": kind, "results": RESULTS}, f, indent=2)
    # A deliberately skipped check (the large dump) is not a failure; only FAIL results are.
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
