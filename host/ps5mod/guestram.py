"""Cheats and patches for games in an emulator (stdlib only): finds a value by comparing save states or memory dumps on this PC,
and writes the code in the format of the emulator. It does not touch the console."""

import array
import struct
import sys
import zipfile
import zlib
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

# name -> (size of the memory, address of its first byte as the game sees it, big-endian)
CONSOLES: Dict[str, Tuple[int, int, bool]] = {
    "ps1": (2 << 20, 0x80000000, False), "ps2": (32 << 20, 0, False), "psp": (64 << 20, 0x08000000, False),
    "n64": (8 << 20, 0x80000000, True), "gamecube": (24 << 20, 0x80000000, True), "raw": (0, 0, False), "raw-big": (0, 0, True),
}
TYPES = {"u8": "B", "s8": "b", "u16": "H", "s16": "h", "u32": "I", "s32": "i", "f32": "f"}
CHANGES = {"less": lambda a, b: b < a, "greater": lambda a, b: b > a, "changed": lambda a, b: b != a, "same": lambda a, b: b == a}
MAX_FILE = 1 << 30
MAX_SHOWN = 200


class GuestError(Exception):
    pass


def unpack_state(path: Path) -> bytes:
    """PCSX2 state (.p2s), RetroArch state (also compressed), or the file as it is."""
    if path.stat().st_size > MAX_FILE:
        raise GuestError(f"{path.name} is larger than 1 GB")
    with open(path, "rb") as fh:
        head = fh.read(20)
    if head[:4] == b"PK\x03\x04":
        with zipfile.ZipFile(path) as z:
            name = next((n for n in z.namelist() if n.lower() == "eememory.bin"), None)
            if name is None:
                raise GuestError(f"{path.name}: no eeMemory.bin inside, not a PCSX2 state")
            if z.getinfo(name).file_size > MAX_FILE:
                raise GuestError(f"{path.name}: unexpected size")
            try:
                return z.read(name)
            except NotImplementedError:
                raise GuestError(f"{path.name} is packed with Zstandard: use Python 3.14 or newer, or set the save state compression in the "
                                 "emulator to Deflate or Uncompressed") from None
    data = path.read_bytes()
    if head[:6] == b"#RZIPv" and len(data) > 20:
        chunk, total = struct.unpack_from("<IQ", data, 8)
        if total > MAX_FILE or not chunk:
            raise GuestError(f"{path.name}: damaged RetroArch state")
        out, at = bytearray(), 20
        while len(out) < total:
            if at + 4 > len(data):
                raise GuestError(f"{path.name}: the RetroArch state is cut off")
            n = struct.unpack_from("<I", data, at)[0]
            out += zlib.decompressobj().decompress(data[at + 4:at + 4 + n], chunk)
            at += 4 + n
        return bytes(out)
    return data


def program_parts(data: bytes) -> List[Tuple[int, bytes]]:
    """(address, bytes) of what a PS1, PS2, PSP or N64 program loads into memory."""
    if data[:8] == b"PS-X EXE":
        addr, size = struct.unpack_from("<II", data, 0x18)
        return [(addr, data[0x800:0x800 + size])]
    if data[:4] == b"\x7fELF" and data[4] == 1:
        e = ">" if data[5] == 2 else "<"
        phoff, = struct.unpack_from(e + "I", data, 28)
        size, count = struct.unpack_from(e + "HH", data, 42)
        parts = []
        for i in range(min(count, 64)):
            kind, off, vaddr, _, filesz = struct.unpack_from(e + "5I", data, phoff + i * size)
            if kind == 1 and filesz:
                parts.append((vaddr, data[off:off + filesz]))
        return parts
    raise GuestError("program: give the game's PS-X EXE or its 32-bit ELF, taken from the disc")


