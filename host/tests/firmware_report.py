#!/usr/bin/env python3
"""Firmware compatibility report for testers.

Usage:  python host/tests/firmware_report.py --host <PS5_IP> --api-key <PIN> [--out report.md] [--deep]

Start a game first (one game only). The tool runs the 19 live checks of compat_check.py plus probes of the 1.2.0 features,
decodes the firmware version, groups the results by feature area and writes ONE Markdown file that you can send back.
The report never contains the console address or the PIN. `--deep` adds checks that touch more: the virtual controller
(it may flash the "who is using this controller" screen once) and a small FTP write/read/delete under /data.
Nothing here changes the game; memory writes go to a private page the daemon allocates for the test.
"""
from __future__ import annotations

import argparse
import ftplib
import io
import json
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, Dict, List, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod.client import PS5Client  # noqa: E402

AREAS: List[Tuple[str, List[str]]] = [
    ("Kernel memory access (read, scan, dissect)", ["proc/vmmap", "proc/modules", "mem/read (image base)", "scan/aob", "scan/value", "scan/pointers", "mem/dissect", "proc/dlsym"]),
    ("Code execution and hooks", ["exec/alloc_cave", "mem/write + exec/call", "hook/install ret_int", "patch/probe (auto-revert)"]),
    ("Debugger (needs kstuff / ptrace)", ["debug/threads", "watchpoint/set", "debug/backtrace"]),
    ("Files, saves and FTP", ["proc/files", "save/backup", "ftp: login and list", "ftp: write, read, delete (deep)"]),
    ("Screen capture and telemetry", ["capture (hash)", "perf"]),
    ("1.2.0: crash report, kernel log", ["crash report endpoint", "kernel log is readable"]),
    ("1.2.0: VFS redirects and plugin hooks (opt-in features)", ["vfs status endpoint", "plugin hooks status endpoint"]),
    ("Virtual controller (deep)", ["virtual controller open/close (deep)"]),
    ("Servers", ["binary port login"]),
]


def decode_fw(value: str) -> str:
    """`0x13600000` -> `13.60`; anything unexpected is returned as is."""
    try:
        v = int(str(value), 16)
    except ValueError:
        return str(value)
    major, minor = (v >> 24) & 0xFF, (v >> 16) & 0xFF
    return f"{major:x}.{minor:02x}"


def area_verdict(statuses: List[str]) -> str:
    """PASS (all pass), FAIL (none pass), PARTIAL, NOT RUN (nothing ran)."""
    ran = [s for s in statuses if s in ("PASS", "FAIL")]
    if not ran:
        return "NOT RUN"
    if all(s == "PASS" for s in ran):
        return "PASS" if len(ran) == len([s for s in statuses if s != "SKIP"]) else "PARTIAL"
    if all(s == "FAIL" for s in ran):
        return "FAIL"
    return "PARTIAL"


def build_report(info: Dict[str, Any], results: List[Dict[str, str]]) -> str:
    by_name = {r["tool"]: r for r in results}
    lines = ["# Firmware compatibility report", "",
             "| | |", "|---|---|",
             f"| Firmware | **{info.get('fw', '?')}** (raw {info.get('fw_raw', '?')}) |",
             f"| Daemon | {info.get('version', '?')} ({info.get('flavor', '?')} build) |",
             f"| Game | {info.get('title', '?')} ({info.get('kind', '?')}) |",
             f"| Date | {time.strftime('%Y-%m-%d %H:%M')} |", ""]
    total = {"PASS": 0, "FAIL": 0, "SKIP": 0}
    for r in results:
        total[r["status"]] = total.get(r["status"], 0) + 1
    lines += [f"**{total['PASS']} passed, {total['FAIL']} failed, {total['SKIP']} skipped.**", "",
              "## By feature area", "", "| Area | Verdict | Checks |", "|---|---|---|"]
    seen = set()
    for area, names in AREAS:
        present = [by_name[n] for n in names if n in by_name]
        for n in names:
            seen.add(n)
        verdict = area_verdict([r["status"] for r in present])
        detail = ", ".join(f"{r['tool']}: {r['status']}" for r in present) or "not run"
        lines.append(f"| {area} | **{verdict}** | {detail} |")
    extra = [r for r in results if r["tool"] not in seen]
    if extra:
        lines.append("| Other | - | " + ", ".join(f"{r['tool']}: {r['status']}" for r in extra) + " |")
    lines += ["", "## Every check", "", "| Check | Result | Detail |", "|---|---|---|"]
    for r in results:
        lines.append(f"| {r['tool']} | {r['status']} | {str(r.get('detail', '')).replace('|', '/')[:140]} |")
    fails = [r for r in results if r["status"] == "FAIL"]
    lines += ["", "## Failed checks (please include the kernel log lines around the time of the failure, if any)", ""]
    lines += [f"- **{r['tool']}**: {r.get('detail', '')}" for r in fails] or ["- none"]
    lines += ["", "Send this file together with: the exact firmware version, the game (title id), which jailbreak and which kstuff version you used.", ""]
    return "\n".join(lines)


