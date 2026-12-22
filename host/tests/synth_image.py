"""Tiny x86-64-like image builder with known ground truth, for the patch-porting tests (no real game data).

Ops: ("raw", bytes, uid) | ("call", func_name) | ("lea", reg_modrm, string_name). A build lays functions out
16-aligned, strings after the code, and resolves every rel32/disp32, exactly like a linker would, so building the same
program twice with edits moves code and changes displacements while the instruction bytes stay the same.
"""
import random
import struct
from typing import Dict, List, Optional, Tuple

BASE = 0x400000
POOL = [b"\x55", b"\x48\x89\xE5", b"\x48\x83\xEC\x20", b"\x31\xC0", b"\x48\x8B\x45\xF8", b"\x89\x7D\xFC", b"\x83\x7D\xFC\x00",
        b"\x5D", b"\x48\x01\xC8", b"\x85\xC0", b"\x48\x89\xC7", b"\x0F\xB6\xC0", b"\xC9"]


def rand_raw(rng: random.Random) -> bytes:
    k = rng.random()
    if k < 0.45:
        return b"\xB8" + struct.pack("<I", rng.getrandbits(32))              # mov eax, imm32
    if k < 0.6:
        return b"\xC7\x45" + bytes([rng.randrange(0xE0, 0xFC)]) + struct.pack("<I", rng.getrandbits(32))  # mov [rbp+x], imm32
    if k < 0.75:
        return b"\x48\xB9" + struct.pack("<Q", rng.getrandbits(64))           # movabs rcx, imm64
    return rng.choice(POOL)


class Func:
    def __init__(self, name: str, ops: List[tuple]):
        self.name, self.ops = name, ops


def make_program(rng: random.Random, n_funcs: int = 120, n_strings: int = 40) -> Tuple[List[Func], Dict[str, bytes]]:
    strings = {f"s{i}": (f"message number {i} xk{rng.getrandbits(24):06x}").encode() for i in range(n_strings)}
    funcs, uid = [], 0
    for i in range(n_funcs):
        ops: List[tuple] = []
        for _ in range(rng.randrange(10, 26)):
            r = rng.random()
            if r < 0.12 and i > 0:
                ops.append(("call", f"f{rng.randrange(0, n_funcs)}"))
            elif r < 0.2:
                ops.append(("lea", rng.choice([0x05, 0x0D, 0x15, 0x35]), rng.choice(list(strings))))
            else:
                ops.append(("raw", rand_raw(rng), uid))
                uid += 1
        ops.append(("raw", b"\xC3", uid))
        uid += 1
        funcs.append(Func(f"f{i}", ops))
    return funcs, strings


def build(funcs: List[Func], strings: Dict[str, bytes]) -> Tuple[bytes, Dict[int, int]]:
    """Return (image, {uid: image offset}). Offsets are relative to the image base."""
    sizes = []
    for f in funcs:
        sizes.append(sum(len(o[1]) if o[0] == "raw" else 5 if o[0] == "call" else 7 for o in f.ops))
    addr, fa = 0x1000, {}
    for f, sz in zip(funcs, sizes):
        fa[f.name] = addr
        addr += (sz + 15) & ~15
    code_end = addr
    sa, p = {}, code_end + 0x100
    for k, v in strings.items():
        sa[k] = p
        p += len(v) + 1
    img = bytearray(p + 16)
    for i in range(0x1000):
        img[i] = (i * 7 + 3) & 0xFF
    pos_of = {}
    for f in funcs:
        a = fa[f.name]
        for o in f.ops:
            if o[0] == "raw":
                img[a:a + len(o[1])] = o[1]
                pos_of[o[2]] = a
                a += len(o[1])
            elif o[0] == "call":
                tgt = fa.get(o[1], fa[funcs[0].name])
                img[a] = 0xE8
                img[a + 1:a + 5] = struct.pack("<i", tgt - (a + 5))
                a += 5
            else:
                img[a:a + 3] = bytes([0x48, 0x8D, o[1]])
                img[a + 3:a + 7] = struct.pack("<i", sa[o[2]] - (a + 7))
                a += 7
    for k, v in strings.items():
        img[sa[k]:sa[k] + len(v)] = v
    return bytes(img), pos_of


def evolve(rng: random.Random, funcs: List[Func], strings: Dict[str, bytes],
           insert_rate: float = 0.3, edit_rate: float = 0.1, shuffle: bool = False) -> Tuple[List[Func], int]:
    """New version: extra ops at function starts (shifts code), some raw ops edited (uid kept, bytes differ),
    new functions appended. Returns (funcs, next_uid)."""
    uid = 100000
    out: List[Func] = []
    for f in funcs:
        ops = list(f.ops)
        if rng.random() < insert_rate:
            for _ in range(rng.randrange(1, 4)):
                ops.insert(0, ("raw", rand_raw(rng), uid))
                uid += 1
        if rng.random() < edit_rate:
            idx = [i for i, o in enumerate(ops) if o[0] == "raw" and len(o[1]) >= 5 and o[1][0] == 0xB8]
            if idx:
                i = rng.choice(idx)
                ops[i] = ("raw", b"\xB8" + struct.pack("<I", rng.getrandbits(32)), ops[i][2])
        out.append(Func(f.name, ops))
    for j in range(6):
        out.append(Func(f"n{j}", [("raw", rand_raw(rng), uid + k) for k in range(12)] + [("raw", b"\xC3", uid + 99)]))
        uid += 100
    if shuffle:
        tail = out[1:]
        rng.shuffle(tail)
        out = [out[0]] + tail
    return out, uid


def raw_sites(funcs: List[Func], pos_of: Dict[int, int], rng: random.Random, per_func: int = 1) -> List[Tuple[int, int, int]]:
    """(uid, offset, length) of random mid-function raw ops with >= 3 bytes."""
    sites = []
    for f in funcs:
        raws = [o for o in f.ops if o[0] == "raw" and len(o[1]) >= 3 and o[2] in pos_of]
        for o in rng.sample(raws, min(per_func, len(raws))):
            sites.append((o[2], pos_of[o[2]], len(o[1])))
    return sites


def raw_bytes_of(funcs: List[Func], uid: int) -> Optional[bytes]:
    for f in funcs:
        for o in f.ops:
            if o[0] == "raw" and o[2] == uid:
                return o[1]
    return None
