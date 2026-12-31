"""Download the newest published daemon, check it, and send the right build to the console (stdlib only).

Which build: a firmware that passed the firmware check gets the normal ELF, in every release. "Passed" means listed in
docs/compatibility.json (read from the main branch) or passed on this PC's console before. Any other firmware gets the
tester ELF; install() is then called again until the check is complete, and after a pass it sends the normal ELF.
The firmware has to come from the user: nothing on the console answers before the daemon runs.
"""

import hashlib
import json
import re
import time
import urllib.request
from pathlib import Path
from typing import Any, Callable, Dict, Optional

REPO = "RandomLuckyG/ps5-mod-env"
API = f"https://api.github.com/repos/{REPO}/releases"
DOWNLOAD_PREFIX = f"https://github.com/{REPO}/releases/download/"
TABLE_URL = f"https://raw.githubusercontent.com/{REPO}/main/docs/compatibility.json"
TABLE_FILE = Path(__file__).resolve().parents[2] / "docs" / "compatibility.json"
STATE_DIR = Path.home() / ".ps5-mod-env"   # shared with the skill's scripts
NORMAL, TESTER, SUMS = "ps5_mod_env.elf", "ps5_mod_env_tester.elf", "SHA256SUMS.txt"
MAX_BYTES = 32 * 1024 * 1024


def fetch(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "ps5-mod-env-bridge"})
    with urllib.request.urlopen(req, timeout=60) as r:
        data = r.read(MAX_BYTES + 1)
    if len(data) > MAX_BYTES:
        raise ValueError("download is too large")
    return data


def error(code: str, hint: str, **data: Any) -> Dict[str, Any]:
    return {"ok": False, "code": code, "data": data, "hint": hint}


def normal_firmware(text: str) -> str:
    """'13.6', '13.60', 'fw 13.60' -> '13.60'; '' when it is not a firmware version."""
    m = re.search(r"(\d{1,2})\.(\d{1,2})", str(text))
    return f"{int(m.group(1))}.{m.group(2).ljust(2, '0')}" if m else ""


def listed(get: Callable[[str], bytes]) -> set:
    """Firmwares of the published table; the copy next to this file when GitHub does not answer."""
    for read in (lambda: get(TABLE_URL), TABLE_FILE.read_bytes):
        try:
            return set(json.loads(read())["verified"])
        except Exception:
            continue
    return set()


