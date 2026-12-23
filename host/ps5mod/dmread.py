"""Small reads of direct-memory (DEVICE) pages from INSIDE the game (limitation 3).

The daemon's kernel copy refuses DEVICE mappings because a stalled copy can wedge the daemon. This module instead
injects the read-only `dmread` plugin, which reads the bytes in its own game thread. Rules enforced here, before
anything touches the console:

* the address range must lie inside ONE mapping of the game's VM map, of type DEVICE (4) only (PHYS/SG/MGTDEVICE stay
  refused), with the read bit set;
* at most 4096 bytes per read, and the offset+length may not run over the end of the mapping;
* a timeout (default 8 s, at most 30 s). On a timeout nothing is retried: the game is left as it is and the caller must
  decide (a stalled game thread only ends when the game is closed).
"""
from __future__ import annotations

import re
import time
from pathlib import Path
from typing import Any, Dict, List, Optional

MAX_READ = 4096
MAX_TIMEOUT_S = 30.0
MAX_RANGE = 1 << 20          # one bulk call: at most 1 MiB, in 4 KB requests
MAX_RANGE_SECONDS = 180.0    # and at most this long overall
TYPE_DEVICE = 4
PROT_READ = 1
REQ_PATH = "/data/ps5_mod_env/plugin_logs/dmread.req"
BIN_PATH = "/data/ps5_mod_env/plugin_logs/dmread.bin"
DONE_PATH = "/data/ps5_mod_env/plugin_logs/dmread.done"
READY_PATH = "/data/ps5_mod_env/plugin_logs/dmread.ready"
STOP_PATH = "/data/ps5_mod_env/plugin_logs/dmread.stop"
PLUGIN_REMOTE = "/data/ps5_mod_env/plugins/dmread.sprx"


class DirectReadRefused(Exception):
    """The request was refused before anything was sent to the console."""


class DirectReadFailed(Exception):
    """The plugin reported an error or did not answer in time."""


def _int(v: Any) -> int:
    return int(v, 16) if isinstance(v, str) and v.lower().startswith("0x") else int(v)


def check_request(vmas: List[Dict[str, Any]], addr: int, length: int) -> Dict[str, Any]:
    """Return the mapping that contains the range, or raise DirectReadRefused."""
    if length < 1 or length > MAX_READ:
        raise DirectReadRefused(f"length must be 1..{MAX_READ}")
    if addr < 0 or addr + length > (1 << 64):
        raise DirectReadRefused("address out of range")
    for v in vmas:
        start, end = _int(v["start"]), _int(v["end"])
        if start <= addr < end:
            if addr + length > end:
                raise DirectReadRefused("the range runs past the end of the mapping (one mapping only)")
            if int(v.get("type", -1)) != TYPE_DEVICE:
                raise DirectReadRefused(f"mapping type {v.get('type')} is not DEVICE (4); use /mem/read for normal memory")
            if not (int(v.get("prot", 0)) & PROT_READ):
                raise DirectReadRefused(f"mapping is not readable (prot={v.get('prot')})")
            return v
    raise DirectReadRefused("the address is not inside any mapping of the game")


def parse_done(text: str) -> Dict[str, Any]:
    m = re.fullmatch(r"OK (\d+) ([0-9a-f]+) (\d+)\s*", text)
    if m:
        return {"ok": True, "id": int(m.group(1)), "addr": int(m.group(2), 16), "len": int(m.group(3))}
    m = re.fullmatch(r"ERR (\d+) (.*?)\s*", text, re.S)
    if m:
        return {"ok": False, "id": int(m.group(1)), "error": m.group(2)}
    raise DirectReadFailed(f"unrecognised answer from the plugin: {text!r}")


def _ensure_plugin(client: Any, pid: int, plugin: Path) -> None:
    """Inject the plugin once per game run: dmread.ready holds the pid of the game it serves."""
    st, body = client.request_raw("GET", "/fs", params={"path": READY_PATH})
    if st == 200 and body.strip() == str(pid).encode():
        return
    inj = client.upload_and_inject_sprx(plugin, PLUGIN_REMOTE, pid, manual_map=True)
    if not inj.get("ok"):
        raise DirectReadFailed(f"plugin injection failed: {inj}")
    for _ in range(20):
        time.sleep(0.25)
        st, body = client.request_raw("GET", "/fs", params={"path": READY_PATH})
        if st == 200 and body.strip() == str(pid).encode():
            return
    raise DirectReadFailed("the plugin was injected but did not report ready")


