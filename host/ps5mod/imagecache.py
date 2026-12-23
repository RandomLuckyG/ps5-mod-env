"""Large executable images: dump once, cache on the PC, scan there (LIMITATIONS.md item 1).

A live AOB scan of a big image goes through the kernel memory path and can hang the console. Here the image is
dumped once over the binary port (`DUMP_EBOOT`), cached by title id + version + image size, and every later scan runs
on the PC. Only the found addresses are checked on the console with one 16-byte `/mem/read`.

    python -m ps5mod.imagecache scan --host <IP> --pin <PIN> "48 8B ?? ?? 89" [--verify]

Status: PC work only. The dump itself and the verification read have not been run through this module on a console.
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
    if meta.get("size") != img_p.stat().st_size or meta.get("sha256") != _sha256(img_p):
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
    meta = {
        "title_id": info.get("title_id"), "app_ver": info.get("app_ver"), "image_base": info.get("image_base"),
        "image_size": info.get("image_size"), "size": img_p.stat().st_size, "sha256": _sha256(img_p),
        "dumped_at": int(time.time()),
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


def scan_active(client: PS5Client, pattern: str, verify: bool = False, max_hits: int = MAX_HITS) -> Dict[str, Any]:
    info = (client.request_json("GET", "/proc/active") or {}).get("data") or {}
    if not info.get("title_id"):
        return {"ok": False, "code": "E_NO_ACTIVE_GAME", "hint": "start the game first (only one game may run)"}
    t0 = time.time()
    was_cached = cached_image(info) is not None
    img = ensure_image(client, info)
    base = int(str(info.get("image_base", "0x0")), 16)
    hits = scan_image(img, pattern, max_hits)
    rows = []
    for off in hits:
        row: Dict[str, Any] = {"offset": hex(off), "address": hex(base + off)}
        if verify:
            row["verified_live"] = verify_hit(client, base + off, pattern)
        rows.append(row)
    return {"ok": True, "title_id": info["title_id"], "app_ver": info.get("app_ver"), "cache_key": cache_key(info),
            "from_cache": was_cached, "image": str(img), "image_bytes": img.stat().st_size,
            "seconds": round(time.time() - t0, 2), "hits": rows, "truncated": len(hits) >= max_hits}


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sc = sub.add_parser("scan", help="scan the running game's image (dumped once, cached)")
    sc.add_argument("pattern", help='hex bytes, e.g. "48 8B ?? ?? 89"')
    sc.add_argument("--host", default=os.environ.get("PS5_HOST", ""))
    sc.add_argument("--pin", default=os.environ.get("PS5_PIN", ""))
    sc.add_argument("--verify", action="store_true", help="check each hit with one /mem/read on the console")
    sc.add_argument("--max-hits", type=int, default=MAX_HITS)
    a = ap.parse_args(argv)
    if not a.host or not a.pin:
        print("host and PIN are read from --host/--pin or PS5_HOST/PS5_PIN (never stored)", file=sys.stderr)
        return 2
    res = scan_active(PS5Client(a.host, a.pin), a.pattern, a.verify, a.max_hits)
    print(json.dumps(res, indent=2))
    return 0 if res.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(main())
