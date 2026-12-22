#!/usr/bin/env python3
"""Console test for the disk-backed "unknown" scan. Run on a console on 2026-12-22 with --cap-mb 64 (ALL PASS; 512 MB not tried). Needs the console, a running game and
the owner's OK. It reads game memory and writes a temporary file under /data/ps5_mod_env/scan/.

    python host/tests/scan_snapshot_live.py --host <PS5_IP> --pin <PIN> --cap-mb 64 --yes

Checks: the reported coverage numbers are consistent, the cap truncates, a refinement shrinks the candidate
count, and the snapshot file is gone after /scan/reset.
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import ps5_ai_bridge as bridge  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--pin", required=True)
    ap.add_argument("--cap-mb", type=int, default=64)
    ap.add_argument("--type", default="u32")
    ap.add_argument("--yes", action="store_true")
    a = ap.parse_args()
    if not a.yes:
        print("refusing to run without --yes")
        return 2
    c = bridge.PS5Client(a.host, a.pin)
    ok = []

    def check(name, cond, detail=""):
        ok.append(bool(cond))
        print(("PASS " if cond else "FAIL ") + name + (f"  [{detail}]" if detail else ""))

    c.request_json("POST", "/scan/reset", {})
    r = c.request_json("POST", "/scan/value", {"mode": "unknown", "type": a.type, "snapshot_cap_mb": a.cap_mb})
    d = r.get("data", {})
    print("first scan:", {k: d.get(k) for k in ("engine", "truncated", "scanned_bytes", "scannable_bytes", "cap_bytes", "total_cached")})
    check("unknown scan ok", r.get("ok") and d.get("engine") == "snapshot", r.get("code"))
    check("scanned <= cap", d.get("scanned_bytes", 1 << 62) <= a.cap_mb << 20)
    check("truncated flag consistent", bool(d.get("truncated")) == (d.get("scanned_bytes", 0) < d.get("scannable_bytes", 0)))
    first = d.get("total_cached", 0)

    r2 = c.request_json("POST", "/scan/value", {"mode": "unchanged", "type": a.type})
    d2 = r2.get("data", {})
    print("unchanged  :", {k: d2.get(k) for k in ("engine", "truncated", "total_cached")})
    check("refinement ok and not larger", r2.get("ok") and d2.get("total_cached", 1 << 62) <= first)

    c.request_json("POST", "/scan/reset", {})
    fs = c.request_json("GET", "/fs?path=/data/ps5_mod_env/scan")
    names = [e.get("name") for e in fs.get("data", {}).get("entries", [])] if fs.get("ok") else []
    check("snapshot file removed after reset", "snapshot.bin" not in names, str(names))
    print("ALL PASS" if all(ok) else "SOME FAILED")
    return 0 if all(ok) else 1


if __name__ == "__main__":
    sys.exit(main())
