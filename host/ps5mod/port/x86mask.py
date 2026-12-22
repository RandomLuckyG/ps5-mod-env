"""Position-dependent byte masking for x86-64 code, without a disassembler.

A byte is "position dependent" when it changes if the code moves: rel32 of CALL/JMP/Jcc and the disp32 of
RIP-relative operands. Those are wildcarded so a signature survives a rebuild that shifts addresses.

This is a linear heuristic (prefix, REX, a table of common opcodes). It can desync inside data or on rare
encodings; a desync only wildcards too much (a looser signature), it never produces a wrong exact match, and the
matcher requires uniqueness and verifies the patch bytes separately.
"""
import re
import struct
from typing import Dict, List, Tuple

_LEGACY = {0x66, 0xF2, 0xF3}
_ONE = {0x8D, 0x8B, 0x89, 0x03, 0x01, 0x2B, 0x29, 0x3B, 0x39, 0x23, 0x21, 0x0B, 0x09, 0x33, 0x31, 0x63, 0x85,
        0x84, 0x88, 0x8A, 0x3A, 0x38, 0x13, 0x11, 0x1B, 0x19, 0x87, 0x86, 0x69, 0x6B, 0xC7, 0xC6, 0x80, 0x81, 0x83,
        0xFF, 0xF7, 0xF6}
_TWO = {0x10, 0x11, 0x28, 0x29, 0x2A, 0x2C, 0x2D, 0x2E, 0x2F, 0x51, 0x54, 0x57, 0x58, 0x59, 0x5A, 0x5C, 0x5E,
        0x6F, 0x7F, 0xB6, 0xB7, 0xBE, 0xBF, 0xAF, 0x1F}

CALL, JMP, JCC, RIP = "call", "jmp", "jcc", "rip"


def scan_ops(buf: bytes) -> List[Tuple[int, str]]:
    """Return [(offset_of_disp32, kind)] for every position-dependent 4-byte field found."""
    out: List[Tuple[int, str]] = []
    n = len(buf)
    i = 0
    while i < n:
        b = buf[i]
        if b in (0xE8, 0xE9) and i + 5 <= n:
            out.append((i + 1, CALL if b == 0xE8 else JMP))
            i += 5
            continue
        j = i
        while j < n and buf[j] in _LEGACY:
            j += 1
        if j < n and 0x40 <= buf[j] <= 0x4F:
            j += 1
        if j + 1 < n and buf[j] == 0x0F and 0x80 <= buf[j + 1] <= 0x8F and j + 6 <= n:
            out.append((j + 2, JCC))
            i = j + 6
            continue
        if j + 2 < n:
            if buf[j] == 0x0F and buf[j + 1] in _TWO and (buf[j + 2] & 0xC7) == 0x05 and j + 7 <= n:
                out.append((j + 3, RIP))
                i = j + 7
                continue
            if buf[j] in _ONE and (buf[j + 1] & 0xC7) == 0x05 and j + 6 <= n:
                out.append((j + 2, RIP))
                i = j + 6
                continue
        i += 1
    return out


def code_mask(buf: bytes) -> List[bool]:
    """True where the byte is position dependent (wildcard)."""
    wild = [False] * len(buf)
    for pos, _ in scan_ops(buf):
        for k in range(pos, min(pos + 4, len(buf))):
            wild[k] = True
    return wild


def rip_targets(buf: bytes, base_off: int = 0) -> Dict[int, int]:
    """Map offset_of_disp32 (+base_off) -> target offset for RIP-relative operands (target = end_of_disp + disp)."""
    res: Dict[int, int] = {}
    for pos, kind in scan_ops(buf):
        if kind == RIP and pos + 4 <= len(buf):
            disp = struct.unpack_from("<i", buf, pos)[0]
            res[base_off + pos] = base_off + pos + 4 + disp
    return res


def to_regex(pattern: bytes, wild: List[bool]) -> "re.Pattern[bytes]":
    parts = [b"." if w else re.escape(bytes([c])) for c, w in zip(pattern, wild)]
    return re.compile(b"(?=(" + b"".join(parts) + b"))", re.DOTALL)