def find_memory(state: bytes, size: int, first: int, parts: Sequence[Tuple[int, bytes]]) -> int:
    """Where the console's memory starts in a state: most pieces of the program code have to agree."""
    votes: Dict[int, int] = {}
    asked = 0
    for addr, data in parts:
        step = max(64, len(data) // 48 & ~15)
        for at in range(0, len(data) - 64, step):
            piece = data[at:at + 64]
            if len(set(piece)) < 12:
                continue                              # zeros and fill bytes are everywhere
            asked += 1
            hit = state.find(piece)
            while hit >= 0:
                base = hit - ((addr + at - first) & (size - 1) if size & (size - 1) == 0 else addr + at - first)
                if 0 <= base <= len(state) - size:
                    votes[base] = votes.get(base, 0) + 1
                hit = state.find(piece, hit + 1) if len(votes) < 64 else -1
    best = max(votes, key=lambda b: votes[b]) if votes else -1
    if best < 0 or votes[best] < max(2, asked // 8):
        raise GuestError("the program's code was not found in this state: same game and version? Some cores keep the memory in another byte order")
    return best


def load(path: Path, console: str, program: Optional[Path] = None, offset: Optional[int] = None) -> bytes:
    size, first, _ = CONSOLES[console]
    state = unpack_state(path)
    if size == 0:
        return state
    if offset is None:
        if len(state) == size:
            offset = 0
        elif program is None:
            raise GuestError(f"{path.name} has {len(state)} bytes, the memory of this console {size}: give 'program' (the game's EXE or ELF) so that "
                             "the memory can be found in it, or 'offset'")
        else:
            offset = find_memory(state, size, first, program_parts(program.read_bytes()))
    if offset < 0 or offset + size > len(state):
        raise GuestError(f"{path.name}: the memory does not fit at offset {offset:#x}")
    return state[offset:offset + size]


def _numbers(ram: bytes, kind: str, big: bool) -> array.array:
    a = array.array(TYPES[kind])
    a.frombytes(ram[:len(ram) // a.itemsize * a.itemsize])
    if big != (sys.byteorder == "big"):
        a.byteswap()
    return a


def find(rams: Sequence[bytes], console: str, kind: str, values: Sequence[Any] = (), changes: Sequence[str] = ()) -> Dict[str, Any]:
    """Aligned addresses whose value fits every dump. values: one per dump (None = not known). changes: one per step."""
    if kind not in TYPES:
        raise GuestError("type is one of " + ", ".join(TYPES))
    if len({len(r) for r in rams}) != 1:
        raise GuestError("the dumps have different sizes: same console and game?")
    values = list(values) + [None] * (len(rams) - len(values))
    changes = list(changes) + [""] * (len(rams) - 1 - len(changes))
    if len(values) != len(rams) or len(changes) != len(rams) - 1 or any(c and c not in CHANGES for c in changes):
        raise GuestError("give one value for each dump (null = not known), and one of less, greater, changed, same for each step between two dumps")
    if all(v is None for v in values) and not any(changes):
        raise GuestError("give values or changes")
    _, first, big = CONSOLES[console]
    code = (">" if big else "<") + TYPES[kind]
    width = struct.calcsize(code)
    if kind == "f32":
        def fits(x: float, want: Any) -> bool:
            return abs(x - want) <= max(0.005, abs(want) * 1e-5)     # 99.999 is shown as 100
    else:
        def fits(x: float, want: Any) -> bool:
            return bool(x == want)
    left: Optional[List[int]] = None
    known = next((i for i, v in enumerate(values) if v is not None), None)
    if known is not None and kind != "f32":                          # quick: search the bytes of one known number first
        try:
            needle = struct.pack(code, int(values[known]))
        except struct.error:
            raise GuestError(f"{values[known]} does not fit into {kind}") from None
        left, ram, at = [], rams[known], rams[known].find(needle)
        while at >= 0:
            if at % width == 0:
                left.append(at // width)
            at = ram.find(needle, at + 1)
    before: Optional[array.array] = None
    for i, ram in enumerate(rams):
        now = _numbers(ram, kind, big)
        rule = CHANGES.get(changes[i - 1]) if i else None
        want = values[i]
        index = range(len(now)) if left is None else left
        if want is not None:
            index = [k for k in index if fits(now[k], want)]
        if rule is not None and before is not None:
            index = [k for k in index if rule(before[k], now[k])]
        if want is not None or rule is not None:
            left = list(index)
        before = now
    left = left or []
    assert before is not None
    return {"count": len(left), "addresses": [{"address": f"{first + k * width:#010x}", "value": before[k]} for k in left[:MAX_SHOWN]],
            "more": max(0, len(left) - MAX_SHOWN)}


def pcsx2_crc(elf: bytes) -> str:
    """The number in the name of a .pnach file: all 32-bit words of the program, combined with XOR."""
    crc = 0
    for w in _numbers(elf, "u32", False):
        crc ^= w
    return f"{crc:08X}"


def code(fmt: str, address: int, kind: str, value: Any, name: str = "Cheat", program: Optional[bytes] = None, serial: str = "") -> Dict[str, Any]:
    if kind not in TYPES:
        raise GuestError("type is one of " + ", ".join(TYPES))
    name = " ".join(str(name).replace("[", "(").replace("]", ")").split())[:80] or "Cheat"
    try:
        raw = int.from_bytes(struct.pack(">" + TYPES[kind], float(value) if kind == "f32" else int(value)), "big")
    except (struct.error, OverflowError):
        raise GuestError(f"{value} does not fit into {kind}") from None
    width = struct.calcsize(TYPES[kind])
    out: Dict[str, Any] = {"format": fmt}
    if fmt == "pnach":
        if not 0 <= address < 32 << 20:
            raise GuestError("PS2 addresses are below 0x2000000")
        word = {1: "byte", 2: "short", 4: "word"}[width]
        out["text"] = f"[{name}]\npatch=1,EE,{address:08X},{word},{raw:0{width * 2}X}\n"
        crc = pcsx2_crc(program) if program else "CRC"
        out["file"] = f"{serial or 'SERIAL'}_{crc}.pnach"
    elif fmt == "cwcheat":
        rel = address - 0x08800000
        if not 0 <= rel < 0x1800000:
            raise GuestError("PSP game memory starts at 0x08800000")
        out["text"] = f"_C1 {name}\n_L 0x{ {1: 0, 2: 1, 4: 2}[width]:X}{rel:07X} 0x{raw:08X}\n"
        out["file"] = f"{serial.replace('-', '') or 'GAMEID'}.ini (starts with: _S {serial or 'GAMEID'})"
    elif fmt in ("gameshark-ps1", "gameshark-n64"):
        n64 = fmt.endswith("n64")
        rel = address & 0x1FFFFFFF
        if rel >= (8 << 20 if n64 else 2 << 20):
            raise GuestError("the address is outside the memory of this console")
        two, one = ("81", "80") if n64 else ("80", "30")
        if width == 1:
            lines = [f"{one}{rel:06X} 00{raw:02X}"]
        else:
            halves = [raw] if width == 2 else ([raw >> 16, raw & 0xFFFF] if n64 else [raw & 0xFFFF, raw >> 16])
            lines = [f"{two}{rel + 2 * i:06X} {h:04X}" for i, h in enumerate(halves)]
        out["text"] = "\n".join(lines) + "\n"
        out["retroarch_cht"] = f'cheats = 1\ncheat0_desc = "{name.replace(chr(34), chr(39))}"\ncheat0_code = "{"+".join(lines)}"\ncheat0_enable = true\n'
    else:
        raise GuestError("format is pnach, cwcheat, gameshark-ps1 or gameshark-n64")
    return out


def run(args: Dict[str, Any]) -> Dict[str, Any]:
    action = args.get("action", "find")
    program = Path(args["program"]) if args.get("program") else None
    if action == "code":
        return code(str(args.get("format", "")), int(str(args["address"]), 0), str(args.get("type", "u32")), args["value"], str(args.get("name", "Cheat")),
                    program.read_bytes() if program else None, str(args.get("serial", "")))
    if action != "find":
        raise GuestError("action is find or code")
    console = str(args.get("console", ""))
    if console not in CONSOLES:
        raise GuestError("console is one of " + ", ".join(CONSOLES))
    dumps = args.get("dumps") or []
    if not 1 <= len(dumps) <= 12:
        raise GuestError("dumps: 1 to 12 files on this PC")
    offset = int(str(args["offset"]), 0) if args.get("offset") is not None else None
    rams = [load(Path(p), console, program, offset) for p in dumps]
    return find(rams, console, str(args.get("type", "u32")), args.get("values") or (), args.get("changes") or ())
