"""Large executable images: dump once, cache on the PC, scan there (LIMITATIONS.md item 1).

A live AOB scan of a big image goes through the kernel memory path and can hang the console. Here the image is
dumped once over the binary port (`DUMP_EBOOT`), cached by title id + version + image size, and every later scan runs
on the PC. Only the found addresses are checked on the console with one 16-byte `/mem/read`.

    python -m ps5mod.imagecache scan --host <IP> --pin <PIN> "48 8B ?? ?? 89" [--verify]

Code vs data: the writable, non-executable part of an image changes while the game runs, so two dumps are not
byte-identical there. The dump records those ranges from the VM map, hashes only the STABLE rest, and a scan returns
hits in the stable part by default; hits in the volatile part are only returned with `--include-data` and are marked
`snapshot` (the live value may differ).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Optional

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from ps5mod.client import CACHE_DIR, PS5Client  # noqa: E402

IMAGE_CACHE = CACHE_DIR / "images"
MAX_HITS = 64


def _safe(text: str) -> str:
    return re.sub(r"[^A-Za-z0-9._-]", "_", text or "unknown")


def cache_key(info: Dict[str, Any]) -> str:
    """Title id + version + image size: a patch changes at least one of them."""
    return f"{_safe(info.get('title_id', ''))}_{_safe(info.get('app_ver', '') or 'nover')}_{int(info.get('image_size', 0))}"


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def volatile_ranges(vmas: List[Dict[str, Any]], base: int, size: int) -> List[List[int]]:
    """[start, end) offsets (from the image base) of the mappings inside the image that are writable and NOT executable.

    Those are data/bss/heap-like parts that change while the game runs. A mapping that is both writable and executable
    (Stormboy maps its code and data as one RWX block) cannot be split by protection, so it counts as code; it was
    byte-identical in two dumps, and if it ever changes the cache hash no longer matches and the image is dumped again.
    """
    out: List[List[int]] = []
    for v in vmas:
        try:
            a, b, prot = int(str(v["start"]), 16), int(str(v["end"]), 16), int(v.get("prot", 0))
        except (KeyError, ValueError):
            continue
        if not (prot & 2) or (prot & 4):
            continue
        lo, hi = max(a, base) - base, min(b, base + size) - base
        if lo < hi:
            out.append([lo, hi])
    out.sort()
    merged: List[List[int]] = []
    for lo, hi in out:
        if merged and lo <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], hi)
        else:
            merged.append([lo, hi])
    return merged


def in_ranges(offset: int, ranges: List[List[int]]) -> bool:
    return any(lo <= offset < hi for lo, hi in ranges)


def stable_sha256(path: Path, ranges: List[List[int]]) -> str:
    """Hash of the dump with the writable ranges left out."""
    h = hashlib.sha256()
    pos = 0
    with open(path, "rb") as fh:
        for lo, hi in ranges + [[path.stat().st_size, path.stat().st_size]]:
            lo = min(lo, path.stat().st_size)
            if lo > pos:
                fh.seek(pos)
                left = lo - pos
                while left > 0:
                    chunk = fh.read(min(left, 1 << 20))
                    if not chunk:
                        break
                    h.update(chunk)
                    left -= len(chunk)
            pos = max(pos, hi)
    return h.hexdigest()


def cached_image(info: Dict[str, Any]) -> Optional[Path]:
    """The cached dump if it is complete and its hash still matches; otherwise None (the caller dumps again)."""
    key = cache_key(info)
    meta_p, img_p = IMAGE_CACHE / (key + ".json"), IMAGE_CACHE / (key + ".bin")   # not with_suffix: versions contain dots
    if not (meta_p.exists() and img_p.exists()):
        return None
    try:
        meta = json.loads(meta_p.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if meta.get("size") != img_p.stat().st_size:
        return None
    if "stable_sha256" in meta:   # new format: only the non-writable part has to match
        if meta["stable_sha256"] != stable_sha256(img_p, meta.get("volatile", [])):
            return None
    elif meta.get("sha256") != _sha256(img_p):   # older cache entry
        return None
    return img_p


def ensure_image(client: PS5Client, info: Dict[str, Any]) -> Path:
    """Return the cached image for this title + version, dumping it from the running game on first use."""
    hit = cached_image(info)
    if hit:
        return hit
    IMAGE_CACHE.mkdir(parents=True, exist_ok=True)
    key = cache_key(info)
    img_p, meta_p = IMAGE_CACHE / (key + ".bin"), IMAGE_CACHE / (key + ".json")
    meta_p.unlink(missing_ok=True)
    client.dump_eboot(pid=int(info.get("pid", 0)) or None, out_path=img_p)
    base = int(str(info.get("image_base", "0x0")), 16)
    vm = client.request_json("GET", f"/proc/vmmap?pid={int(info.get('pid', 0))}") if info.get("pid") else {}
    ranges = volatile_ranges((vm.get("data") or {}).get("vmas") or [], base, img_p.stat().st_size)
    meta = {
        "title_id": info.get("title_id"), "app_ver": info.get("app_ver"), "image_base": info.get("image_base"),
        "image_size": info.get("image_size"), "size": img_p.stat().st_size, "sha256": _sha256(img_p),
        "volatile": ranges, "stable_sha256": stable_sha256(img_p, ranges), "dumped_at": int(time.time()),
    }
    meta_p.write_text(json.dumps(meta, indent=2), encoding="utf-8")
    return img_p


def compile_pattern(text: str) -> re.Pattern[bytes]:
    """`48 8B ?? 89` (hex bytes, `?` or `??` = any byte) to a byte regex."""
    parts = text.split()
    if not parts:
        raise ValueError("empty pattern")
    out = b""
    for p in parts:
        if p in ("?", "??"):
            out += b"."
        elif re.fullmatch(r"[0-9A-Fa-f]{2}", p):
            out += re.escape(bytes([int(p, 16)]))
        else:
            raise ValueError(f"bad pattern byte: {p!r}")
    return re.compile(out, re.DOTALL)


def scan_image(path: Path, pattern: str, max_hits: int = MAX_HITS) -> List[int]:
    """Offsets (from the start of the dump = the image base) of every match, overlapping ones included."""
    rx = compile_pattern(pattern)
    data = path.read_bytes()
    hits: List[int] = []
    pos = 0
    while len(hits) < max_hits:
        m = rx.search(data, pos)
        if not m:
            break
        hits.append(m.start())
        pos = m.start() + 1
    return hits


def verify_hit(client: PS5Client, address: int, pattern: str) -> bool:
    """One 16-byte read on the console: does the live memory still match the pattern at this address?"""
    need = len(pattern.split())
    r = client.request_json("POST", "/mem/read", {"addr": hex(address), "size": max(16, need)})
    hexs = (r.get("data") or {}).get("hex", "")
    if not r.get("ok") or not hexs:
        return False
    return compile_pattern(pattern).match(bytes.fromhex(hexs)) is not None


def cached_meta(info: Dict[str, Any]) -> Dict[str, Any]:
    try:
        return json.loads((IMAGE_CACHE / (cache_key(info) + ".json")).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def scan_active(client: PS5Client, pattern: str, verify: bool = False, max_hits: int = MAX_HITS,
                include_data: bool = False) -> Dict[str, Any]:
    info = (client.request_json("GET", "/proc/active") or {}).get("data") or {}
    if not info.get("title_id"):
        return {"ok": False, "code": "E_NO_ACTIVE_GAME", "hint": "start the game first (only one game may run)"}
    t0 = time.time()
    was_cached = cached_image(info) is not None
    img = ensure_image(client, info)
    base = int(str(info.get("image_base", "0x0")), 16)
    ranges = cached_meta(info).get("volatile", [])
    hits = scan_image(img, pattern, max_hits * 4 if not include_data else max_hits)
    rows = []
    skipped_data = 0
    for off in hits:
        is_data = in_ranges(off, ranges)
        if is_data and not include_data:
            skipped_data += 1
            continue
        if len(rows) >= max_hits:
            break
        row: Dict[str, Any] = {"offset": hex(off), "address": hex(base + off), "region": "data" if is_data else "code"}
        if is_data:
            row["snapshot"] = True   # volatile memory: the live value may have changed since the dump
        if verify:
            row["verified_live"] = verify_hit(client, base + off, pattern)
        rows.append(row)
    return {"ok": True, "title_id": info["title_id"], "app_ver": info.get("app_ver"), "cache_key": cache_key(info),
            "from_cache": was_cached, "image": str(img), "image_bytes": img.stat().st_size,
            "seconds": round(time.time() - t0, 2), "hits": rows, "truncated": len(rows) >= max_hits,
            "volatile_ranges": len(ranges), "skipped_data_hits": skipped_data}


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sc = sub.add_parser("scan", help="scan the running game's image (dumped once, cached)")
    sc.add_argument("pattern", help='hex bytes, e.g. "48 8B ?? ?? 89"')
    sc.add_argument("--host", default=os.environ.get("PS5_HOST", ""))
    sc.add_argument("--pin", default=os.environ.get("PS5_PIN", ""))
    sc.add_argument("--verify", action="store_true", help="check each hit with one /mem/read on the console")
    sc.add_argument("--max-hits", type=int, default=MAX_HITS)
    sc.add_argument("--include-data", action="store_true", help="also return hits in volatile memory (snapshot values)")
    a = ap.parse_args(argv)
    if not a.host or not a.pin:
        print("host and PIN are read from --host/--pin or PS5_HOST/PS5_PIN (never stored)", file=sys.stderr)
        return 2
    res = scan_active(PS5Client(a.host, a.pin), a.pattern, a.verify, a.max_hits, a.include_data)
    print(json.dumps(res, indent=2))
    return 0 if res.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
