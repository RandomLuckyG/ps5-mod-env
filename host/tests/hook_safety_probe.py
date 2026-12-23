"""Console experiment for hook safety. Reads PS5_HOST / PS5_PIN from the environment. Needs kstuff.

Everything happens on private pages the daemon allocates for itself in the running game (nothing of the game's own code
is changed and the pages are never executed by the game):
  1  30 install / call / remove / call cycles with the game's threads stopped around each write; the game must stay up
  2  a detour on code the decoder does not know is refused, and accepted with allow_unknown_prologue; removal restores it
  3  a removal that cannot write (the game is gone) leaves the hook listed and removable
"""
from __future__ import annotations

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod.client import PS5Client  # noqa: E402

c = PS5Client(os.environ["PS5_HOST"], os.environ["PS5_PIN"])
checks = []
FN = "b82a000000c3"          # mov eax, 42 ; ret
UNKNOWN = "0f01d0" + "90" * 20   # xgetbv: not known to the small decoder


def j(m, p, **k):
    return c.request_json(m, p, **k)


def check(name, ok, detail=""):
    checks.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""), flush=True)


def ensure_game():
    a = j("GET", "/proc/active")
    if a.get("ok") and a["data"].get("title_id") == "CUSA14233":
        return a["data"]
    if a.get("ok"):
        j("POST", "/console/kill", body={})
        for _ in range(30):
            if j("GET", "/proc/active").get("code") == "E_NO_ACTIVE_GAME":
                break
            time.sleep(2)
    print("launch Stormboy:", j("POST", "/console/launch", body={"title_id": "CUSA14233"}).get("code"))
    for _ in range(40):
        time.sleep(3)
        if j("GET", "/proc/active").get("ok"):
            break
    time.sleep(25)
    return j("GET", "/proc/active")["data"]


def cave():
    r = j("POST", "/exec/alloc_cave", body={"size": 16384})
    return r["data"]["addr"] if r.get("ok") else None


def call(addr):
    r = j("POST", "/exec/call", body={"addr": int(addr, 16), "args": []})
    if not r.get("ok"):
        return None
    d = r["data"]
    for k in ("ret", "rax", "result", "return"):
        if k in d:
            v = d[k]
            return int(v, 16) if isinstance(v, str) else int(v)
    return None


def hooks():
    r = j("GET", "/hook/list")
    return r["data"].get("hooks", []) if r.get("ok") else []


def main():
    g = ensure_game()
    pid = g["pid"]
    print("game", g["title_id"], "pid", pid)
    a, b = cave(), cave()
    check("two private pages allocated", bool(a and b), f"{a} {b}")
    if not (a and b):
        return
    check("write test function", j("POST", "/mem/write", body={"addr": int(a, 16), "hex": FN}).get("ok"))
    check("function returns 42", (call(a) or 0) & 0xFFFFFFFF == 42)

    ok = True
    t0 = time.time()
    for _i in range(30):
        r = j("POST", "/hook/install", body={"addr": int(a, 16), "is_rva": False, "mode": "ret_int", "value": 7})
        if not r.get("ok"):
            ok = False
            print("install failed", r)
            break
        hid = r["data"]["id"]
        if (call(a) or 0) & 0xFFFFFFFF != 7:
            ok = False
            print("hooked call wrong")
        rm = j("POST", "/hook/remove", body={"id": hid})
        if not rm.get("ok") or (call(a) or 0) & 0xFFFFFFFF != 42:
            ok = False
            print("remove failed", rm)
            break
    check("30 install/remove cycles with stopped threads", ok, f"{time.time() - t0:.1f}s")
    check("game still running", j("GET", "/proc/active").get("ok"))

    check("write unknown code", j("POST", "/mem/write", body={"addr": int(b, 16), "hex": UNKNOWN}).get("ok"))
    r = j("POST", "/hook/install", body={"addr": int(b, 16), "is_rva": False, "mode": "detour", "detour": int(a, 16)})
    check("detour on unknown code is refused", (not r.get("ok")) and r.get("code") == "E_HOOK_UNKNOWN_PROLOGUE", str(r.get("code")))
    rd = j("POST", "/mem/read", body={"addr": int(b, 16), "len": 3})
    check("nothing was written by the refused hook", rd.get("ok") and rd["data"].get("hex", "").startswith("0f01d0"), str(rd.get("data"))[:60])
    r = j("POST", "/hook/install", body={"addr": int(b, 16), "is_rva": False, "mode": "detour", "detour": int(a, 16), "allow_unknown_prologue": True})
    check("accepted with allow_unknown_prologue", r.get("ok"), str(r.get("code")))
    if r.get("ok"):
        rd = j("POST", "/mem/read", body={"addr": int(b, 16), "len": 3})
        check("code is patched", rd.get("ok") and not rd["data"].get("hex", "").startswith("0f01d0"))
        check("removal restores the bytes", j("POST", "/hook/remove", body={"id": r["data"]["id"]}).get("ok"))
        rd = j("POST", "/mem/read", body={"addr": int(b, 16), "len": 3})
        check("original bytes are back", rd.get("ok") and rd["data"].get("hex", "").startswith("0f01d0"))

    r = j("POST", "/hook/install", body={"addr": int(a, 16), "is_rva": False, "mode": "ret_int", "value": 9})
    hid = r["data"]["id"] if r.get("ok") else None
    check("hook for the failed-removal test", hid is not None)
    j("POST", "/console/kill", body={})
    for _ in range(30):
        if j("GET", "/proc/active").get("code") == "E_NO_ACTIVE_GAME":
            break
        time.sleep(2)
    rm = j("POST", "/hook/remove", body={"id": hid})
    check("removal fails when the game is gone", not rm.get("ok"), str(rm.get("code")))
    still = [h for h in hooks() if h.get("id") == hid]
    check("hook is still listed as active", bool(still) and still[0].get("active", True), str(still)[:80])
    rm2 = j("POST", "/hook/remove", body={"id": hid})
    check("a second removal is tried again (not 'not found')", rm2.get("code") != "E_NOT_FOUND", str(rm2.get("code")))


main()
print(f"\n{sum(checks)}/{len(checks)} passed")
sys.exit(0 if all(checks) else 1)
