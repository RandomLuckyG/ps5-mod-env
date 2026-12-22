"""Relocates one patch site from an old executable image to a new one.

Order of evidence (strongest first): unique masked signature, string cross-reference vote, anchor vote.
Anything below `min_confidence` is returned as "candidate" (for a human) or "unresolved"; it is never reported as
relocated. A wrong relocation is worse than a missed one, so every branch ends in a check of the patch bytes.
"""
import re
from typing import Any, Dict, List, Optional, Tuple

from .x86mask import code_mask, rip_targets, to_regex

CONTEXTS = [(0, 0), (6, 6), (12, 12), (24, 24), (48, 48), (96, 96)]
MIN_STRING = 6


def _printable_cstr(img: bytes, off: int) -> Optional[bytes]:
    if off < 0 or off >= len(img):
        return None
    end = img.find(b"\x00", off, off + 240)
    if end < 0 or end - off < MIN_STRING:
        return None
    s = img[off:end]
    if all(0x20 <= c < 0x7F or c in (9, 10) for c in s):
        return s
    return None


class NewIndex:
    """Lazy per-image index of LEA reg,[rip+disp32] references (target offset -> LEA offsets)."""

    _LEA = re.compile(rb"[\x48\x4C][\x8D][\x05\x0D\x15\x1D\x25\x2D\x35\x3D]", re.DOTALL)

    def __init__(self, img: bytes):
        self.img = img
        self._xrefs: Optional[Dict[int, List[int]]] = None

    def xrefs(self) -> Dict[int, List[int]]:
        if self._xrefs is None:
            import struct
            d: Dict[int, List[int]] = {}
            n = len(self.img)
            for m in self._LEA.finditer(self.img):
                p = m.start()
                if p + 7 > n:
                    continue
                disp = struct.unpack_from("<i", self.img, p + 3)[0]
                d.setdefault(p + 7 + disp, []).append(p)
            self._xrefs = d
        return self._xrefs

    def find_string(self, s: bytes) -> List[int]:
        hits, pos = [], 0
        needle = s + b"\x00"
        while len(hits) < 3:
            p = self.img.find(needle, pos)
            if p < 0:
                break
            if p == 0 or self.img[p - 1] == 0:
                hits.append(p)
            pos = p + 1
        return hits


ANCHOR_HIT_CAP = 20000


def _find(img: bytes, pattern: bytes, wild: List[bool], limit: int = 3) -> List[int]:
    """Offsets where the masked pattern matches. Uses the longest fixed run as a bytes.find anchor (memchr-fast);
    falls back to a regex scan when the pattern has no fixed run of 4 bytes. Returns [-1, -1, -1] when the anchor is
    so common that uniqueness cannot be established cheaply (callers treat 2+ results as "ambiguous")."""
    best_s = best_l = i = 0
    while i < len(pattern):
        if wild[i]:
            i += 1
            continue
        j = i
        while j < len(pattern) and not wild[j]:
            j += 1
        if j - i > best_l:
            best_s, best_l = i, j - i
        i = j
    if best_l < 4:
        out = []
        for m in to_regex(pattern, wild).finditer(img):
            out.append(m.start())
            if len(out) >= limit:
                break
        return out
    anchor = pattern[best_s:best_s + best_l]
    out, pos, seen = [], 0, 0
    n = len(pattern)
    while True:
        p = img.find(anchor, pos)
        if p < 0:
            return out
        pos = p + 1
        seen += 1
        if seen > ANCHOR_HIT_CAP:
            return [-1] * limit
        start = p - best_s
        if start < 0 or start + n > len(img):
            continue
        ok = True
        for k in range(n):
            if not wild[k] and img[start + k] != pattern[k]:
                ok = False
                break
        if ok:
            out.append(start)
            if len(out) >= limit:
                return out


def _window(old: bytes, off: int, length: int, span: int) -> Tuple[int, bytes, List[bool]]:
    ws = max(0, off - span)
    we = min(len(old), off + length + span)
    pre = max(0, ws - 16)
    wild = code_mask(old[pre:we])[ws - pre:]
    return ws, old[ws:we], wild


def _ratio(old: bytes, off: int, length: int, new: bytes, cand: int, span: int) -> float:
    """Share of non-wildcard bytes of the old window that equal the new bytes at the aligned candidate.
    0.0 when the patch bytes themselves differ (that site is not the same code)."""
    ws, win, wild = _window(old, off, length, span)
    start = cand - (off - ws)
    if start < 0 or start + len(win) > len(new):
        return 0.0
    same = tot = 0
    for i, (c, w) in enumerate(zip(win, wild)):
        if w:
            continue
        in_patch = off <= ws + i < off + length
        tot += 1
        if new[start + i] == c:
            same += 1
        elif in_patch:
            return 0.0
    return same / tot if tot else 0.0


