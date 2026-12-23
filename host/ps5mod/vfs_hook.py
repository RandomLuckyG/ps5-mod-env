"""Path redirect for the game's libkernel `open` (limitation 2, experiment only, off by default).

The detour lives in a private RWX cave of the game. At the entry of `open` it compares the path argument (rdi) with
ONE source string; on equality it counts the hit and replaces rdi with a second string kept in the cave; then it jumps
to the daemon's trampoline (the displaced original instructions plus the jump back), whose address is stored in a slot
after `/hook/install` returned it. Registers other than rdi, r10, r11, rcx and the flags are untouched (rax matters:
`open` is variadic and rax carries the vector register count); r10/r11/rcx are caller-saved and are saved anyway.

Cave layout (offsets from the cave base):
  0x000  code (< 0x400 bytes)
  0x400  slot: address of the daemon trampoline (8 bytes, written after the hook is installed)
  0x408  hit counter (8 bytes)
  0x800 + i*0x200        source path of redirect i (NUL terminated, at most 255 bytes)
  0x800 + i*0x200 + 0x100  replacement path of redirect i
Up to 8 redirects; the entry tests run in order and the first match wins.
Never put data reads into libkernel's code from a hook: its text is execute-only and the read kills the game with
SYSTEM_XO_VIOLATION (seen on a console). This detour reads only its own cave.
"""
from __future__ import annotations

import struct
from typing import Dict

SLOT_OFF = 0x400
COUNT_OFF = 0x408
ENTRY_BASE = 0x800
ENTRY_STRIDE = 0x200      # source path at +0, replacement path at +0x100
DST_DELTA = 0x100
MAX_ENTRIES = 8
CAVE_MIN = ENTRY_BASE + MAX_ENTRIES * ENTRY_STRIDE
MAX_PATH = 255


def _rel32(code_end: int, target: int) -> bytes:
    return struct.pack("<i", target - code_end)


def build_cave(src, dst=None) -> bytes:
    """Return the cave image (CAVE_MIN bytes): code + zeroed slot/counter + the path pairs.

    `src`/`dst` may be two strings (one pair) or `src` a list of (from, to) pairs (up to MAX_ENTRIES).
    Identical to the daemon's builder (src/vfs_hook.hpp); tests/cpp/test_vfs_hook.cpp compares both with the same bytes."""
    pairs = [(src, dst)] if dst is not None else list(src)
    if not 1 <= len(pairs) <= MAX_ENTRIES:
        raise ValueError(f"1..{MAX_ENTRIES} redirects")
    enc = []
    for f, t in pairs:
        fb, tb = f.encode("ascii"), t.encode("ascii")
        if not (1 <= len(fb) <= MAX_PATH and 1 <= len(tb) <= MAX_PATH) or b"\0" in fb + tb:
            raise ValueError("paths must be 1..255 ASCII characters without NUL")
        if not fb.startswith(b"/") or not tb.startswith(b"/"):
            raise ValueError("paths must be absolute")
        enc.append((fb, tb))
    code = bytearray()

    def emit(*b: int) -> None:
        code.extend(b)

    emit(0x51)                      # push rcx
    emit(0x41, 0x52)                # push r10
    emit(0x41, 0x53)                # push r11
    done_jumps = []
    for i in range(len(enc)):
        src_off = ENTRY_BASE + i * ENTRY_STRIDE
        emit(0x49, 0x89, 0xFA)      # mov r10, rdi
        emit(0x4C, 0x8D, 0x1D)      # lea r11, [rip+SRC_i]
        code += _rel32(len(code) + 4, src_off)
        loop = len(code)
        emit(0x41, 0x8A, 0x0A)      # loop: mov cl, [r10]
        emit(0x41, 0x3A, 0x0B)      # cmp cl, [r11]
        emit(0x75, 0x00)            # jne next (patched)
        jne_at = len(code) - 1
        emit(0x84, 0xC9)            # test cl, cl
        emit(0x74, 0x00)            # jz match (patched)
        jz_at = len(code) - 1
        emit(0x49, 0xFF, 0xC2)      # inc r10
        emit(0x49, 0xFF, 0xC3)      # inc r11
        emit(0xEB, (loop - (len(code) + 2)) & 0xFF)  # jmp loop
        match = len(code)
        emit(0xF0, 0x48, 0xFF, 0x05)  # match: lock inc qword [rip+COUNT]
        code += _rel32(len(code) + 4, COUNT_OFF)
        emit(0x48, 0x8D, 0x3D)      # lea rdi, [rip+DST_i]
        code += _rel32(len(code) + 4, src_off + DST_DELTA)
        emit(0xE9, 0, 0, 0, 0)      # jmp done (patched)
        done_jumps.append(len(code))
        nxt = len(code)             # next entry starts here
        code[jne_at] = nxt - (jne_at + 1)
        code[jz_at] = match - (jz_at + 1)
    done = len(code)
    for end in done_jumps:
        code[end - 4: end] = _rel32(end, done)
    emit(0x41, 0x5B)                # done: pop r11
    emit(0x41, 0x5A)                # pop r10
    emit(0x59)                      # pop rcx
    emit(0xFF, 0x25)                # jmp qword [rip+SLOT]
    code += _rel32(len(code) + 4, SLOT_OFF)
    if len(code) > SLOT_OFF:
        raise AssertionError("detour code too long")
    img = bytearray(CAVE_MIN)
    img[: len(code)] = code
    for i, (fb, tb) in enumerate(enc):
        off = ENTRY_BASE + i * ENTRY_STRIDE
        img[off: off + len(fb)] = fb
        img[off + DST_DELTA: off + DST_DELTA + len(tb)] = tb
    return bytes(img)