def redact(text: str, host: str, pin: str) -> str:
    """The console address everywhere, the PIN only as a whole word (a 6-digit run can occur inside a hash)."""
    import re
    text = text.replace(host, "<console>")
    return re.sub(rf"(?<![0-9A-Za-z]){re.escape(pin)}(?![0-9A-Za-z])", "<pin>", text)


def probe(name: str, fn) -> Dict[str, str]:
    try:
        ok, detail = fn()
        return {"tool": name, "status": "PASS" if ok else "FAIL", "detail": detail}
    except Exception as e:  # noqa: BLE001
        return {"tool": name, "status": "FAIL", "detail": f"exception: {e}"}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", required=True)
    ap.add_argument("--api-key", required=True, help="the 6-digit PIN")
    ap.add_argument("--out", default="firmware_report.md")
    ap.add_argument("--deep", action="store_true", help="also test the virtual controller and an FTP write/read/delete")
    a = ap.parse_args()
    c = PS5Client(a.host, a.api_key)
    j = c.request_json

    health = (j("GET", "/health").get("data") or {})
    perf = (j("GET", "/perf").get("data") or {})
    game = ((j("GET", "/ai/snapshot").get("data") or {}).get("game") or {})
    if not game.get("title_id"):
        print("No active game. Start one game first.")
        return 2
    tid = game["title_id"]
    info = {"fw": decode_fw(perf.get("fw_version", "?")), "fw_raw": perf.get("fw_version", "?"), "version": health.get("version"),
            "flavor": health.get("flavor", "release"), "title": tid, "kind": "PS4 (CUSA)" if tid.startswith("CUSA") else "PS5 (PPSA)"}
    print(f"Firmware {info['fw']}, daemon {info['version']} ({info['flavor']}), game {tid}")

    with tempfile.TemporaryDirectory() as td:
        out_json = str(Path(td) / "compat.json")
        subprocess.run([sys.executable, str(Path(__file__).with_name("compat_check.py")), "--host", a.host, "--api-key", a.api_key, "--json", out_json], check=False)
        results: List[Dict[str, str]] = []
        try:
            results = json.loads(Path(out_json).read_text(encoding="utf-8"))["results"]
        except (OSError, ValueError):
            print("compat_check.py produced no results; the report will only hold the extra probes")

    results.append(probe("crash report endpoint", lambda: (lambda r: (r.get("ok") is True, "has_crash=" + str((r.get("data") or {}).get("has_crash"))))(j("GET", "/console/crash"))))
    results.append(probe("kernel log is readable", lambda: (lambda r: (r.get("ok") is True and len((r.get("data") or {}).get("entries", [])) > 0, f"{len((r.get('data') or {}).get('entries', []))} lines"))(j("GET", "/logs", params={"tail": 20, "source": "klog"}))))
    results.append(probe("vfs status endpoint", lambda: (lambda r: (r.get("ok") is True, "enabled=" + str((r.get("data") or {}).get("enabled"))))(j("GET", "/vfs/status"))))
    results.append(probe("plugin hooks status endpoint", lambda: (lambda r: (r.get("ok") is True, "enabled=" + str((r.get("data") or {}).get("enabled"))))(j("GET", "/plugin_hooks/status"))))

    def ftp_list():
        f = ftplib.FTP()
        f.connect(a.host, 1337, timeout=10)
        f.login("anonymous", a.api_key)
        names = f.nlst("/data")
        f.quit()
        return True, f"{len(names)} entries in /data"
    results.append(probe("ftp: login and list", ftp_list))

    def bin_login():
        s = socket.create_connection((a.host, 9501), timeout=8)
        s.sendall(f"AUTH {a.api_key}\n".encode())
        got = s.recv(16)
        s.close()
        return got.startswith(b"OK"), got.decode("ascii", "replace").strip()[:20]
    results.append(probe("binary port login", bin_login))

    if a.deep:
        def ftp_rw():
            payload = b"ps5_mod_env firmware report " + str(time.time()).encode()
            f = ftplib.FTP()
            f.connect(a.host, 1337, timeout=10)
            f.login("anonymous", a.api_key)
            f.storbinary("STOR /data/ps5_mod_env/firmware_report_probe.bin", io.BytesIO(payload))
            buf = io.BytesIO()
            f.retrbinary("RETR /data/ps5_mod_env/firmware_report_probe.bin", buf.write)
            f.delete("/data/ps5_mod_env/firmware_report_probe.bin")
            f.quit()
            return buf.getvalue() == payload, f"{len(payload)} bytes round trip"
        results.append(probe("ftp: write, read, delete (deep)", ftp_rw))

        def pad():
            r = j("POST", "/pad/open", body={})
            ok = r.get("ok") is True
            j("POST", "/pad/close", body={})
            return ok, str(r.get("code"))
        results.append(probe("virtual controller open/close (deep)", pad))

    text = redact(build_report(info, results), a.host, a.api_key)
    Path(a.out).write_text(text, encoding="utf-8")
    print(f"\nReport written to {a.out}")
    return 0 if not any(r["status"] == "FAIL" for r in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