def port_site(old: bytes, new: bytes, off: int, length: int, index: Optional[NewIndex] = None,
              min_confidence: float = 0.8) -> Dict[str, Any]:
    """Find the site `old[off:off+length]` in `new`. Offsets are image offsets (VA - image base)."""
    res: Dict[str, Any] = {"old_off": off, "length": length, "status": "unresolved", "evidence": []}
    ev: List[str] = res["evidence"]
    if length <= 0 or off < 0 or off + length > len(old):
        res["reason"] = "site outside the old image"
        return res
    index = index or NewIndex(new)

    # 1. masked signature: grow the context while the match stays unique at the same place. The last unique level
    #    sets the confidence (more fixed bytes that still agree = stronger). A window with almost no information
    #    (all NOPs, zero padding) is never accepted on its own.
    ambiguous_hits: List[int] = []
    saw_ambiguous = False
    sig: Optional[Tuple[int, float, str]] = None
    for before, _after in CONTEXTS:
        ws, win, wild = _window(old, off, length, before)
        hits = _find(new, win, wild)
        fixed = [c for c, w in zip(win, wild) if not w]
        if not hits:
            ev.append(f"signature with +-{before} context: no match (code changed around the site)")
            break
        if len(hits) == 1 and len(fixed) >= 5 and len(set(fixed)) >= 4:
            where = hits[0] + (off - ws)
            if sig is not None and sig[0] != where:
                sig = None
                ev.append("larger context points elsewhere: conflicting evidence")
                res["reason"] = "conflicting signature evidence"
                return res
            sig = (where, round(min(0.97, 0.55 + 0.03 * len(fixed)), 3), f"unique masked signature, +-{before} context, {len(fixed)} fixed bytes")
            continue
        if len(hits) > 1:
            saw_ambiguous = True
            ambiguous_hits = [h + (off - ws) for h in hits if h >= 0]
            ev.append(f"signature with +-{before} context: {len(hits)}+ matches")
        else:
            ev.append(f"signature with +-{before} context: too little information ({len(fixed)} fixed bytes)")

    if sig is not None:
        where, conf, why = sig
        ev.append(why)
        res.update(new_off=where, confidence=conf, method="signature")
        if conf >= min_confidence:
            return _finish(res, min_confidence)

    cands: Dict[int, Tuple[float, str, str]] = {}  # new_off -> (confidence, method, evidence)

    # 2. string cross-reference vote
    ws, win, wild = _window(old, off, length, 512)
    targets = rip_targets(old[ws:ws + len(win)], ws)
    votes: Dict[int, List[str]] = {}
    for lea_pos, tgt in targets.items():
        s = _printable_cstr(old, tgt)
        if s is None:
            continue
        lea_pos -= 3  # opcode start of the LEA (REX 8D modrm disp32)
        if lea_pos < 0 or old[lea_pos] not in (0x48, 0x4C) or old[lea_pos + 1] != 0x8D:
            continue  # not a LEA: the new-image index only holds LEAs
        new_strs = index.find_string(s)
        if len(new_strs) != 1:
            continue
        for q in index.xrefs().get(new_strs[0], []):
            cand = q + (off - lea_pos)
            votes.setdefault(cand, []).append(s[:24].decode("ascii", "replace"))
    for cand, strs in votes.items():
        r = _ratio(old, off, length, new, cand, 48)
        if r >= 0.85:
            cands[cand] = (round(0.9 * r, 3), "string-xref", f"string(s) {sorted(set(strs))} referenced near the site; window match {r:.2f}")

    # 3. anchor vote (distinct unmasked byte runs found in the new image)
    ws, win, wild = _window(old, off, length, 96)
    runs, i = [], 0
    while i < len(win):
        if wild[i]:
            i += 1
            continue
        j = i
        while j < len(win) and not wild[j]:
            j += 1
        if j - i >= 8:
            runs.append((i, win[i:j][:16]))
        i = j
    anchor_votes: Dict[int, int] = {}
    for rel, run in runs[:8]:
        pos, hits = 0, []
        while len(hits) <= 20:
            p = new.find(run, pos)
            if p < 0:
                break
            hits.append(p)
            pos = p + 1
        if not hits or len(hits) > 20:
            continue
        for p in hits:
            anchor_votes[p - rel + (off - ws)] = anchor_votes.get(p - rel + (off - ws), 0) + 1
    for cand, v in anchor_votes.items():
        if v < 2:
            continue
        r = _ratio(old, off, length, new, cand, 96)
        if r >= 0.85:
            c = round(0.8 * r, 3)
            if cand not in cands or cands[cand][0] < c:
                cands[cand] = (c, "anchor-vote", f"{v} anchors agree; window match {r:.2f}")

    if sig is not None:  # weak but unique signature: independent evidence must agree with it, and may raise it
        where, conf, _why = sig
        if where in cands:
            boosted = round(min(0.95, max(conf, cands[where][0]) + 0.1), 3)
            ev.append(cands[where][2])
            res.update(new_off=where, confidence=boosted, method="signature+" + cands[where][1])
            return _finish(res, min_confidence)
        if cands:
            res.pop("new_off", None)
            res.pop("confidence", None)
            res.pop("method", None)
            res["reason"] = "signature and cross-reference evidence disagree"
            return res
        return _finish(res, min_confidence)  # stays a "candidate" for a human

    if saw_ambiguous:  # an exact-signature tie may only be broken towards one of its own members
        cands = {k: v for k, v in cands.items() if k in ambiguous_hits}
        if not cands:
            res["reason"] = "ambiguous: several identical copies and no distinguishing evidence"
            return res

    if not cands:
        res["reason"] = "no evidence found in the new image"
        return res
    ranked = sorted(cands.items(), key=lambda kv: -kv[1][0])
    best_off, (conf, method, why) = ranked[0]
    if len(ranked) > 1 and ranked[1][1][0] > conf - 0.1:
        res["reason"] = "ambiguous: several candidates with similar confidence"
        res["candidates"] = [{"new_off": o, "confidence": c[0], "method": c[1]} for o, c in ranked[:4]]
        return res
    ev.append(why)
    res.update(new_off=best_off, confidence=conf, method=method)
    return _finish(res, min_confidence)


def _finish(res: Dict[str, Any], min_confidence: float) -> Dict[str, Any]:
    res["status"] = "relocated" if res["confidence"] >= min_confidence else "candidate"
    if res["status"] == "candidate":
        res["reason"] = f"confidence {res['confidence']} below {min_confidence}: review by hand"
    return res
