"""Download the newest published daemon, check it, and send the right build to the console (stdlib only).

Which build: the normal ELF on firmware 13.60 (the only one it was tested on), the tester ELF on every other one. The
firmware has to come from the user: nothing on the console answers before the daemon runs.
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
TESTED_FIRMWARES = ("13.60",)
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


def pick_asset(firmware: str) -> str:
    return NORMAL if firmware in TESTED_FIRMWARES else TESTER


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

    asset = pick_asset(fw)
    before = health()
    if before and not update:
        return error("E_ALREADY_RUNNING", "The daemon already runs. Send update=true to replace it with the newest release "
                     "(ask the user first; close the game before)", version=before.get("version"), flavor=before.get("flavor"))
    if before:
        try:
            game = client.request_json("GET", "/proc/active")
        except Exception as e:
            return error("E_GAME_UNKNOWN", f"Could not check whether a game is open: {e}")
        if game.get("ok") or game.get("code") != "E_NO_ACTIVE_GAME":
            return error("E_GAME_RUNNING", "Close the game first: hooks and patches of a running game belong to the old daemon "
                         "(or the PIN is wrong, so this could not be checked)", answer=game.get("code"))
    try:
        got = download(asset, out_dir, tag, get)
    except Exception as e:
        return error("E_DOWNLOAD", f"GitHub: {e}")
    if not got["ok"]:
        return got
    if before and version_key(got["tag"]) <= version_key(before.get("version", "")) and not tag:
        return {"ok": True, "code": "E_OK", "data": {"sent": False, "version": before.get("version"), "newest": got["tag"]},
                "hint": "The newest release already runs"}
    sent = client.send_payload(Path(got["path"]), 9021)
    if not sent.get("ok"):
        return error("E_LOADER_UNREACHABLE", "No answer from elfldr on port 9021: is the console on, jailbroken, with elfldr and kstuff loaded?",
                     detail=sent.get("hint"), downloaded=got["path"])
    # The old daemon answers for a few seconds more: wait for the version that was sent
    now = None
    waited = 0.0
    while waited < wait_s:
        sleep(5)
        waited += 5
        now = health()
        if now and version_key(now.get("version", "")) == version_key(got["tag"]):
            break
        now = None
    data = {"sent": True, "tag": got["tag"], "file": asset, "sha256": got["sha256"], "tested_on_this_firmware": fw in TESTED_FIRMWARES}
    if not now:
        return error("E_NO_ANSWER", "The ELF was sent but the daemon does not answer yet. Do not send it again right away; look at the "
                     "console for its notification", **data)
    data.update(version=now.get("version"), flavor=now.get("flavor"))
    hint = "Running. A new console shows the PIN in a notification; the tools need it."
    if asset == TESTER:
        hint += " Tester build: start any game and wait 30 seconds, then read GET /tester/report."
    return {"ok": True, "code": "E_OK", "data": data, "hint": hint}
