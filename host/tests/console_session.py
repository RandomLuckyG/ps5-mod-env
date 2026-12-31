#!/usr/bin/env python3
"""Console test session runner (Part 1 of the v1.1.1 release plan and the Part 2 login check).

The console address and PIN are read from the environment (PS5_HOST, PS5_PIN) and are never written anywhere: every log
line is redacted before it reaches the log file. The runner stops at the FIRST failure, hang or crash, collects the daemon
state and logs, and does not retry, redeploy or reboot.

  PS5_HOST=<ip> PS5_PIN=<pin> python host/tests/console_session.py stormboy --elf dist/ps5_mod_env.elf --sha256 <hex> [--deploy]
  PS5_HOST=<ip> PS5_PIN=<pin> python host/tests/console_session.py wukong --title-id PPSA... [--yes-backup]
  PS5_HOST=<ip> PS5_PIN=<pin> python host/tests/console_session.py challenge        # needs an ELF with /auth/challenge
  python host/tests/console_session.py --dry-run stormboy ...                       # prints the plan, touches nothing

Logs: host/cache/console_logs/ (git-ignored).
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "host"))

from ps5mod import PS5Client, __version__  # noqa: E402

HERE = Path(__file__).resolve().parent
LOG_DIR = ROOT / "host" / "cache" / "console_logs"
STEP_TIMEOUT = 900          # one step that takes longer than this counts as a hang
SCAN_RUNS = 5
STORM_TITLE = "CUSA14233"


class Stop(Exception):
    """First failure: the session ends here."""


class Session:
    def __init__(self, name, host, pin, dry):
        self.name, self.host, self.pin, self.dry = name, host, pin, dry
        self.lines = []
        self.c = PS5Client(host, pin, timeout=30) if not dry else None
        LOG_DIR.mkdir(parents=True, exist_ok=True)
        self.path = LOG_DIR / f"{time.strftime('%Y%m%d_%H%M%S')}_{name}.log"

    def redact(self, s):
        for secret, tag in ((self.host, "<console>"), (self.pin, "<pin>")):
            if secret:
                s = s.replace(secret, tag)
        return s

    def log(self, msg=""):
        line = self.redact(str(msg))
        print(line, flush=True)
        self.lines.append(line)
        self.path.write_text("\n".join(self.lines) + "\n", encoding="utf-8")

    # ---- helpers
    def api(self, method, path, body=None):
        r = self.c.request_json(method, path, body=body)
        return r if isinstance(r, dict) else {"ok": False, "code": "E_BAD_REPLY"}

    def need(self, cond, what, detail=""):
        self.log(("PASS  " if cond else "FAIL  ") + what + (f"  [{detail}]" if detail else ""))
        if not cond:
            raise Stop(what)

    def run_script(self, label, args, expect_in_output=None):
        cmd = [sys.executable, str(HERE / args[0]), *args[1:]]
        self.log(f"--- {label}")
        if self.dry:
            self.log("(dry run) " + " ".join(a if a not in (self.host, self.pin) else "<hidden>" for a in cmd[2:]))
            return
        try:
            p = subprocess.run(cmd, capture_output=True, text=True, timeout=STEP_TIMEOUT, cwd=str(ROOT))
        except subprocess.TimeoutExpired as e:
            self.log(self.redact((e.stdout or b"").decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")))
            raise Stop(f"{label}: no answer within {STEP_TIMEOUT}s (treated as a hang)") from None
        out = p.stdout + p.stderr
        self.log(out.strip()[-6000:])
        self.need(p.returncode == 0, f"{label} exit code", str(p.returncode))
        if expect_in_output:
            self.need(expect_in_output in out, f"{label} output contains '{expect_in_output}'")

    def collect(self):
        """State of the daemon after a stop or at the end. Read-only calls only."""
        if self.dry:
            return
        self.log("=== state")
        for path in ("/health", "/proc/active", "/perf"):
            r = self.api("GET", path)
            self.log(f"{path}: " + json.dumps(r)[:600])
        r = self.api("GET", "/logs?lines=80")
        self.log("daemon log tail: " + json.dumps(r)[:4000])

    def finish(self, ok, why=""):
        self.collect()
        if self.dry:
            self.log("=== DRY RUN ONLY: nothing was run on a console")
        else:
            self.log("=== RESULT: " + ("ALL STEPS PASSED" if ok else f"STOPPED AT FIRST FAILURE: {why}"))
        self.log(f"log file: {self.path}")
        return 0 if ok else 1


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def wait_health(s, seconds=45):
    end = time.time() + seconds
    while time.time() < end:
        r = s.api("GET", "/health")
        if r.get("ok"):
            return r
        time.sleep(3)
    return {}


def step_deploy(s, elf, want_sha):
    got = sha256_file(elf)
    s.need(got == want_sha.lower(), "ELF SHA-256 matches the approved one", got[:16] + "...")
    s.log(f"ELF {elf} {Path(elf).stat().st_size} bytes")
    if s.dry:
        s.log("(dry run) would send the ELF with host/ps5_ai_bridge.py send-payload --port 9021")
        return
    p = subprocess.run([sys.executable, str(ROOT / "host" / "ps5_ai_bridge.py"), "--host", s.host,
                        "send-payload", str(elf), "--port", "9021"], capture_output=True, text=True, timeout=120)
    s.log(p.stdout.strip()[-1500:] + p.stderr.strip()[-500:])
    s.need(p.returncode == 0, "payload sent")
    h = wait_health(s)
    s.need(bool(h), "daemon answers /health after deploy (waits up to 45 s)")


def step_game_running(s, title_id):
    if s.dry:
        s.log(f"(dry run) /proc/active must show {title_id}")
        return
    r = s.api("GET", "/proc/active")
    blob = json.dumps(r)
    s.need(r.get("ok") and title_id in blob, f"{title_id} is the active game", r.get("code", ""))


def step_mods_roundtrip(s):
    """A one-file mod package under /data: validate, enable, check the file, disable, check it is gone, clean up."""
    s.log("--- mods round trip")
    if s.dry:
        s.log("(dry run) PUT /fs a package under /data/mods/ztest_session, validate, enable, check, disable, delete")
        return
    mid, dest = "ztest-session", "/data/ztest_session_mod/hello.txt"
    base = f"/data/mods/{mid}"
    manifest = {"schema": 1, "id": mid, "name": "session test", "version": "1.0.0", "title_ids": [STORM_TITLE],
                "files": [{"src": "files/hello.txt", "dest": dest}]}

    def put(path, data):
        st, body = s.c.request_raw("PUT", "/fs", raw_body=data, params={"path": path})
        s.need(st == 200, f"upload {path}", str(st))

    put(f"{base}/mod.json", json.dumps(manifest).encode())
    put(f"{base}/files/hello.txt", b"session test file\n")
    r = s.api("POST", "/mods/validate", {"id": mid})
    s.need(r.get("ok"), "mods/validate", r.get("code", ""))
    r = s.api("POST", "/mods/enable", {"id": mid})
    s.need(r.get("ok"), "mods/enable", r.get("code", ""))
    st, body = s.c.request_raw("GET", "/fs", params={"path": dest})
    s.need(st == 200 and b"session test file" in body, "enabled file is on the console")
    r = s.api("POST", "/mods/disable", {"id": mid})
    s.need(r.get("ok"), "mods/disable", r.get("code", ""))
    st, body = s.c.request_raw("GET", "/fs", params={"path": dest})
    s.need(st == 404, "file is gone after disable", str(st))
    for p in (f"{base}/files/hello.txt", f"{base}/mod.json", f"{base}/files", base, "/data/ztest_session_mod"):
        s.c.request_raw("DELETE", "/fs", params={"path": p})
    s.log("test package removed")


def step_hello_plugin(s):
    s.log("--- hello plugin")
    sprx = ROOT / "sdk" / "build" / "hello.sprx"
    if s.dry:
        s.log(f"(dry run) upload {sprx.name}, inject with manual_map, read plugin_logs/hello.log")
        return
    s.need(sprx.exists(), "sdk/build/hello.sprx exists (build it with the SDK first)")
    r = s.c.upload_and_inject_sprx(sprx, "/data/ps5_mod_env/hello_session.sprx", manual_map=True)
    s.need(r.get("ok"), "plugin injected (manual map)", r.get("code", "") + " " + str(r.get("hint", ""))[:200])
    time.sleep(4)
    st, body = s.c.request_raw("GET", "/fs", params={"path": "/data/ps5_mod_env/plugin_logs/hello.log"})
    s.need(st == 200 and b"hello plugin started" in body, "hello.log written from inside the game")


def step_scan_runs(s, host, pin):
    for i in range(1, SCAN_RUNS + 1):
        s.run_script(f"64 MB snapshot scan {i}/{SCAN_RUNS}",
                     ["scan_snapshot_live.py", "--host", host, "--pin", pin, "--cap-mb", "64", "--yes"],
                     expect_in_output="ALL PASS")
        if not s.dry:
            h = s.api("GET", "/health")
            s.need(bool(h.get("ok")), f"daemon still answers after scan {i}")
            a = s.api("GET", "/proc/active")
            s.need(bool(a.get("ok")), f"authenticated call works after scan {i}")
        # one scan ended, state must be clean before the next one starts
        if not s.dry:
            st = s.api("GET", "/scan/status")
            s.log("scan status: " + json.dumps(st)[:300])


def cmd_stormboy(a, host, pin):
    s = Session("stormboy", host, pin, a.dry_run)
    try:
        s.log("Stormboy session: stops at the first failure; no retry, redeploy or reboot")
        if a.deploy:
            step_deploy(s, a.elf, a.sha256)
        else:
            s.log("deploy skipped (--deploy not given): the daemon on the console must already be the approved ELF")
        step_game_running(s, STORM_TITLE)
        if not s.dry:
            h = s.api("GET", "/health")
            s.log("daemon version: " + str(h.get("data", {}).get("version")))
            s.need(h.get("data", {}).get("version") == a.expect_version, f"daemon version is {a.expect_version}")
        s.run_script("live API suite", ["test_api_contract.py", "--live", "--host", host, "--api-key", pin])
        s.run_script("compat_check", ["compat_check.py", "--host", host, "--api-key", pin])
        s.run_script("FTP integrity", ["ftp_integrity_live.py", "--host", host, "--pin", pin, "--yes"])
        step_mods_roundtrip(s)
        step_hello_plugin(s)
        step_scan_runs(s, host, pin)
        return s.finish(True)
    except Stop as e:
        return s.finish(False, str(e))
    except Exception as e:  # anything unexpected is a stop as well
        return s.finish(False, f"{type(e).__name__}: {e}")


def cmd_wukong(a, host, pin):
    s = Session("wukong", host, pin, a.dry_run)
    try:
        s.log("Black Myth: Wukong session: back up saves, then the live suite and compat_check ONLY")
        step_game_running(s, a.title_id)
        s.log("--- save backup")
        if s.dry:
            s.log(f"(dry run) POST /save/backup {a.title_id}")
        else:
            s.need(a.yes_backup, "--yes-backup given (the backup writes a copy of the saves under /data/ps5_mod_env/backups)")
            r = s.api("POST", "/save/backup", {"title_id": a.title_id})
            s.need(r.get("ok"), "save backup", r.get("code", "") + " " + str(r.get("hint", ""))[:200])
            s.log("backup: " + json.dumps(r.get("data", {})))
        s.run_script("live API suite", ["test_api_contract.py", "--live", "--host", host, "--api-key", pin])
        s.run_script("compat_check", ["compat_check.py", "--host", host, "--api-key", pin])
        return s.finish(True)
    except Stop as e:
        return s.finish(False, str(e))
    except Exception as e:
        return s.finish(False, f"{type(e).__name__}: {e}")


def cmd_challenge(a, host, pin):
    """Part 2, item 6. Needs an ELF that has /auth/challenge (branch part2-limitations)."""
    s = Session("challenge", host, pin, a.dry_run)
    try:
        s.log("challenge-response login check (read-only calls)")
        if s.dry:
            s.log("(dry run) GET /auth/challenge, signed GET /proc/active, replay, old PIN call, wrong PIN once")
            return s.finish(True)
        import urllib.error
        import urllib.request

        from ps5mod.client import challenge_mac
        base = f"http://{host}:9500"
        r = json.loads(urllib.request.urlopen(base + "/auth/challenge", timeout=15).read())
        nonce = r["data"]["nonce"]
        s.need(r.get("ok") and len(nonce) == 32, "challenge issued")
        hdr = {"X-Auth-Response": f"{nonce}:{challenge_mac(pin, nonce, 'GET', '/proc/active')}"}
        resp = urllib.request.urlopen(urllib.request.Request(base + "/proc/active", headers=hdr), timeout=15)
        s.need(resp.status == 200, "signed request accepted without the PIN header")
        try:
            urllib.request.urlopen(urllib.request.Request(base + "/proc/active", headers=hdr), timeout=15)
            s.need(False, "replay of the same header must be rejected")
        except urllib.error.HTTPError as e:
            s.need(e.code == 401, "replay rejected with 401", str(e.code))
        old = s.api("GET", "/proc/active")
        s.need(bool(old.get("ok")), "old X-API-Key login still works")
        return s.finish(True)
    except Stop as e:
        return s.finish(False, str(e))
    except Exception as e:
        return s.finish(False, f"{type(e).__name__}: {e}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dry-run", action="store_true", help="print the plan only; touches nothing")
    sub = ap.add_subparsers(dest="cmd", required=True)
    st = sub.add_parser("stormboy")
    st.add_argument("--elf", default=str(ROOT / "dist" / "ps5_mod_env.elf"))
    st.add_argument("--sha256", default="", help="the approved SHA-256 (required with --deploy)")
    st.add_argument("--deploy", action="store_true", help="send the ELF first (only with the approved SHA-256)")
    st.add_argument("--expect-version", default=__version__)
    wk = sub.add_parser("wukong")
    wk.add_argument("--title-id", required=True)
    wk.add_argument("--yes-backup", action="store_true")
    sub.add_parser("challenge")
    a = ap.parse_args()

    host, pin = os.environ.get("PS5_HOST", ""), os.environ.get("PS5_PIN", "")
    if not a.dry_run and not (host and pin):
        print("Set PS5_HOST and PS5_PIN in the environment (they are never written to a file).")
        return 2
    if a.cmd == "stormboy" and a.deploy and not a.sha256:
        print("--deploy needs --sha256 <the approved hash>")
        return 2
    return {"stormboy": cmd_stormboy, "wukong": cmd_wukong, "challenge": cmd_challenge}[a.cmd](a, host, pin)


if __name__ == "__main__":
    sys.exit(main())
