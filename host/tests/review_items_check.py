#!/usr/bin/env python3
"""Console check of the 1.3.0 additions. Run with a game open (offline):

    PS5_API_KEY=<PIN> python host/tests/review_items_check.py --host <PS5_IP>
    ... --prx some.prx       also check that "manual_map": false reports the system loader's error

The fault test calls a three-instruction function in a private page that reads address 0.
Nothing here writes the console address or the PIN to disk.
"""
import argparse
import ftplib
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from ps5mod.client import PS5Client  # noqa: E402

SYMBOLS = ["mmap", "munmap", "sceKernelOpen", "sceKernelRead", "sceKernelClose", "sceKernelMprotect",
           "scePthreadCreate", "pthread_setspecific", "sceKernelLoadStartModule", "usleep"]
failures = []


def check(name, ok, detail=""):
    print(f"[{'PASS' if ok else 'FAIL'}] {name}  {detail}")
    if not ok:
        failures.append(name)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=os.environ.get("PS5_HOST"), required=not os.environ.get("PS5_HOST"))
    ap.add_argument("--api-key", default=os.environ.get("PS5_API_KEY", ""))
    ap.add_argument("--prx", type=Path)
    a = ap.parse_args()
    c = PS5Client(a.host, a.api_key, timeout=60)

    health = c.request_json("GET", "/health").get("data", {})
    check("daemon version", health.get("version") == "1.3.3", health.get("version", "no answer"))
    game = c.request_json("GET", "/proc/active")
    if not game.get("ok"):
        check("a game is running", False, game.get("hint", ""))
        return 1
    g = game["data"]
    pid = g["pid"]
    check("app_ver", bool(g.get("app_ver")), f"{g.get('title_id')} version '{g.get('app_ver')}'")

    r = c.request_json("POST", "/proc/dlsym/batch",
                       body={"pid": pid, "symbols": SYMBOLS + ["ps5mod_no_such_symbol"]})
    d = r.get("data", {})
    check("dlsym batch", r.get("ok") and len(d.get("resolved", {})) == len(SYMBOLS)
          and d.get("missing") == ["ps5mod_no_such_symbol"],
          f"{len(d.get('resolved', {}))}/{len(SYMBOLS)} in {d.get('elapsed_ms')} ms, missing {d.get('missing')}")

    cave = c.request_json("POST", "/exec/alloc_cave", body={"pid": pid, "size": 16384})
    if cave.get("ok"):
        addr = int(cave["data"]["addr"], 16)
        c.request_json("POST", "/mem/write", body={"pid": pid, "addr": addr, "hex": "31c0488b00c3"})
        r = c.request_json("POST", "/exec/call", body={"pid": pid, "addr": addr, "args": []})
        d = r.get("data", {})
        check("fault details", r.get("code") == "E_REMOTE_CALL" and d.get("signal") == 11
              and d.get("fault_rip") == hex(addr + 2) and d.get("fault_addr") == "0x0",
              f"signal={d.get('signal')} rip={d.get('fault_rip')} addr={d.get('fault_addr')} {r.get('hint', '')}")
        check("game survived the fault", c.request_json("GET", "/proc/active").get("ok", False))
    else:
        check("private page", False, cave.get("hint", ""))

    remote = "/data/ps5_mod_env/review_check.txt"
    c.request_raw("PUT", "/fs", raw_body=b"x", params={"path": remote})
    r = c.request_json("POST", "/fs/chmod", body={"path": remote, "mode": "755"})
    check("chmod (REST)", r.get("ok", False), r.get("hint", ""))
    try:
        with ftplib.FTP() as ftp:
            ftp.connect(a.host, int(health.get("ftp_port") or 1337), timeout=20)
            ftp.login("ps5", a.api_key)
            answer = ftp.sendcmd(f"SITE CHMOD 644 {remote}")
        check("chmod (FTP)", answer.startswith("200"), answer)
    except ftplib.all_errors as e:
        check("chmod (FTP)", False, str(e))
    c.request_raw("DELETE", "/fs", params={"path": remote})

    if a.prx:
        r = c.upload_and_inject_sprx(a.prx, "/data/mods/review_check.prx", pid, manual_map=False, skip_nid_audit=True)
        err = r.get("data", {}).get("sce_error")
        check("system loader error is reported", r.get("code") == "E_LOAD_MODULE" and bool(err),
              f"{r.get('code')} {err} {r.get('hint', '')}")
    print(f"\n{len(failures)} failed" if failures else "\nALL PASSED")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