def stop_plugin(client: Any) -> None:
    """Ask the plugin thread to end (it deletes dmread.ready and dmread.stop itself)."""
    client.request_raw("PUT", "/fs", raw_body=b"stop\n", params={"path": STOP_PATH})


def read_direct(client: Any, pid: int, addr: int, length: int, plugin: Optional[Path] = None,
                timeout_s: float = 8.0) -> bytes:
    """Read `length` bytes at `addr` of game `pid` from inside the game. Raises DirectReadRefused / DirectReadFailed."""
    vm = client.request_json("GET", f"/proc/vmmap?pid={pid}")
    vmas = (vm.get("data") or {}).get("vmas") or []
    check_request(vmas, addr, length)
    timeout_s = max(1.0, min(float(timeout_s), MAX_TIMEOUT_S))
    plugin = plugin or Path(__file__).resolve().parents[2] / "sdk" / "build" / "dmread.sprx"
    _ensure_plugin(client, pid, plugin)
    req_id = int(time.time() * 1000) % 1_000_000_000   # answers carry the id: an old answer is never taken for this one
    st, body = client.request_raw("PUT", "/fs", raw_body=f"{req_id} {addr:x} {length}\n".encode(), params={"path": REQ_PATH})
    if st != 200:
        raise DirectReadFailed(f"could not write the request file (HTTP {st}): {body[:200]!r}")
    deadline = time.monotonic() + timeout_s
    text = ""
    while time.monotonic() < deadline:
        st, body = client.request_raw("GET", "/fs", params={"path": DONE_PATH})
        if st == 200 and body.strip():
            cand = body.decode("ascii", "replace")
            if re.match(rf"(OK|ERR) {req_id}\b", cand):
                text = cand
                break
        time.sleep(0.25)
    if not text:
        raise DirectReadFailed(f"no answer within {timeout_s:.0f} s (the read may be stalled; nothing was retried)")
    res = parse_done(text)
    if not res["ok"]:
        raise DirectReadFailed(res["error"])
    st, data = client.request_raw("GET", "/fs", params={"path": BIN_PATH})
    if st != 200 or len(data) != length:
        raise DirectReadFailed(f"result file wrong (HTTP {st}, {len(data)} bytes, wanted {length})")
    return data


def read_direct_range(client: Any, pid: int, addr: int, length: int, plugin: Optional[Path] = None,
                      chunk_timeout_s: float = 8.0, total_timeout_s: float = MAX_RANGE_SECONDS) -> bytes:
    """Bulk read: `length` bytes (at most MAX_RANGE) as consecutive <= 4 KB in-game reads.

    The whole range must lie inside ONE DEVICE mapping (checked first, before the first request). It stops at the first
    refused/failed chunk or when the overall time is used up, and raises with the number of bytes read so far; nothing is
    retried. Bytes are returned only if the full range was read.
    """
    if length < 1 or length > MAX_RANGE:
        raise DirectReadRefused(f"length must be 1..{MAX_RANGE}")
    vm = client.request_json("GET", f"/proc/vmmap?pid={pid}")
    vmas = (vm.get("data") or {}).get("vmas") or []
    for start in range(addr, addr + length, MAX_READ):          # every chunk is checked against the map up front
        check_request(vmas, start, min(MAX_READ, addr + length - start))
    out = bytearray()
    deadline = time.monotonic() + max(1.0, min(float(total_timeout_s), MAX_RANGE_SECONDS))
    while len(out) < length:
        if time.monotonic() > deadline:
            raise DirectReadFailed(f"bulk read ran out of time after {len(out)} of {length} bytes")
        n = min(MAX_READ, length - len(out))
        try:
            out += read_direct(client, pid, addr + len(out), n, plugin, chunk_timeout_s)
        except (DirectReadFailed, DirectReadRefused) as e:
            raise DirectReadFailed(f"bulk read stopped after {len(out)} of {length} bytes: {e}") from e
    return bytes(out)