def passed_here() -> Dict[str, str]:
    try:
        data = json.loads((STATE_DIR / "passed-firmwares.json").read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def remember_pass(firmware: str, version: str) -> None:
    data = passed_here()
    data.setdefault(firmware, version)
    STATE_DIR.mkdir(parents=True, exist_ok=True)
    (STATE_DIR / "passed-firmwares.json").write_text(json.dumps(data, indent=2), encoding="utf-8")


# These fail when kstuff is missing or does not support the firmware, or when something else on the console is in the way.
# A new release does not change that, so they say nothing about the release and are never reported.
KSTUFF_CHECKS = ("private executable page in the game", "write code into the private page", "remote call into the game")
SETUP_CHECKS = ("write, read and delete under", "HTTP server", "FTP server", "binary stream server")


def cause_of(failed: list) -> str:
    """release: worth a report; kstuff / setup: this console's own problem."""
    rest = [f for f in failed if not f.startswith(SETUP_CHECKS)]
    if not rest:
        return "setup"
    return "kstuff" if all(f.startswith(KSTUFF_CHECKS) for f in rest) else "release"


def store_check(firmware: str, version: str, text: str, found: Dict[str, Any]) -> Dict[str, Any]:
    """Keep the console's own log. A failure counts as confirmed when two different runs failed in the same checks."""
    STATE_DIR.mkdir(parents=True, exist_ok=True)
    (STATE_DIR / f"firmware-check-{firmware}.txt").write_text(text, encoding="utf-8", newline="\n")
    index = STATE_DIR / "checks.json"
    try:
        data = json.loads(index.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        data = {}
    run = re.search(r"^date\s*:\s*(.+)$", text, re.M)
    old = data.get(firmware, {})
    same = old.get("version") == version and old.get("failed") == found["failed"]
    runs = [r for r in (old.get("runs", []) if same else []) if r != (run.group(1) if run else "")] + ([run.group(1)] if run else [])
    data[firmware] = {"version": version, "failed": found["failed"], "runs": runs[-5:], "cause": cause_of(found["failed"]) if found["failed"] else "",
                      "sha256": hashlib.sha256(text.encode("utf-8")).hexdigest()}
    index.write_text(json.dumps(data, indent=2), encoding="utf-8")
    return data[firmware]


def read_check(text: str) -> Dict[str, Any]:
    """State of a firmware check log: none, part1 (no game yet), incomplete, failed or passed."""
    fw = re.search(r"^firmware\s*:\s*(\d{1,2}\.\d{2}) ", text, re.M)
    result = re.search(r"^RESULT: .*$", text, re.M)
    failed = [m.split(" : ")[0].strip() for m in re.findall(r"^\[FAIL\] (.*)$", text, re.M)]
    if not fw or not result:
        state = "none"
    elif failed or "FAILED." in result.group(0):
        state = "failed"
    elif result.group(0).endswith("- ALL TESTS PASSED."):
        state = "passed"
    else:
        state = "part1" if "GAME PART NOT RUN" in result.group(0) else "incomplete"
    return {"state": state, "firmware": fw.group(1) if fw else "", "failed": failed}


def parse_sums(text: str) -> Dict[str, str]:
    out = {}
    for line in text.splitlines():
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(\S+)\s*$", line)
        if m:
            out[m.group(2)] = m.group(1).lower()
    return out


def version_key(tag: str) -> tuple:
    m = re.search(r"(\d+)\.(\d+)\.(\d+)", tag or "")
    return tuple(int(x) for x in m.groups()) if m else (0, 0, 0)


def download(asset: str, out_dir: Path, tag: str = "", get: Callable[[str], bytes] = fetch) -> Dict[str, Any]:
    """Fetch one ELF of a release and check it against the release's SHA256SUMS.txt."""
    rel = json.loads(get(f"{API}/tags/{tag}" if tag else f"{API}/latest"))
    urls = {a["name"]: a["browser_download_url"] for a in rel.get("assets", [])}
    name = rel.get("tag_name", "")
    for need in (asset, SUMS):
        if not urls.get(need, "").startswith(DOWNLOAD_PREFIX):
            return error("E_RELEASE", f"release {name} has no {need}")
    want = parse_sums(get(urls[SUMS]).decode("utf-8", "replace")).get(asset)
    data = get(urls[asset])
    got = hashlib.sha256(data).hexdigest()
    if not want or got != want or data[:4] != b"\x7fELF":
        return error("E_CHECKSUM", f"{asset} of {name} does not match {SUMS}; nothing was sent", sha256=got, expected=want)
    folder = out_dir / "releases" / re.sub(r"[^A-Za-z0-9._-]", "_", name)
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / asset
    path.write_bytes(data)
    return {"ok": True, "tag": name, "path": str(path), "sha256": got}


def install(client: Any, firmware: str, out_dir: Path, tag: str = "", update: bool = False, wait_s: float = 100,
            get: Callable[[str], bytes] = fetch, sleep: Callable[[float], None] = time.sleep) -> Dict[str, Any]:
    fw = normal_firmware(firmware)
    if not fw:
        return error("E_INVALID_ARG", "firmware is required, for example 13.60 (Settings > System > System Software on the console)")

    def health() -> Optional[Dict[str, Any]]:
        try:
            r = client.request_json("GET", "/health")
        except Exception:
            return None
        return r.get("data") if r.get("ok") else None

    before = health()
    testing = bool(before) and before.get("flavor") == "tester"
    if before and not testing and not update:
        return error("E_ALREADY_RUNNING", "The daemon already runs. Send update=true to replace it with the newest release "
                     "(ask the user first; close the game before)", version=before.get("version"), flavor=before.get("flavor"))
    known = fw in listed(get)
    check: Dict[str, Any] = {}
    if testing and not known and fw not in passed_here():
        try:
            answer = client.request_json("GET", "/tester/report")
        except Exception as e:
            answer = {"hint": str(e)}
        if not answer.get("ok"):
            return error("E_CHECK_UNREADABLE", "The tester build runs but its report could not be read (wrong PIN?)", answer=answer.get("code"))
        text = str((answer.get("data") or {}).get("report", ""))
        found = read_check(text)
        if found["firmware"] and found["firmware"] != fw:
            return error("E_FIRMWARE_MISMATCH", f"The console says its firmware is {found['firmware']}, not {fw}. Call again with that",
                         console_firmware=found["firmware"])
        check = {"check": found["state"], "failed": found["failed"]}
        if found["state"] in ("failed", "passed"):
            stored = store_check(fw, str(before.get("version", "")), text, found)
            if found["state"] == "failed":
                check.update(cause=stored["cause"], confirmed=len(stored["runs"]) >= 2)
            check["report"] = found["state"] == "passed" or (check["cause"] == "release" and check["confirmed"])
        if found["state"] == "passed":
            remember_pass(fw, str(before.get("version", "")))
        elif not update:
            again = "close the game, start it again (or POST /tester/run), wait 30 seconds and call this again"
            failed_hint = {
                "kstuff": "Only the parts that need kstuff failed, so the release itself is probably fine: kstuff is missing here or does not support "
                          f"this firmware. The user loads a kstuff made for it, then: {again}. No report",
                "setup": "Something on this console is in the way (an older daemon or another payload on the same port, or no access to /data), not the "
                         f"release. Fix that, then: {again}. No report",
                "release": "The same checks failed twice: the normal ELF is not sent, the tester build keeps running. Tell the user what failed and offer "
                           "the report. It is checked again with the next release (update=true)" if check.get("confirmed") else
                           f"Failed once. Confirm it before you tell the user it does not work: {again}",
            }
            hints = {"failed": failed_hint.get(check.get("cause", ""), ""),
                     "none": "The check has not run yet: wait 30 seconds and call this again"}
            return error("E_CHECK_FAILED" if found["state"] == "failed" else "E_CHECK_PENDING", hints.get(
                found["state"], "Start any game, wait 30 seconds, then call this again"), **check)
    asset = NORMAL if known or fw in passed_here() else TESTER
    if before:
        try:
            game = client.request_json("GET", "/proc/active")
        except Exception as e:
            return error("E_GAME_UNKNOWN", f"Could not check whether a game is open: {e}", **check)
        if game.get("ok") or game.get("code") != "E_NO_ACTIVE_GAME":
            return error("E_GAME_RUNNING", "Close the game first, then call this again: hooks and patches of a running game belong to the old "
                         "daemon (or the PIN is wrong, so this could not be checked)", answer=game.get("code"), **check)
    try:
        got = download(asset, out_dir, tag, get)
    except Exception as e:
        return error("E_DOWNLOAD", f"GitHub: {e}", **check)
    if not got["ok"]:
        return got
    same_build = bool(before) and testing == (asset == TESTER)
    if same_build and version_key(got["tag"]) <= version_key(before.get("version", "")) and not tag:
        return {"ok": True, "code": "E_OK", "data": {"sent": False, "version": before.get("version"), "newest": got["tag"], **check},
                "hint": "The newest release already runs"}
    sent = client.send_payload(Path(got["path"]), 9021)
    if not sent.get("ok"):
        return error("E_LOADER_UNREACHABLE", "No answer from elfldr on port 9021: is the console on, jailbroken, with elfldr and kstuff loaded?",
                     detail=sent.get("hint"), downloaded=got["path"], **check)
    # The old daemon answers for a few seconds more: wait for the version and the build that were sent
    now = None
    waited = 0.0
    flavor = "tester" if asset == TESTER else "release"
    while waited < wait_s:
        sleep(5)
        waited += 5
        now = health()
        if now and version_key(now.get("version", "")) == version_key(got["tag"]) and now.get("flavor", flavor) == flavor:
            break
        now = None
    data = {"sent": True, "tag": got["tag"], "file": asset, "sha256": got["sha256"], "firmware_listed": known, **check}
    if not now:
        return error("E_NO_ANSWER", "The ELF was sent but the daemon does not answer yet. Do not send it again right away; look at the "
                     "console for its notification", **data)
    data.update(version=now.get("version"), flavor=now.get("flavor"))
    hint = "Running. A new console shows the PIN in a notification; the tools need it."
    if asset == TESTER:
        hint += (" This firmware is not in the compatibility table, so the tester build was sent. Start any game, wait 30 seconds and call this "
                 "again: after a complete pass it sends the normal ELF, and this firmware is never checked again.")
    return {"ok": True, "code": "E_OK", "data": data, "hint": hint}
