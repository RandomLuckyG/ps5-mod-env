"""Port an XML patch file (PS Patch System / GoldHEN format) from one game version to another.

Address is a link-time VA; image offset = Address - ImageBase (default 0x400000). The dumps are expected to start at
the image base (what GET :9501 DUMP_EBOOT returns). Output keeps the file's text; only Address/AppVer change.

Safety by construction:
* a block whose lines ALL relocate gets the new AppVer, so the daemon applies it to the new version;
* a block with any line not relocated keeps the OLD AppVer, so the daemon will not apply it to the new version, and
  the failed lines are kept as comments with the reason;
* `mask` / `mask_jump32` lines carry a pattern instead of an address: they are only CHECKED against the new image
  (exactly one match is required for "ok"), never rewritten.
"""
import re
from typing import Any, Dict, List, Optional

from .matcher import NewIndex, port_site
from .x86mask import to_regex

_ATTR = re.compile(r'([A-Za-z_][\w]*)\s*=\s*"([^"]*)"')
_META = re.compile(r"<Metadata\b([^>]*)>(.*?)</Metadata>", re.DOTALL)
_LINE = re.compile(r"<(?:Line|PatchLine)\b[^>]*?/>", re.DOTALL)


def _attrs(tag: str) -> Dict[str, str]:
    return {k: v for k, v in _ATTR.findall(tag)}


def _num(s: str) -> Optional[int]:
    s = s.strip()
    try:
        if s.startswith("$"):
            return int(s[1:], 16)
        return int(s, 16) if s.lower().startswith("0x") else int(s, 10)
    except ValueError:
        return None


def line_length(attrs: Dict[str, str]) -> Optional[int]:
    """Number of bytes the line writes (needed to know how much of the old image is the site)."""
    t = attrs.get("Type", "bytes").lower()
    v = attrs.get("Value", "")
    fixed = {"byte": 1, "bytes16": 2, "bytes32": 4, "bytes64": 8, "float32": 4, "float64": 8}
    if t in fixed:
        return fixed[t]
    if t == "bytes":
        h = re.sub(r"[\s,]", "", v)
        if h[:2].lower() == "0x":
            h = h[2:]
        return len(h) // 2 if h and len(h) % 2 == 0 and re.fullmatch(r"[0-9A-Fa-f]+", h) else None
    if t == "utf8":
        return len(v) or None
    if t == "utf16":
        return len(v) * 2 or None
    if t == "mask_jump32":
        n = _num(attrs.get("Size", "5"))
        return n if n and n >= 5 else None
    return None


def _count_pattern(new: bytes, pattern: str) -> int:
    toks = pattern.replace(",", " ").split()
    pat, wild = bytearray(), []
    for t in toks:
        if t in ("?", "??", "*"):
            pat.append(0)
            wild.append(True)
        elif re.fullmatch(r"[0-9A-Fa-f]{2}", t):
            pat.append(int(t, 16))
            wild.append(False)
        else:
            return -1
    if not pat:
        return -1
    n = 0
    for _ in to_regex(bytes(pat), wild).finditer(new):
        n += 1
        if n >= 2:
            break
    return n


def port_xml(old: bytes, new: bytes, xml: str, new_app_ver: str = "", old_base: int = 0x400000,
             new_base: Optional[int] = None, min_confidence: float = 0.8) -> Dict[str, Any]:
    index = NewIndex(new)
    report: List[Dict[str, Any]] = []
    out: List[str] = []
    last = 0
    for m in _META.finditer(xml):
        mattrs = _attrs(m.group(1))
        base = _num(mattrs.get("ImageBase", "")) or old_base
        nbase = new_base if new_base is not None else base
        body = m.group(2)
        body_start = m.start(2)
        edits = []  # (start, end, replacement) relative to xml
        lines = []
        ok_lines = bad_lines = 0
        for lm in _LINE.finditer(body):
            tag = lm.group(0)
            a = _attrs(tag)
            t = a.get("Type", "bytes").lower()
            item: Dict[str, Any] = {"type": t, "address": a.get("Address", "")}
            if t in ("mask", "mask_jump32"):
                n = _count_pattern(new, a.get("Address", ""))
                item["status"] = "ok" if n == 1 else "unresolved"
                item["reason"] = {1: "pattern matches exactly once in the new image", 0: "pattern not found in the new image",
                                  -1: "bad pattern"}.get(n, "pattern matches more than once in the new image")
                item["kind"] = "pattern-check"
            else:
                addr, ln = _num(a.get("Address", "")), line_length(a)
                if addr is None or ln is None or addr < base:
                    item.update(status="unresolved", reason="cannot read Address/Value of this line")
                else:
                    r = port_site(old, new, addr - base, ln, index, min_confidence)
                    item.update(status=r["status"], confidence=r.get("confidence"), method=r.get("method"),
                                evidence=r.get("evidence", []), reason=r.get("reason", ""), old_off=r["old_off"])
                    if r["status"] == "relocated":
                        item["new_address"] = hex(nbase + r["new_off"])
                        item["moved_by"] = r["new_off"] - r["old_off"]
            lines.append(item)
            if item["status"] in ("relocated", "ok"):
                ok_lines += 1
                if item["status"] == "relocated":
                    new_addr = item["new_address"]
                    edits.append((body_start + lm.start(), body_start + lm.end(),
                                  re.sub(r'(Address\s*=\s*")[^"]*(")', lambda mm, v=new_addr: mm.group(1) + v + mm.group(2),
                                         tag, count=1)))
            else:
                bad_lines += 1
                safe = tag.replace("--", "- -")
                edits.append((body_start + lm.start(), body_start + lm.end(),
                              f"<!-- NOT PORTED ({item['status']}: {item.get('reason', '')}): {safe} -->"))
        complete = bad_lines == 0 and ok_lines > 0
        head_edit = None
        if new_app_ver and complete and "AppVer" in mattrs:
            head_edit = (m.start(1), m.end(1), re.sub(r'(AppVer\s*=\s*")[^"]*(")', lambda mm: mm.group(1) + new_app_ver + mm.group(2),
                                                      m.group(1), count=1))
        all_edits = ([head_edit] if head_edit else []) + edits
        out.append(xml[last:m.start()])
        seg_start = m.start()
        seg = xml[m.start():m.end()]
        for s, e, rep in sorted(all_edits, key=lambda x: -x[0]):
            seg = seg[: s - seg_start] + rep + seg[e - seg_start:]
        out.append(seg)
        last = m.end()
        report.append({"name": mattrs.get("Name", ""), "app_ver_old": mattrs.get("AppVer", ""),
                       "app_ver_new": new_app_ver if (complete and new_app_ver) else mattrs.get("AppVer", ""),
                       "complete": complete, "lines_ok": ok_lines, "lines_not_ported": bad_lines, "lines": lines})
    out.append(xml[last:])
    return {"xml": "".join(out), "blocks": report,
            "summary": {"blocks": len(report), "blocks_complete": sum(1 for b in report if b["complete"]),
                        "lines_ok": sum(b["lines_ok"] for b in report),
                        "lines_not_ported": sum(b["lines_not_ported"] for b in report)}}
