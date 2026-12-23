"""Console experiment for limitation 5 (daemon-mediated plugin hooks). Reads PS5_HOST / PS5_PIN from the environment.

  off   plugin_hooks is false in config.json: a hook request must be answered "disabled" (rc -3) and change nothing
  on    plugin_hooks is true: install -> memory patched -> function returns the value -> remove -> original bytes;
        refused requests (unknown id, address outside the image, request file of a process without a plugin);
        hooks are dropped when the game exits.
The hooked function is a function prologue found in the cached image; it is patched for a few seconds at most.
"""
from __future__ import annotations

import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod import imagecache as ic  # noqa: E402
from ps5mod.client import PS5Client  # noqa: E402

DIR = "/data/ps5_mod_env/plugin_logs"
PLUGIN = Path(__file__).resolve().parents[2] / "sdk" / "build" / "hooktest.sprx"
VALUE = 0x1234567
c = PS5Client(os.environ["PS5_HOST"], os.environ["PS5_PIN"])
checks = []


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
    time.sleep(20)
    return j("GET", "/proc/active")["data"]


def put(path, text):
    st, body = c.request_raw("PUT", "/fs", raw_body=text.encode(), params={"path": path})
    return st


def get(path):
    st, body = c.request_raw("GET", "/fs", params={"path": path})
    return body.decode("ascii", "replace") if st == 200 else None


def command(n, text, wait=8.0):
    put(DIR + "/hooktest.cmd", f"{n} {text}\n")
    end = time.time() + wait
    while time.time() < end:
        out = get(DIR + "/hooktest.out")
        if out and out.strip().split(" ")[0] == str(n):
            _, rc, hid = out.split()
            return int(rc), int(hid)
        time.sleep(0.2)
    return None, None


def read(addr, n):
    return bytes.fromhex(j("POST", "/mem/read", body={"addr": hex(addr), "len": n})["data"]["hex"])


def pick_function(info):
    img = ic.ensure_image(c, info)
    hits = ic.scan_image(img, "55 48 89 E5 41 57 41 56", max_hits=4000)
    return hits[len(hits) * 3 // 4]


def main(phase):
    info = ensure_game()
    pid, base = info["pid"], int(info["image_base"], 16)
    size = int(info["image_size"])
    c.upload_and_inject_sprx(PLUGIN, "/data/ps5_mod_env/plugins/hooktest.sprx", pid, manual_map=True)
    time.sleep(1.5)
    rva = pick_function(info)
    addr = base + rva
    orig = read(addr, 11)
    print(f"pid {pid}, function at RVA {rva:#x}, original bytes {orig.hex()}")
    seq = [0]

    def cmd(text):
        seq[0] += 1
        return command(seq[0], text)

    if phase == "off":
        rc, hid = cmd(f"install {rva:x} {VALUE:x}")
        check("plugin hooks off: the plugin gets rc -3 (PS5MOD_E_UNSUPPORTED)", rc == -3, f"rc={rc}")
        check("plugin hooks off: game memory unchanged", read(addr, 11) == orig)
        st = j("GET", "/plugin_hooks/status")["data"]
        check("status says disabled, nothing installed", st["enabled"] is False and st["plugins"] == [], str(st)[:120])
    else:
        st = j("GET", "/plugin_hooks/status")["data"]
        check("status says enabled", st["enabled"] is True)
        rc, hid = cmd(f"install {rva:x} {VALUE:x}")
        check("install through the daemon: rc 0 and an id", rc == 0 and hid > 0, f"rc={rc} id={hid}")
        if not (rc == 0 and hid > 0):
            command(99, "stop", wait=3)
            print("RESULT: stopped early, the install did not work (nothing else was tried)")
            return 1
        patched = read(addr, 11)
        want = bytes([0x48, 0xB8]) + VALUE.to_bytes(8, "little") + b"\xC3"
        check("memory is `mov rax, value; ret`", patched == want, patched.hex())
        r = j("POST", "/exec/call", body={"addr": hex(addr), "args": [0, 0, 0, 0, 0, 0]})
        check("calling the hooked function returns the value", r.get("ok") and int(r["data"]["ret"], 16) == VALUE, str(r)[:100])
        st = j("GET", "/plugin_hooks/status")["data"]
        check("status lists the hook under the plugin's pid", any(p["pid"] == pid and hid in p["hooks"] for p in st["plugins"]), str(st)[:160])
        rc2, _ = cmd("remove 99999")
        check("removing an id the plugin does not own is refused (-1)", rc2 == -1, f"rc={rc2}")
        rc3, _ = cmd(f"install {size + 0x1000:x} {VALUE:x}")
        check("an address outside the image is refused (-1)", rc3 == -1, f"rc={rc3}")
        rc4, _ = cmd(f"remove {hid}")
        check("remove by the owner: rc 0", rc4 == 0, f"rc={rc4}")
        check("original bytes restored", read(addr, 11) == orig)
        # a request file for a process that has no plugin of this daemon: ignored and deleted, never answered
        other = pid + 1
        put(f"/data/ps5_mod_env/plugin_requests/{other}-1.req", f"ret_int {rva:016x} {VALUE:016x}\n")
        time.sleep(2.5)
        check("stray request file is ignored and removed",
              get(f"/data/ps5_mod_env/plugin_requests/{other}-1.req") is None and get(f"/data/ps5_mod_env/plugin_requests/{other}-1.res") is None)
        check("memory still original after the stray file", read(addr, 11) == orig)
        rc5, hid5 = cmd(f"install {rva:x} {VALUE:x}")
        check("install again for the exit test", rc5 == 0, f"rc={rc5}")
        print("kill the game with the hook installed")
        j("POST", "/console/kill", body={})
        for _ in range(40):
            if j("GET", "/proc/active").get("code") == "E_NO_ACTIVE_GAME":
                break
            time.sleep(2)
        time.sleep(2)
        st = j("GET", "/plugin_hooks/status")["data"]
        check("after the game exited no plugin hooks are recorded", st["plugins"] == [], str(st)[:120])
    if phase == "off" or True:
        command(99, "stop", wait=3)
    print("RESULT:", "ALL PASS" if all(checks) else "SOME FAILED", f"({sum(checks)}/{len(checks)})")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1]))