def describe(cave_base: int) -> Dict[str, str]:
    return {"detour": hex(cave_base), "slot": hex(cave_base + SLOT_OFF), "counter": hex(cave_base + COUNT_OFF)}


# ---- recorder: remembers the last 64 paths passed to `open` (no redirect, no decision) ----
REC_SLOT_OFF = 0x100
REC_COUNT_OFF = 0x108
REC_RING_OFF = 0x400
REC_ENTRY = 128
REC_ENTRIES = 64
REC_CAVE_MIN = REC_RING_OFF + REC_ENTRY * REC_ENTRIES


def build_recorder() -> bytes:
    """Cave image of a detour that copies each path (at most 127 bytes) into a 64-entry ring, then forwards to the
    trampoline. Entry i of the ring is call number i (mod 64); the call counter is at REC_COUNT_OFF."""
    code = bytearray()

    def emit(*b: int) -> None:
        code.extend(b)

    emit(0x51, 0x52)                       # push rcx; push rdx
    emit(0x41, 0x52, 0x41, 0x53)           # push r10; push r11
    emit(0x41, 0xBB, 1, 0, 0, 0)           # mov r11d, 1
    emit(0xF0, 0x4C, 0x0F, 0xC1, 0x1D)     # lock xadd [rip+COUNT], r11   (r11 = old count)
    code += _rel32(len(code) + 4, REC_COUNT_OFF)
    emit(0x49, 0x83, 0xE3, REC_ENTRIES - 1)  # and r11, 63
    emit(0x49, 0xC1, 0xE3, 7)              # shl r11, 7  (* 128)
    emit(0x4C, 0x8D, 0x15)                 # lea r10, [rip+RING]
    code += _rel32(len(code) + 4, REC_RING_OFF)
    emit(0x4D, 0x01, 0xDA)                 # add r10, r11
    emit(0x49, 0x89, 0xFB)                 # mov r11, rdi
    emit(0xB9, REC_ENTRY - 1, 0, 0, 0)     # mov ecx, 127
    loop = len(code)
    emit(0x41, 0x8A, 0x13)                 # copy: mov dl, [r11]
    emit(0x41, 0x88, 0x12)                 # mov [r10], dl
    emit(0x49, 0xFF, 0xC3)                 # inc r11
    emit(0x49, 0xFF, 0xC2)                 # inc r10
    emit(0x84, 0xD2)                       # test dl, dl
    emit(0x74, 0x00)                       # jz done (patched)
    jz_at = len(code) - 1
    emit(0xFF, 0xC9)                       # dec ecx
    emit(0x75, (loop - (len(code) + 2)) & 0xFF)  # jnz copy
    emit(0x41, 0xC6, 0x02, 0x00)           # mov byte [r10], 0  (cut a path longer than 127)
    done = len(code)
    emit(0x41, 0x5B, 0x41, 0x5A)           # done: pop r11; pop r10
    emit(0x5A, 0x59)                       # pop rdx; pop rcx
    emit(0xFF, 0x25)                       # jmp qword [rip+SLOT]
    code += _rel32(len(code) + 4, REC_SLOT_OFF)
    code[jz_at] = done - (jz_at + 1)
    if len(code) > REC_SLOT_OFF:
        raise AssertionError("recorder code too long")
    img = bytearray(REC_CAVE_MIN)
    img[: len(code)] = code
    return bytes(img)


def read_ring(cave: bytes, count: int) -> list:
    """Paths in call order (oldest first) from a copy of the recorder cave and its call counter."""
    out = []
    for n in range(max(0, count - REC_ENTRIES), count):
        off = REC_RING_OFF + (n % REC_ENTRIES) * REC_ENTRY
        out.append(cave[off: off + REC_ENTRY].split(b"\0", 1)[0].decode("utf-8", "replace"))
    return out
