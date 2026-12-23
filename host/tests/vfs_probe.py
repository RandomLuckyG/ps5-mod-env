"""Console experiment for limitation 2 (VFS). Reads PS5_HOST / PS5_PIN from the environment; never stores them.

  record   install the path RECORDER on libkernel `open`, optionally press pad buttons, print the paths the game opened,
           remove the hook (always, also on an error)
  redirect install the REDIRECT detour for one source path (counts hits), print the hit counter, remove the hook

The hook is always removed in a `finally`; the original bytes are read back and compared.
"""
from __future__ import annotations

import argparse
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod import vfs_hook  # noqa: E402
from ps5mod.client import PS5Client  # noqa: E402


def _data(r):
    if not r.get("ok"):
        raise SystemExit(f"request failed: {r}")
    return r["data"]


def _u64(client, pid, addr):
    h = _data(client.request_json("POST", "/mem/read", body={"pid": pid, "addr": hex(addr), "len": 8}))["hex"]
    return int.from_bytes(bytes.fromhex(h), "little")


def _read(client, pid, addr, n):
    return bytes.fromhex(_data(client.request_json("POST", "/mem/read", body={"pid": pid, "addr": hex(addr), "len": n}))["hex"])


def install(client, pid, image: bytes, cave_len: int, slot_off: int = 0x100):
    open_addr = int(_data(client.request_json("POST", "/proc/dlsym", body={"pid": pid, "module": "libkernel.sprx", "symbol": "open"}))["addr"], 16)
    before = _read(client, pid, open_addr, 24)
    cave = int(_data(client.request_json("POST", "/exec/alloc_cave", body={"pid": pid, "size": max(16384, cave_len)}))["addr"], 16)
    _data(client.request_json("POST", "/mem/write", body={"pid": pid, "addr": hex(cave), "hex": image.hex()}))
    hook = _data(client.request_json("POST", "/hook/install", body={"pid": pid, "name": "vfs_probe", "addr": hex(open_addr), "is_rva": False,
                                                                    "mode": "detour", "detour": hex(cave)}))
    tramp = int(hook["trampoline"], 16)
    # the slot is empty until now: a call to `open` in these few milliseconds would jump to 0 (menu idle: unlikely)
    _data(client.request_json("POST", "/mem/write", body={"pid": pid, "addr": hex(cave + slot_off), "hex": tramp.to_bytes(8, "little").hex()}))
    return open_addr, before, cave, hook["id"]


def remove(client, pid, open_addr, before, hook_id):
    client.request_json("POST", "/hook/remove", body={"id": hook_id})
    after = _read(client, pid, open_addr, 24)
    print("original bytes restored:", after == before)
    return after == before


def main() -> int:
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("record")
    r.add_argument("--seconds", type=int, default=20)
    r.add_argument("--press", default="", help="comma separated pad bit masks (decimal or 0x), one every 3 s")
    d = sub.add_parser("redirect")
    d.add_argument("--src", required=True)
    d.add_argument("--dst", required=True)
    d.add_argument("--seconds", type=int, default=30)
    d.add_argument("--press", default="")
    a = ap.parse_args()
    client = PS5Client(os.environ["PS5_HOST"], os.environ["PS5_PIN"])
    pid = _data(client.request_json("GET", "/proc/active"))["pid"]
    image = vfs_hook.build_recorder() if a.cmd == "record" else vfs_hook.build_cave(a.src, a.dst)
    slot_off = vfs_hook.REC_SLOT_OFF if a.cmd == "record" else vfs_hook.SLOT_OFF
    open_addr, before, cave, hook_id = install(client, pid, image, len(image), slot_off)
    print(f"hook {hook_id} installed on open at {open_addr:#x}, cave {cave:#x}")
    try:
        end = time.time() + a.seconds
        presses = [int(x, 0) for x in a.press.split(",") if x]
        nxt = time.time() + 2
        while time.time() < end:
            if presses and time.time() >= nxt:
                b = presses.pop(0)
                print("pad", hex(b))
                client.request_json("POST", "/pad/inject", body={"buttons": b, "hold_ms": 150})
                nxt = time.time() + 3
            time.sleep(0.5)
        if a.cmd == "record":
            count = _u64(client, pid, cave + vfs_hook.REC_COUNT_OFF)
            ring = _read(client, pid, cave, vfs_hook.REC_CAVE_MIN)
            print("open calls:", count)
            for p in vfs_hook.read_ring(ring, count):
                print("  ", p)
        else:
            print("redirect hits:", _u64(client, pid, cave + vfs_hook.COUNT_OFF))
    finally:
        ok = remove(client, pid, open_addr, before, hook_id)
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
