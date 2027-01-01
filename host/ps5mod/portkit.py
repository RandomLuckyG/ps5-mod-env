"""Help for bringing a game or program to the PS5 (stdlib only): what a folder contains and which way fits, copying only the
files that changed, and memory and temperature over time."""

import ftplib
import json
import os
import posixpath
import re
import struct
import time
from pathlib import Path
from typing import Any, Callable, Dict, Iterator, List, Optional, Tuple

MAX_FILES = 200_000
MAX_NAMED = 15
HEAD = 0x210
SOURCE_EXT = (".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".inl", ".rs", ".m", ".mm")
SKIP_DIRS = {".git", ".svn", "node_modules", "__pycache__"}

# What it runs on -> how it can get to the PS5 ("way") and how it is modded there ("mods")
RECOMP = "Needs a runtime for the old console's graphics, sound and input besides the translated code; no tool gives a finished game."
IN_EMULATOR = ("In an emulator the old console's memory is one block inside the emulator's process. Look first for the emulator's own cheats, patches and "
               "texture packs; in your own port build a folder for replacement files into it.")
ROUTES: Dict[str, Dict[str, str]] = {
    "ps5": {"way": "PS5 program: runs on the console itself.", "mods": "Patches, hooks, plugins and replacement files of this project."},
    "ps4": {"way": "PS4 program: the PS5 runs PS4 titles itself. Port = make it start and run well: plugin (ps5_inject_sprx) or patches, no rebuild.",
            "mods": "Patches, hooks, plugins and replacement files of this project work on CUSA titles too."},
    "ps3": {"way": "PS3 program (PowerPC plus SPU, big-endian): static recompilation to C++ (ps3recomp), source code from a decompilation, or an emulator. SPU code is the hard part. " + RECOMP,
            "mods": IN_EMULATOR + " Numbers in its memory are big-endian: search for the bytes in that order (ps5_scan_aob)."},
    "ps2": {"way": "PS2 program (MIPS R5900, little-endian): an emulator, source code from a decompilation, or static recompilation to C++ (PS2Recomp, early stage). " + RECOMP,
            "mods": IN_EMULATOR},
    "ps1": {"way": "PS1 program (MIPS R3000, little-endian, 2 MB RAM): static recompilation to C (psxrecomp), source code from a decompilation, or an emulator. " + RECOMP, "mods": IN_EMULATOR},
    "psp": {"way": "PSP program (MIPS, little-endian): an emulator, or source code from a decompilation.", "mods": IN_EMULATOR},
    "xbox360": {"way": "Xbox 360 program (PowerPC, big-endian): static recompilation to C++ (ReXGlue, or XenonRecomp for the code and XenosRecomp for shaders), or an emulator. " + RECOMP,
                "mods": IN_EMULATOR + " Numbers in its memory are big-endian: search for the bytes in that order (ps5_scan_aob). A recompiled game keeps that order too."},
    "xbox": {"way": "Original Xbox program (32-bit x86, its own system): an emulator, or source code from a decompilation.", "mods": IN_EMULATOR},
    "nintendo-ppc": {"way": "GameCube, Wii or Wii U program (PowerPC, big-endian): an emulator, or source code from a decompilation.", "mods": IN_EMULATOR},
    "n64": {"way": "N64 cartridge (MIPS, big-endian): static recompilation to C (N64Recomp), source code from a decompilation, or an emulator. " + RECOMP, "mods": IN_EMULATOR},
    "arm": {"way": "ARM program (Android, Switch, 3DS, Vita, Linux): another CPU. Loaders that run such files directly on ARM consoles do not work here. Ways: source code, static recompilation, or an emulator.", "mods": IN_EMULATOR},
    "source": {"way": "Source code: build it with ps5-payload-sdk. Replace the window, graphics, sound and input parts (see 'needs').",
               "mods": "Build a folder for replacement files into the port; that is easier than patching it later."},
    "pc-x64": {"way": "PC program for the same kind of CPU, but another system: build it from source, or run it with a Windows compatibility layer made for the PS5.",
               "mods": "Mods for the PC version that only replace files often keep working; mods that are DLLs need the compatibility layer."},
    "pc-x86": {"way": "32-bit PC program, the PS5 side is 64-bit: build it from source, or use a compatibility layer that supports 32-bit programs.",
               "mods": "As for 64-bit PC programs."},
    "dotnet": {"way": ".NET program: needs a .NET or Mono runtime for the PS5; its native DLLs need one of the other ways.", "mods": "The code can be read and changed with .NET tools on the PC."},
    "linux-x64": {"way": "Linux or BSD program for the same kind of CPU: build it from source, or write a loader that resolves its imports.", "mods": "As for source code."},
    "wasm": {"way": "WebAssembly: translate it to C (wasm2c) and build that, or use a runtime.", "mods": "Replace its data files."},
}

ELF_MACHINE = {3: "x86", 8: "MIPS", 20: "PowerPC", 21: "PowerPC 64", 23: "SPU", 40: "ARM", 62: "x64", 183: "ARM64"}
PE_MACHINE = {0x14C: "x86", 0x8664: "x64", 0x1C0: "arm", 0x1C4: "arm", 0xAA64: "arm", 0x1F2: "PowerPC"}

DLL_NEEDS: Tuple[Tuple[str, str], ...] = (
    (r"d3d12", "Direct3D 12"), (r"d3d11|d3dcompiler", "Direct3D 11"), (r"d3d10", "Direct3D 10"), (r"d3d9|d3dx9", "Direct3D 9"), (r"d3d8", "Direct3D 8"),
    (r"ddraw", "DirectDraw"), (r"opengl32", "OpenGL"), (r"vulkan-1", "Vulkan"), (r"sdl2|sdl3", "SDL"), (r"glfw", "GLFW"),
    (r"xaudio|x3daudio|dsound|winmm", "Windows sound"), (r"openal|fmod|ak|bass", "sound library"), (r"xinput|dinput", "Windows controller input"),
    (r"ws2_32|wsock32|winhttp|wininet", "network"), (r"steam_api", "Steam"), (r"eossdk", "Epic Online Services"), (r"galaxy", "GOG Galaxy"),
    (r"mf(plat|readwrite)|bink|quartz", "video playback"), (r"physx|nvapi|nvngx|amd_ags", "GPU vendor library"), (r"mscoree", ".NET"),
)
SOURCE_NEEDS: Tuple[Tuple[str, str], ...] = (
    (r"#\s*include\s*[<\"]d3d12", "Direct3D 12"), (r"#\s*include\s*[<\"]d3d1[01]", "Direct3D 10/11"), (r"#\s*include\s*[<\"]d3d[89]", "Direct3D 8/9"),
    (r"#\s*include\s*[<\"](GL/|GLES|glad|OpenGL/|epoxy)", "OpenGL"), (r"#\s*include\s*[<\"](vulkan/|volk)", "Vulkan"), (r"#\s*include\s*[<\"]Metal/", "Metal"),
    (r"#\s*include\s*[<\"](SDL[23]?/)?SDL", "SDL"), (r"#\s*include\s*[<\"]GLFW/", "GLFW"), (r"#\s*include\s*[<\"]windows\.h", "Windows API"),
    (r"#\s*include\s*[<\"](AL/|xaudio2|dsound|alsa/|pulse/|miniaudio|soloud)", "sound library"),
    (r"\bPROT_EXEC\b|\bPAGE_EXECUTE|\bMAP_JIT\b", "code made at run time (JIT): see docs/PORTING.md"),
    (r"\b(fork|execve?|execvp|posix_spawn|CreateProcess[AW]?)\s*\(", "starts other programs"),
    (r"\b(epoll_create1?|inotify_init1?|eventfd|signalfd)\s*\(", "Linux-only system calls (the PS5 system is based on FreeBSD)"),
    (r"/proc/(self|cpuinfo|meminfo)", "reads /proc (Linux)"), (r"<arm_neon\.h>", "ARM NEON code"), (r"<altivec\.h>", "PowerPC vector code"),
)
ENGINES: Tuple[Tuple[str, str], ...] = (
    (r"(^|/)unityplayer\.(dll|so)$|(^|/)globalgamemanagers$", "Unity"), (r"(^|/)(gameassembly\.dll|libil2cpp\.so)$", "Unity IL2CPP"),
    (r"(^|/)engine/binaries/|-win64-shipping\.exe$|/content/paks/", "Unreal Engine"), (r"\.pck$", "Godot"), (r"(^|/)data\.win$", "GameMaker"),
    (r"(^|/)gameinfo\.txt$", "Source"), (r"(^|/)renpy/", "Ren'Py"), (r"\.(rgss[23]?a|rpgmvp)$", "RPG Maker"), (r"(^|/)love\.dll$|\.love$", "LOVE"),
    (r"(^|/)(monogame|fna)[^/]*\.dll$", "MonoGame / FNA"), (r"(^|/)package\.nw$|(^|/)resources/app\.asar$", "web engine (NW.js / Electron)"),
)
PROTECTION = ((r"easyanticheat|eossdk-anticheat", "Easy Anti-Cheat"), (r"eaanticheat", "EA anti-cheat"), (r"battleye|beclient|beservice", "BattlEye"), (r"(^|/)(vgk|vanguard)", "Vanguard"),
              (r"denuvo", "Denuvo"))


def pe_info(data: bytes) -> Dict[str, Any]:
    """CPU and imported DLLs of a Windows program."""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not a PE file")
    machine, nsec = struct.unpack_from("<HH", data, pe + 4)
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    plus = struct.unpack_from("<H", data, opt)[0] == 0x20B
    dirs = opt + (112 if plus else 96)
    sections = [struct.unpack_from("<IIII", data, opt + opt_size + 40 * i + 8) for i in range(min(nsec, 96))]

    def offset(rva: int) -> int:
        for vsize, va, raw, ptr in sections:
            if va <= rva < va + max(vsize, raw):
                return rva - va + ptr
        raise ValueError("address outside the file")

    dlls: List[str] = []
    for index, step, name_at in ((1, 20, 12), (13, 32, 4)):          # imports, delay-loaded imports
        rva = struct.unpack_from("<I", data, dirs + 8 * index)[0]
        if not rva:
            continue
        at = offset(rva)
        for _ in range(512):
            name = struct.unpack_from("<I", data, at + name_at)[0]
            if not name:
                break
            start = offset(name)
            dlls.append(data[start:data.index(b"\0", start, start + 256)].decode("ascii", "replace").lower())
            at += step
    dotnet = struct.unpack_from("<I", data, dirs + 8 * 14)[0] != 0
    return {"cpu": PE_MACHINE.get(machine, hex(machine)), "dlls": sorted(set(dlls)), "dotnet": dotnet}


def program_kind(head: bytes, name: str = "") -> Tuple[str, str]:
    """(what it is, key of ROUTES) from the first bytes; ("", "") for anything else."""
    low = name.lower()
    if head[:2] == b"MZ":
        return "Windows program", "pc"
    if head[:4] in (b"\x4f\x15\x3d\x1d", b"\x54\x14\xf5\xee"):
        return ("PS4 program (SELF)", "ps4") if head[0] == 0x4F else ("PS5 program (SELF)", "ps5")
    if head[:4] == b"\x7fELF" and len(head) > 0x38:
        big = ">" if head[5] == 2 else "<"
        etype, number = struct.unpack_from(big + "HH", head, 16)
        machine = ELF_MACHINE.get(number, f"CPU {number}")
        if etype == 1:
            return "", ""                       # object file of a build
        if etype in (0xFE00, 0xFE10, 0xFE18):
            return "PlayStation program (decrypted ELF, PS4 or PS5)", "ps4"
        if etype == 0xFE01:
            return "Wii U program (RPX)", "nintendo-ppc"
        if number == 8:
            flags = struct.unpack_from(big + "I", head, 36)[0]
            if etype == 0xFFA0 or flags & 0x00FF0000 == 0x00A20000:
                return "PSP program", "psp"
            if flags & 0x00FF0000 == 0x00920000:
                return "PS2 program", "ps2"
            entry = struct.unpack_from(big + "I", head, 24)[0]
            # Packed PS2 programs have no flags; they start inside the 32 MB of the console. Linux programs always have flags.
            return ("PS2 program (packed)", "ps2") if big == "<" and not flags and 0x80000 <= entry < 0x2000000 else ("ELF program (MIPS)", "")
        if number == 21 or number == 23:
            return f"PS3 program (ELF, {machine})", "ps3"
        return f"ELF program ({machine})", {"x64": "linux-x64", "x86": "pc-x86", "ARM": "arm", "ARM64": "arm"}.get(machine, "")
    if head[:4] == b"SCE\0":
        return ("PS3 program (encrypted)", "ps3") if head[4:8] == b"\0\0\0\x02" else ("PS Vita program", "arm")
    if head[:4] == b"\x7fPKG" and head[6:8] == b"\0\x01":
        return "PS3 package", "ps3"
    fixed = ((b"XEX2", "Xbox 360 program", "xbox360"), (b"XEX1", "Xbox 360 program", "xbox360"), (b"CON ", "Xbox 360 package", "xbox360"),
             (b"LIVE", "Xbox 360 package", "xbox360"), (b"PIRS", "Xbox 360 package", "xbox360"), (b"XBEH", "original Xbox program", "xbox"),
             (b"PS-X EXE", "PS1 program", "ps1"), (b"\0PBP", "PSP package (can hold a PS1 game)", "psp"), (b"\x7fPKG", "PSP or Vita package", ""),
             (b"\x7fCNT", "PS4 package", "ps4"), (b"\x7fFIH", "PS5 package", "ps5"), (b"NSO0", "Switch program", "arm"), (b"\0asm", "WebAssembly", "wasm"),
             (b"\x80\x37\x12\x40", "N64 cartridge", "n64"), (b"\x37\x80\x40\x12", "N64 cartridge", "n64"), (b"\x40\x12\x37\x80", "N64 cartridge", "n64"))
    for magic, what, route in fixed:
        if head.startswith(magic):
            return what, route
    if head[16:20] == b"NRO0":
        return "Switch homebrew", "arm"
    if head[0x1C:0x20] == b"\xc2\x33\x9f\x3d" or head[0x18:0x1C] == b"\x5d\x1c\x9e\xa3":
        return "GameCube or Wii disc", "nintendo-ppc"
    if head[0x100:0x104] in (b"NCSD", b"NCCH"):
        return "3DS program", "arm"
    if head[:4] == b"PK\x03\x04" and low.endswith((".apk", ".xapk", ".aab")):
        return "Android app", "arm"
    return "", ""


def disc_kind(path: Path) -> Tuple[str, str]:
    """A disc image of a PlayStation or Xbox game, by what is written at the fixed places."""
    size = path.stat().st_size
    with open(path, "rb") as fh:
        for base in (0x10000, 0x2090000, 0xFDA0000, 0x18310000):           # where the Xbox file system starts on the different discs
            if size > base:
                fh.seek(base)
                if fh.read(20) == b"MICROSOFT*XBOX*MEDIA":
                    return ("Xbox 360 disc", "xbox360") if base != 0x18310000 else ("original Xbox disc", "xbox")
        for start, step in ((0x8000, 2048), (0x9318, 2352), (0x9310, 2352)):  # plain sectors, raw CD sectors (mode 2, mode 1)
            fh.seek(start)
            volume = fh.read(2048)
            if volume[1:6] != b"CD001":
                continue
            if volume[8:19] == b"PSP GAME   ":
                return "PSP disc", "psp"
            fh.seek(0)
            begin = fh.read(8 * 1024 * 1024)
            if volume[8:19] != b"PLAYSTATION":                 # homebrew discs name another system, the licence sector stays
                return ("PS1 disc", "ps1") if re.search(rb"Licensed\s+by\s+Sony Computer Ente", begin[:16 * 2352]) else ("", "")
            if b"BOOT2" in begin:
                return "PS2 disc", "ps2"
            if re.search(rb"BOOT\s*=\s*cdrom", begin) or step == 2352:
                return "PS1 disc", "ps1"
            return "PS2 or PS1 disc", "ps2"
    return "", ""


def _walk(root: Path) -> Iterator[Tuple[str, Path]]:
    for folder, dirs, names in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
        for n in sorted(names):
            p = Path(folder) / n
            yield p.relative_to(root).as_posix(), p


def _apk_cpus(path: Path) -> List[str]:
    import zipfile
    with zipfile.ZipFile(path) as z:
        return sorted({n.split("/")[1] for n in z.namelist() if n.startswith("lib/") and n.count("/") >= 2})


def port_check(folder: Path) -> Dict[str, Any]:
    """Reads the files only; it does not run anything."""
    root = Path(folder)
    if not root.exists():
        raise FileNotFoundError(f"{root} does not exist")
    files = [(root.name, root)] if root.is_file() else list(_walk(root))[:MAX_FILES + 1]
    cut = len(files) > MAX_FILES
    programs: List[Dict[str, Any]] = []
    needs: Dict[str, int] = {}
    engines, protection, routes = set(), set(), {}
    seen: Dict[str, str] = {}
    problems: Dict[str, List[str]] = {}
    total = sources = 0
    largest: Tuple[int, str] = (0, "")

    def note(kind: str, what: str) -> None:
        problems.setdefault(kind, []).append(what)

    for rel, path in files[:MAX_FILES]:
        try:
            size = path.stat().st_size
            total += size
            largest = max(largest, (size, rel))
            low = rel.lower()
            engines.update(n for rx, n in ENGINES if re.search(rx, low))
            protection.update(n for rx, n in PROTECTION if re.search(rx, low))
            if low in seen and seen[low] != rel:
                note("names that differ only in upper and lower case", f"{seen[low]} / {rel}")
            seen[low] = rel
            if rel.count("/") >= 8:
                note("more than 8 folders deep (creating such a file failed once on a console)", rel)
            if not rel.isascii():
                note("names with characters outside ASCII (not tested on a console)", rel)
            if size >= 1 << 32:
                note("files of 4 GB and more (a FAT32 USB drive cannot hold them)", rel)
            if low.endswith(SOURCE_EXT):
                sources += 1
                if size <= 2 * 1024 * 1024:
                    text = path.read_text(encoding="utf-8", errors="ignore")
                    for rx, n in SOURCE_NEEDS:
                        if re.search(rx, text, re.I if "include" in rx else 0):
                            needs[n] = needs.get(n, 0) + 1
                continue
            with open(path, "rb") as fh:
                head = fh.read(HEAD)
                what, route = program_kind(head, rel)
                if not what and low.endswith((".iso", ".bin", ".img")) and size > 0x9400:
                    what, route = disc_kind(path)
                if not what:
                    if low.endswith("ps3_game/param.sfo"):
                        what, route = "PS3 game folder", "ps3"
                    else:
                        continue
                p: Dict[str, Any] = {"file": rel, "what": what, "bytes": size}
                if route == "pc":                              # Windows, .NET, Xbox One or Windows CE
                    try:
                        info = pe_info(head + fh.read(512 * 1024 * 1024))
                    except (ValueError, struct.error, IndexError):
                        p["note"] = "headers not readable (old DOS program, damaged or packed)"
                        programs.append(p)
                        continue
                    route = "dotnet" if info["dotnet"] else {"x64": "pc-x64", "x86": "pc-x86", "arm": "arm"}.get(info["cpu"], "")
                    p["cpu"] = info["cpu"]
                    names = sorted({n for d in info["dlls"] for rx, n in DLL_NEEDS if re.match(rx, d)})
                    for n in names:
                        needs[n] = needs.get(n, 0) + 1
                    if low.endswith(".exe"):
                        p["needs"] = names
                elif what == "Android app":
                    try:
                        p["cpu"] = _apk_cpus(path)
                        if any(c.startswith("x86_64") for c in p["cpu"]):
                            route, p["note"] = "linux-x64", "holds code for the same kind of CPU as the PS5, built for Android"
                        elif not p["cpu"]:
                            p["note"] = "no native code: Java or Kotlin only"
                    except Exception:
                        p["note"] = "archive not readable"
                p["route"] = route
                programs.append(p)
        except OSError as e:
            note("files that could not be read", f"{rel}: {e.strerror}")
    if sources >= 3:
        routes["source"] = ROUTES["source"]
    main = [p for p in programs if not p["file"].lower().endswith((".dll", ".so", ".prx", ".sprx"))] or programs
    for p in main:
        if p.get("route") in ROUTES:
            routes[p["route"]] = ROUTES[p["route"]]
    main.sort(key=lambda p: -p["bytes"])
    return {
        "files": min(len(files), MAX_FILES), "not_all_files": cut, "bytes": total, "largest_file": {"file": largest[1], "bytes": largest[0]},
        "programs": main[:MAX_NAMED], "program_count": len(main), "library_count": len(programs) - len(main) if main is not programs else 0, "source_files": sources, "engines": sorted(engines),
        "needs": [k for k, _ in sorted(needs.items(), key=lambda x: -x[1])], "anti_cheat_or_drm": sorted(protection),
        "problems": {k: {"count": len(v), "first": v[:5]} for k, v in problems.items()}, "ways": routes,
        "note": "A hint from the files only, nothing was run. Use games you own, and do not publish their files. Tools, speed and lessons: references/porting.md of the skill, docs/PORTING.md",
    }


# --- folders over FTP
def remote_path_ok(path: str) -> bool:
    return any(path.startswith(r) and len(path) > len(r) for r in ("/data/", "/mnt/usb0/")) and ".." not in path.split("/")


def _remote_files(ftp: ftplib.FTP, base: str, state: Dict[str, int], rel: str = "", depth: int = 0) -> Dict[str, int]:
    """Files below base with their size (LIST, like `ls -l`)."""
    lines: List[str] = []
    try:
        ftp.cwd(posixpath.join(base, rel) if rel else base)
        ftp.retrlines("LIST", lines.append)
    except ftplib.error_perm:
        return state
    folders = []
    for line in lines:
        parts = line.split(None, 8)
        if len(parts) < 9 or parts[8] in (".", "..") or line[0] not in "-d":
            continue
        child = f"{rel}/{parts[8]}" if rel else parts[8]
        if line[0] == "d":
            folders.append(child)
        else:
            state[child] = int(parts[4])
    for f in folders:
        if depth < 32 and len(state) < MAX_FILES:
            _remote_files(ftp, base, state, f, depth + 1)
    return state


def sync_folder(connect: Callable[[], ftplib.FTP], direction: str, local: Path, remote: str, state_dir: Path, dry_run: bool = False,
                max_s: float = 240) -> Dict[str, Any]:
    """Copies the files that are missing, have another size, or changed on the PC since the last time. It deletes nothing.
    A large folder is done in parts: call it again while `more` is true."""
    if direction not in ("put", "get"):
        return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": "direction is put (PC to console) or get (console to PC)"}
    remote = posixpath.normpath(remote)
    if not remote_path_ok(remote):
        return {"ok": False, "code": "E_PATH_FORBIDDEN", "data": {}, "hint": "remote must be a folder below /data/ or /mnt/usb0/"}
    local = Path(local)
    if direction == "put" and not local.is_dir():
        return {"ok": False, "code": "E_FILE_NOT_FOUND", "data": {}, "hint": f"{local} is not a folder"}
    import hashlib
    note = Path(state_dir) / (hashlib.sha256(f"{local.resolve()}|{remote}".encode()).hexdigest()[:24] + ".json")
    try:
        known: Dict[str, List[int]] = json.loads(note.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        known = {}
    t0, sent, copied, failed = time.monotonic(), 0, [], []
    ftp = connect()
    try:
        there = _remote_files(ftp, remote, {})
        ftp.voidcmd("TYPE I")
        if direction == "put":
            here = {rel: p.stat() for rel, p in _walk(local)}
            todo = [r for r, s in here.items() if there.get(r) != s.st_size or (r in known and known[r] != [s.st_size, s.st_mtime_ns])]
            size_of = {r: here[r].st_size for r in todo}
        else:
            bad = [r for r in there if r.startswith("/") or ".." in r.split("/") or re.search(r'[<>:"|?*\\]', r)]
            failed += [{"file": r, "why": "name not allowed on the PC"} for r in bad]
            todo = [r for r, s in there.items() if r not in bad and not ((local / r).is_file() and (local / r).stat().st_size == s)]
            size_of = {r: there[r] for r in todo}
        total = len(there) if direction == "get" else len(here)
        plan = {"files_total": total, "files_to_copy": len(todo), "bytes_to_copy": sum(size_of.values())}
        if dry_run:
            return {"ok": True, "code": "E_OK", "data": {**plan, "files": todo[:50], "dry_run": True}, "hint": ""}
        made = set()
        for rel in todo:
            if time.monotonic() - t0 > max_s:
                break
            try:
                if direction == "put":
                    folder = posixpath.dirname(posixpath.join(remote, rel))
                    parts = folder.strip("/").split("/")
                    for i in range(2, len(parts) + 1):
                        d = "/" + "/".join(parts[:i])
                        if d not in made and remote_path_ok(d + "/"):
                            made.add(d)
                            try:
                                ftp.mkd(d)
                            except ftplib.error_perm:
                                pass        # it exists; otherwise STOR fails and says why
                    before = (local / rel).stat()
                    with open(local / rel, "rb") as fh:
                        ftp.storbinary("STOR " + posixpath.join(remote, rel), fh, blocksize=1 << 20)
                    if ftp.size(posixpath.join(remote, rel)) != before.st_size:
                        raise OSError("the size on the console is different")
                    known[rel] = [before.st_size, before.st_mtime_ns]
                else:
                    target = local / rel
                    target.parent.mkdir(parents=True, exist_ok=True)
                    part = target.with_name(target.name + ".part")
                    with open(part, "wb") as fh:
                        ftp.retrbinary("RETR " + posixpath.join(remote, rel), fh.write, blocksize=1 << 20)
                    if part.stat().st_size != there[rel]:
                        raise OSError("incomplete")
                    os.replace(part, target)
                copied.append(rel)
                sent += size_of[rel]
            except ftplib.error_perm as e:
                failed.append({"file": rel, "why": str(e)})
            except OSError as e:
                failed.append({"file": rel, "why": str(e)})
                if not isinstance(e, FileNotFoundError) and "size" not in str(e) and "incomplete" not in str(e):
                    break                   # connection lost or disk full
        if direction == "put" and copied:
            note.parent.mkdir(parents=True, exist_ok=True)
            note.write_text(json.dumps(known), encoding="utf-8")
    finally:
        try:
            ftp.quit()
        except Exception:
            ftp.close()
    s = max(0.001, time.monotonic() - t0)
    more = len(copied) + len([f for f in failed if f["file"] in size_of]) < len(todo)
    return {"ok": not failed, "code": "E_OK" if not failed else "E_PARTIAL",
            "data": {**plan, "copied": len(copied), "bytes": sent, "seconds": round(s, 1), "mb_per_s": round(sent / s / 1e6, 1), "more": more,
                     "first_files": copied[:20], "failed": failed[:20]},
            "hint": "call it again for the rest" if more else ""}


# --- memory and temperature over time
def perf_record(client: Any, seconds: float, interval: float = 1.0, out_path: Optional[Path] = None, sleep: Callable[[float], None] = time.sleep) -> Dict[str, Any]:
    seconds, interval = min(300.0, max(2.0, seconds)), max(0.5, interval)
    t0, rows, pid, end = time.monotonic(), [], None, "time is up"
    while True:
        st = client.request_json("GET", "/console/status")
        perf = client.request_json("GET", "/perf")
        if not (st.get("ok") and perf.get("ok")):
            bad = st if not st.get("ok") else perf
            if not rows:
                return bad
            end = "no answer"
            break
        now = st["data"].get("pid") if st["data"].get("running") else None
        if pid is None:
            pid = now
            if pid is None:
                return {"ok": False, "code": "E_NO_ACTIVE_GAME", "data": {}, "hint": "No game runs"}
        elif now != pid:
            end = "the game ended: " + str((st["data"].get("last_run") or {}).get("reason", ""))
            break
        d = perf["data"]
        rows.append((time.monotonic() - t0, d.get("game_rss_bytes", 0), d.get("soc_temp_c", 0), d.get("cpu_temp_c", 0)))
        if time.monotonic() - t0 >= seconds:
            break
        sleep(interval)
    if not rows:
        return {"ok": False, "code": "E_NO_ACTIVE_GAME", "data": {}, "hint": end}
    mem = [r[1] / 1048576 for r in rows]
    n, tm, mm = len(rows), sum(r[0] for r in rows) / len(rows), sum(mem) / len(mem)
    var = sum((r[0] - tm) ** 2 for r in rows)
    slope = sum((r[0] - tm) * (m - mm) for r, m in zip(rows, mem)) / var * 60 if var else 0.0
    if out_path:
        Path(out_path).parent.mkdir(parents=True, exist_ok=True)
        Path(out_path).write_text("seconds,game_mib,soc_c,cpu_c\n" + "".join(f"{r[0]:.1f},{r[1] / 1048576:.1f},{r[2]},{r[3]}\n" for r in rows), encoding="utf-8")
    return {"ok": True, "code": "E_OK", "hint": "", "data": {
        "samples": n, "seconds": round(rows[-1][0], 1), "ended": end, "pid": pid,
        "game_mib": {"first": round(mem[0], 1), "last": round(mem[-1], 1), "lowest": round(min(mem), 1), "highest": round(max(mem), 1)},
        "mib_per_minute": round(slope, 1), "soc_c_highest": max(r[2] for r in rows), "cpu_c_highest": max(r[3] for r in rows),
        "file": str(out_path or ""),
        "meaning": "game_mib is the game's resident memory as the kernel counts it; growth in one short run alone does not prove a leak: compare the same place in the game twice"}}
