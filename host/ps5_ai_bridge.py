#!/usr/bin/env python3
"""
ps5_ai_bridge.py - Host CLI & MCP (Model Context Protocol) Bridge for ps5_mod_env.elf

Zero required external dependencies (auto-detects optional capstone / Pillow,
falling back cleanly to llvm-objdump/objdump and Windows WIC .NET PresentationCore).
"""

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import tempfile
import time
import xml.etree.ElementTree as ET
import zipfile
import zlib
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

HOST_DIR = Path(__file__).resolve().parent
# Overrides for an installed copy whose own folder is replaced by an update (the Claude Code plugin sets both)
PROFILES_DIR = Path(os.environ.get("PS5MOD_PROFILES") or HOST_DIR / "profiles")
CACHE_DIR = Path(os.environ.get("PS5MOD_CACHE") or HOST_DIR / "cache")

# Optional acceleration libraries
try:
    import capstone  # type: ignore
    HAS_CAPSTONE = True
except ImportError:
    HAS_CAPSTONE = False


# =============================================================================
# 1. REST & Binary TCP Client
# =============================================================================

from ps5mod import PS5Client, __version__, convert_screenshot, verify_sprx  # noqa: E402,F401
from ps5mod import calls as call_record  # noqa: E402
from ps5mod import guestram, klog_record, portkit  # noqa: E402
from ps5mod import release as daemon_release  # noqa: E402
from ps5mod.screenshot import HAS_PILLOW  # noqa: E402,F401
from ps5mod.sprx_audit import (  # noqa: E402,F401
    _FORBIDDEN_LIBC_SYMS, _LIBKERNEL_SYSCALLS, _NID_RE,
)


# =============================================================================
# 2. Sony NID Preflight Auditor (Hardware Rule #4)
# =============================================================================

# =============================================================================
# 3. Host-Side RE: Disassembler, Strings, LEA [rip+disp32] XREFs, Pointer Chains
# =============================================================================

def debug_disasm(code: bytes, base_addr: int = 0, max_insns: int = 64) -> List[Dict[str, Any]]:
    if HAS_CAPSTONE:
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        out = []
        for idx, ins in enumerate(md.disasm(code, base_addr)):
            if idx >= max_insns:
                break
            out.append({
                "addr": hex(ins.address),
                "bytes": ins.bytes.hex(),
                "mnemonic": ins.mnemonic,
                "op_str": ins.op_str,
            })
        return out

    # Fallback 1: llvm-objdump / objdump
    objdump = shutil.which("llvm-objdump") or shutil.which("objdump")
    if not objdump and Path(r"C:\msys64\ucrt64\bin\llvm-objdump.exe").exists():
        objdump = r"C:\msys64\ucrt64\bin\llvm-objdump.exe"
    if objdump:
        with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as tf:
            tf.write(code)
            tmp_path = tf.name
        try:
            cmd = [objdump, "-D", "-b", "binary", "-m", "i386:x86-64", f"--adjust-vma={hex(base_addr)}", tmp_path]
            if "llvm-objdump" in objdump.lower():
                cmd = [objdump, "-D", "-b", "binary", "-m", "x86-64", f"--adjust-vma={hex(base_addr)}", tmp_path]
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=10)
            out = []
            for line in proc.stdout.splitlines():
                m = re.match(r"^\s*([0-9a-fA-F]+):\s+((?:[0-9a-fA-F]{2}\s)+)\s*(.+)$", line)
                if m:
                    parts = m.group(3).strip().split(None, 1)
                    out.append({
                        "addr": hex(int(m.group(1), 16)),
                        "bytes": m.group(2).replace(" ", ""),
                        "mnemonic": parts[0] if parts else "",
                        "op_str": parts[1] if len(parts) > 1 else "",
                    })
                    if len(out) >= max_insns:
                        break
            if out:
                return out
        except Exception:
            pass
        finally:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass

    # Fallback 2: Minimal built-in x86-64 opcode decoder (NOP, RET, INT3, CALL, JMP, LEA [rip+disp32])
    out = []
    i = 0
    while i < len(code) and len(out) < max_insns:
        b = code[i]
        addr = base_addr + i
        if b == 0x90:
            out.append({"addr": hex(addr), "bytes": "90", "mnemonic": "nop", "op_str": ""})
            i += 1
        elif b == 0xC3:
            out.append({"addr": hex(addr), "bytes": "c3", "mnemonic": "ret", "op_str": ""})
            i += 1
        elif b == 0xCC:
            out.append({"addr": hex(addr), "bytes": "cc", "mnemonic": "int3", "op_str": ""})
            i += 1
        elif b in (0xE8, 0xE9) and i + 5 <= len(code):
            rel = struct.unpack_from("<i", code, i + 1)[0]
            mn = "call" if b == 0xE8 else "jmp"
            out.append({"addr": hex(addr), "bytes": code[i:i+5].hex(), "mnemonic": mn, "op_str": hex(addr + 5 + rel)})
            i += 5
        elif b in (0x48, 0x4C) and i + 7 <= len(code) and code[i + 1] == 0x8D and (code[i + 2] & 0xC7) == 0x05:
            disp = struct.unpack_from("<i", code, i + 3)[0]
            reg_idx = ((code[i + 2] >> 3) & 7) + (8 if b == 0x4C else 0)
            regs = ["rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"]
            out.append({"addr": hex(addr), "bytes": code[i:i+7].hex(), "mnemonic": "lea",
                        "op_str": f"{regs[reg_idx]}, [rip + {hex(disp)}] ; -> {hex(addr + 7 + disp)}"})
            i += 7
        else:
            out.append({"addr": hex(addr), "bytes": f"{b:02x}", "mnemonic": "db", "op_str": f"0x{b:02x}"})
            i += 1
    return out


def scan_strings(binary: bytes, query: str = "", min_len: int = 4, include_utf16: bool = True,
                 limit: int = 100) -> List[Dict[str, Any]]:
    results: List[Dict[str, Any]] = []
    q_low = query.lower()

    # ASCII / UTF-8 printable strings
    for m in re.finditer(rb"[\x20-\x7e]{%d,}" % min_len, binary):
        s = m.group(0).decode("ascii", errors="ignore")
        if q_low and q_low not in s.lower():
            continue
        results.append({"rva": hex(m.start()), "encoding": "ascii", "text": s[:200]})
        if len(results) >= limit:
            return results

    # UTF-16LE strings
    if include_utf16:
        pat = rb"(?:[\x20-\x7e]\x00){%d,}" % min_len
        for m in re.finditer(pat, binary):
            s = m.group(0).decode("utf-16le", errors="ignore")
            if q_low and q_low not in s.lower():
                continue
            results.append({"rva": hex(m.start()), "encoding": "utf16le", "text": s[:200]})
            if len(results) >= limit:
                return results
    return results


def scan_xrefs(binary: bytes, target_rva: int, limit: int = 64) -> List[Dict[str, Any]]:
    """
    Find x86-64 LEA r64, [rip + disp32] (48/4C 8D modrm[xx000101] disp32)
    and CALL/JMP rel32 (E8/E9 disp32) references pointing to target_rva.
    """
    xrefs: List[Dict[str, Any]] = []
    n = len(binary)
    i = 0
    while i + 5 <= n and len(xrefs) < limit:
        b = binary[i]
        # LEA reg, [rip + disp32]
        if b in (0x48, 0x4C) and i + 7 <= n and binary[i + 1] == 0x8D and (binary[i + 2] & 0xC7) == 0x05:
            disp = struct.unpack_from("<i", binary, i + 3)[0]
            if i + 7 + disp == target_rva:
                xrefs.append({"rva": hex(i), "type": "LEA_RIP", "target_rva": hex(target_rva)})
                i += 7
                continue
        # CALL / JMP rel32
        elif b in (0xE8, 0xE9):
            disp = struct.unpack_from("<i", binary, i + 1)[0]
            if i + 5 + disp == target_rva:
                xrefs.append({"rva": hex(i), "type": "CALL" if b == 0xE8 else "JMP", "target_rva": hex(target_rva)})
        i += 1
    return xrefs


def generate_unique_aob(binary: bytes, target_rva: int, min_len: int = 12, max_len: int = 32) -> Dict[str, Any]:
    """Generate a unique wildcarded x86-64 AOB signature at target_rva (masks disp32/rel32)."""
    if target_rva < 0 or target_rva + min_len > len(binary):
        return {"ok": False, "error": "target_rva out of bounds"}
    chunk = binary[target_rva : min(len(binary), target_rva + max_len)]
    # Mask 4-byte displacements on CALL/JMP (E8/E9) and RIP-relative LEA (48/4C 8D 05/0D/...)
    wild = [False] * len(chunk)
    i = 0
    while i < len(chunk):
        if chunk[i] in (0xE8, 0xE9) and i + 5 <= len(chunk):
            for k in range(i + 1, i + 5):
                wild[k] = True
            i += 5
        elif chunk[i] in (0x48, 0x4C) and i + 7 <= len(chunk) and chunk[i + 1] == 0x8D and (chunk[i + 2] & 0xC7) == 0x05:
            for k in range(i + 3, i + 7):
                wild[k] = True
            i += 7
        else:
            i += 1

    for length in range(min_len, len(chunk) + 1):
        pat = chunk[:length]
        w = wild[:length]
        # Count occurrences in binary
        matches = 0
        pos = 0
        anchor = pat[0]
        while True:
            idx = binary.find(bytes([anchor]), pos)
            if idx < 0 or idx + length > len(binary):
                break
            ok = True
            for j in range(1, length):
                if not w[j] and binary[idx + j] != pat[j]:
                    ok = False
                    break
            if ok:
                matches += 1
                if matches > 1:
                    break
            pos = idx + 1
        if matches == 1:
            tokens = ["??" if w[j] else f"{pat[j]:02X}" for j in range(length)]
            return {"ok": True, "rva": hex(target_rva), "length": length, "unique": True, "aob": " ".join(tokens)}
    tokens = ["??" if wild[j] else f"{chunk[j]:02X}" for j in range(len(chunk))]
    return {"ok": True, "rva": hex(target_rva), "length": len(chunk), "unique": False, "aob": " ".join(tokens)}


def resolve_pointer_chain(client: PS5Client, pid: Optional[int], base_rva: int, offsets: List[int]) -> Dict[str, Any]:
    """Walk a multi-level pointer chain [[ImageBase + base_rva] + off0] + off1 ..."""
    r = client.request_json("POST", "/mem/read", body={"pid": pid, "addr": base_rva, "is_rva": True, "len": 8})
    if not r.get("ok"):
        return r
    cur = struct.unpack("<Q", bytes.fromhex(r["data"]["hex"]))[0]
    steps = [{"level": 0, "ptr": hex(cur)}]
    for idx, off in enumerate(offsets):
        nxt_addr = cur + off
        if idx == len(offsets) - 1:
            return {"ok": True, "code": "E_OK", "data": {"final_addr": hex(nxt_addr), "steps": steps}, "hint": ""}
        r2 = client.request_json("POST", "/mem/read", body={"pid": pid, "addr": nxt_addr, "is_rva": False, "len": 8})
        if not r2.get("ok"):
            return r2
        cur = struct.unpack("<Q", bytes.fromhex(r2["data"]["hex"]))[0]
        steps.append({"level": idx + 1, "offset": hex(off), "ptr": hex(cur)})
    return {"ok": True, "code": "E_OK", "data": {"final_addr": hex(cur), "steps": steps}, "hint": ""}


# =============================================================================
# 4. Unified Patch Format Converter (XML <-> JSON <-> .shn <-> .mc4)
# =============================================================================

def parse_patches_any(text: str, fmt: str) -> Dict[str, Any]:
    fmt = fmt.lower().lstrip(".")
    if fmt in ("json", "mc4"):
        obj = json.loads(text)
        if "mods" in obj:  # .mc4 JSON format
            entries = []
            for mod in obj.get("mods", []):
                for mem in mod.get("memory", []):
                    entries.append({
                        "name": mod.get("name", "mod"),
                        "rva": mem.get("offset", "0x0"),
                        "orig_hex": mem.get("off", ""),
                        "new_hex": mem.get("on", ""),
                    })
            return {"title_id": obj.get("id", ""), "app_ver": obj.get("version", ""), "patches": entries}
        return obj

    if fmt in ("xml", "shn"):
        root = ET.fromstring(text)
        title_id = root.attrib.get("TitleID", root.attrib.get("Game", ""))
        app_ver = root.attrib.get("AppVer", root.attrib.get("Version", ""))
        entries = []
        # xml_prospero / GoldHEN XML
        for meta in root.findall(".//Metadata"):
            pname = meta.attrib.get("Name", "patch")
            for pl in meta.findall(".//PatchLine"):
                entries.append({
                    "name": pname,
                    "rva": pl.attrib.get("Address", "0x0"),
                    "orig_hex": pl.attrib.get("Original", ""),
                    "new_hex": pl.attrib.get("Value", ""),
                })
        # .shn format (<Cheat Text="..."><Cheatline><Offset>...</Offset><ValueOn>...</ValueOn><ValueOff>...</ValueOff></Cheatline></Cheat>)
        for cheat in root.findall(".//Cheat"):
            cname = cheat.attrib.get("Text", "cheat")
            for cl in cheat.findall(".//Cheatline"):
                off = (cl.findtext("Offset") or "0x0").strip()
                von = (cl.findtext("ValueOn") or "").strip().replace("-", "")
                voff = (cl.findtext("ValueOff") or "").strip().replace("-", "")
                entries.append({"name": cname, "rva": off, "orig_hex": voff, "new_hex": von})
        return {"title_id": title_id, "app_ver": app_ver, "patches": entries}

    raise ValueError(f"Unsupported input patch format: {fmt}")


def serialize_patches(model: Dict[str, Any], out_fmt: str) -> str:
    out_fmt = out_fmt.lower().lstrip(".")
    tid = model.get("title_id", "PPSA00000")
    ver = model.get("app_ver", "01.00")
    patches = model.get("patches", [])

    if out_fmt == "json":
        return json.dumps(model, indent=2)

    if out_fmt == "mc4":
        mc4 = {
            "name": f"{tid} Mod Pack",
            "id": tid,
            "version": ver,
            "process": "eboot.bin",
            "mods": [
                {
                    "name": p.get("name", "patch"),
                    "type": "checkbox",
                    "memory": [{"offset": str(p.get("rva", "0x0")), "on": p.get("new_hex", ""), "off": p.get("orig_hex", "")}],
                }
                for p in patches
            ],
        }
        return json.dumps(mc4, indent=2)

    if out_fmt == "xml":
        root = ET.Element("Patch", {"TitleID": tid, "AppVer": ver})
        for p in patches:
            meta = ET.SubElement(root, "Metadata", {"Name": p.get("name", "patch"), "AppVer": ver})
            pl = ET.SubElement(meta, "PatchList")
            ET.SubElement(pl, "PatchLine", {
                "Type": "bytes",
                "Address": str(p.get("rva", "0x0")),
                "Value": p.get("new_hex", ""),
                "Original": p.get("orig_hex", ""),
            })
        return ET.tostring(root, encoding="unicode")

    if out_fmt == "shn":
        root = ET.Element("Trainer", {"Game": tid, "Version": ver, "Process": "eboot.bin"})
        for p in patches:
            ch = ET.SubElement(root, "Cheat", {"Text": p.get("name", "cheat")})
            cl = ET.SubElement(ch, "Cheatline")
            ET.SubElement(cl, "Offset").text = str(p.get("rva", "0x0"))
            ET.SubElement(cl, "Section").text = "0"
            ET.SubElement(cl, "ValueOn").text = p.get("new_hex", "")
            ET.SubElement(cl, "ValueOff").text = p.get("orig_hex", "")
        return ET.tostring(root, encoding="unicode")

    raise ValueError(f"Unsupported output patch format: {out_fmt}")


def convert_patch(text: str, in_fmt: str, out_fmt: str) -> str:
    return serialize_patches(parse_patches_any(text, in_fmt), out_fmt)


# =============================================================================
# 4b. x86-64 Patch Assembler Presets & Cheat Engine (.CT) Import/Export
# =============================================================================

def assemble_patch_preset(preset: str, value: Any = 0, length: int = 1) -> Dict[str, Any]:
    """Generate verified x86-64 machine code hex for common game-modding patches."""
    p = preset.lower()
    if p == "nop":
        n = max(1, min(64, int(length)))
        return {"ok": True, "preset": p, "hex": "90" * n, "asm": f"nop x{n}"}
    if p == "ret_true":
        return {"ok": True, "preset": p, "hex": "b801000000c3", "asm": "mov eax, 1; ret"}
    if p == "ret_false":
        return {"ok": True, "preset": p, "hex": "31c0c3", "asm": "xor eax, eax; ret"}
    if p == "ret_int":
        iv = int(value) & 0xFFFFFFFFFFFFFFFF
        code = b"\x48\xb8" + struct.pack("<Q", iv) + b"\xc3"
        return {"ok": True, "preset": p, "hex": code.hex(), "asm": f"mov rax, {hex(iv)}; ret"}
    if p == "ret_float":
        fv = float(value)
        code = b"\xb8" + struct.pack("<f", fv) + b"\x66\x0f\x6e\xc0\xc3"
        return {"ok": True, "preset": p, "hex": code.hex(), "asm": f"movss xmm0, {fv}; ret"}
    if p == "jmp_short_always":
        disp = int(value)
        code = b"\xeb" + struct.pack("<b", disp)
        return {"ok": True, "preset": p, "hex": code.hex(), "asm": f"jmp short +{disp}"}
    if p == "jmp_never":
        n = max(2, min(6, int(length)))
        return {"ok": True, "preset": p, "hex": "90" * n, "asm": f"nop x{n} (disable branch)"}
    return {"ok": False, "error": f"Unknown preset: {preset}"}


def export_cheat_table(title_id: str, profile: Optional[Dict[str, Any]] = None) -> str:
    """Export per-TitleID profile offsets to a Cheat Engine .CT XML table."""
    prof = profile or load_profile(title_id)
    root = ET.Element("CheatTable", {"CheatEngineTableVersion": "45"})
    entries = ET.SubElement(root, "CheatEntries")
    eid = 1
    for name, val in sorted(prof.get("offsets", {}).items()):
        ce = ET.SubElement(entries, "CheatEntry")
        ET.SubElement(ce, "ID").text = str(eid)
        ET.SubElement(ce, "Description").text = f'"{name}"'
        ET.SubElement(ce, "VariableType").text = "4 Bytes"
        v = int(val, 0) if isinstance(val, str) else int(val)
        ET.SubElement(ce, "Address").text = f"eboot.bin+{v:X}"
        eid += 1
    return '<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(root, encoding="unicode")


def import_cheat_table(ct_xml: str, title_id: str) -> Dict[str, Any]:
    """Import entries from a Cheat Engine .CT XML table into a per-TitleID profile."""
    root = ET.fromstring(ct_xml)
    prof = load_profile(title_id)
    imported = 0
    for ce in root.findall(".//CheatEntry"):
        desc = (ce.findtext("Description") or f"entry_{imported}").strip().strip('"')
        addr = (ce.findtext("Address") or "").strip()
        if "+" in addr:
            addr = "0x" + addr.split("+", 1)[1].strip()
        if addr:
            try:
                prof["offsets"][desc] = hex(int(addr, 0))
                imported += 1
            except ValueError:
                pass
    path = save_profile(title_id, prof)
    return {"ok": True, "imported": imported, "profile_path": str(path)}


# =============================================================================
# 5. Per-Title Auto-Profiles, game_offsets.hpp & Freestanding SPRX Scaffolding
# =============================================================================

def load_profile(title_id: str) -> Dict[str, Any]:
    p = PROFILES_DIR / f"{title_id}.json"
    if p.exists():
        return json.loads(p.read_text(encoding="utf-8"))
    return {
        "title_id": title_id,
        "app_ver": "",
        "offsets": {},
        "aobs": {},
        "structs": {},
        "patches": [],
        "vfs_redirects": [],
        "macros": {},
    }


def save_profile(title_id: str, profile: Dict[str, Any]) -> Path:
    PROFILES_DIR.mkdir(parents=True, exist_ok=True)
    p = PROFILES_DIR / f"{title_id}.json"
    p.write_text(json.dumps(profile, indent=2), encoding="utf-8")
    return p


def load_symbols(title_id: str) -> List[Tuple[int, str]]:
    """Load per-TitleID Ghidra/IDA symbol table sorted by RVA."""
    p = PROFILES_DIR / f"{title_id}_symbols.json"
    if not p.exists():
        return []
    raw = json.loads(p.read_text(encoding="utf-8"))
    items = [(int(str(k), 0), str(v)) for k, v in raw.items()]
    items.sort(key=lambda x: x[0])
    return items


def save_symbols(title_id: str, sym_map: Dict[str, str]) -> Path:
    PROFILES_DIR.mkdir(parents=True, exist_ok=True)
    p = PROFILES_DIR / f"{title_id}_symbols.json"
    p.write_text(json.dumps(sym_map, indent=2), encoding="utf-8")
    return p


def resolve_symbol_rva(title_id: str, rva: int) -> Optional[str]:
    syms = load_symbols(title_id)
    if not syms or rva <= 0:
        return None
    best_addr, best_name = None, None
    for addr, name in syms:
        if addr <= rva:
            best_addr, best_name = addr, name
        else:
            break
    if best_name is None or (rva - best_addr) > 0x10000:
        return None
    diff = rva - best_addr
    return f"{best_name}+{hex(diff)}" if diff else best_name


def generate_offsets_header(title_id: str, profile: Optional[Dict[str, Any]] = None) -> str:
    prof = profile or load_profile(title_id)
    lines = [
        "#pragma once",
        "// Auto-generated by ps5_ai_bridge.py for freestanding PS5 SPRX mods",
        "#include <stdint.h>",
        "",
        f"namespace offsets_{title_id.lower()} {{",
        f'static constexpr const char* kTitleId = "{title_id}";',
        f'static constexpr const char* kAppVer  = "{prof.get("app_ver", "")}";',
        "",
    ]
    for name, val in sorted(prof.get("offsets", {}).items()):
        ident = re.sub(r"[^A-Za-z0-9_]", "_", name)
        v = int(val, 0) if isinstance(val, str) else int(val)
        lines.append(f"static constexpr uint64_t {ident} = 0x{v:x}ULL;")
    lines.append("")
    for name, aob in sorted(prof.get("aobs", {}).items()):
        ident = re.sub(r"[^A-Za-z0-9_]", "_", name)
        lines.append(f'static constexpr const char* kAob_{ident} = "{aob}";')
    lines.append("} // namespace")
    return "\n".join(lines) + "\n"


def scaffold_sprx(out_dir: Path, mod_name: str, title_id: str = "PPSA00000") -> Dict[str, str]:
    """
    Generate a freestanding C++17 PS5 SPRX mod template adhering to all PS5 hardware rules:
    - Private 16 KB RX mmap trampoline (zero shared eboot.bin cave collisions)
    - File-backed read-only mmap for large assets (flexible RAM protection)
    - Zero libc/C++ runtime imports (verified Sony libkernel NIDs only)
    """
    out_dir.mkdir(parents=True, exist_ok=True)
    safe = re.sub(r"[^A-Za-z0-9_]", "_", mod_name)

    cpp_src = f'''// Freestanding PS5 SPRX Mod Template: {safe} ({title_id})
// Rules enforced:
// 1. Zero libc/C++ runtime dependencies (freestanding + Sony libkernel NIDs only)
// 2. Private mmap scratch page (never carves shared eboot.bin caves). The PS5 kernel
//    drops PROT_EXEC from mmap(). Executable memory for your own code: a static array in this
//    module (the whole image sits in a private RWX mapping, verified on hardware), or the daemon's /exec/alloc_cave
// 3. File-backed RO mmap for large assets (preserves PS5 flexibleMemorySize)

#include <stdint.h>
#include <stddef.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include "game_offsets.hpp"

extern "C" {{
void* sceKernelMmap(void* addr, size_t len, int prot, int flags, int fd, off_t off);
int   sceKernelOpen(const char* path, int flags, int mode);
int   sceKernelClose(int fd);
}}

// Freestanding byte copy (avoids libc memcpy import -> passes Sony NID preflight)
static inline void fs_memcpy(void* dst, const void* src, size_t n) {{
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}}

// Private 16 KB data page (module_start runs once per injection)
static void* alloc_private_trampoline() {{
    return mmap(nullptr, 16384, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANON, -1, 0);
}}

// Hardware Rule #2: Map large mod assets file-backed RO (never anonymous flexible RAM)
static const void* map_asset_ro(const char* path, size_t size) {{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return nullptr;
    void* p = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    return (p == MAP_FAILED) ? nullptr : p;
}}

extern "C" int module_start(size_t argc, const void* argv) {{
    (void)argc; (void)argv;
    void* page = alloc_private_trampoline();
    if (!page || page == MAP_FAILED) return -1;
    // Set up your mod here using offsets_{title_id.lower()}::*
    return 0;
}}

extern "C" int module_stop(size_t argc, const void* argv) {{
    (void)argc; (void)argv;
    return 0;
}}
'''

    makefile_src = f'''PS5_PAYLOAD_SDK ?= /opt/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

TARGET := {safe}.sprx
CXXFLAGS := -std=c++17 -Os -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-stack-protector -fPIC -Wall

all: $(TARGET)

$(TARGET): main.cpp game_offsets.hpp
\t$(CXX) $(CXXFLAGS) -shared -nostdlib -o $@ main.cpp -lkernel
\t$(STRIP) --strip-all $@

clean:
\trm -f $(TARGET)
'''
    (out_dir / "game_offsets.hpp").write_text(generate_offsets_header(title_id), encoding="utf-8")
    (out_dir / "main.cpp").write_text(cpp_src, encoding="utf-8")
    (out_dir / "Makefile").write_text(makefile_src, encoding="utf-8")
    return {
        "dir": str(out_dir),
        "main_cpp": str(out_dir / "main.cpp"),
        "header": str(out_dir / "game_offsets.hpp"),
        "makefile": str(out_dir / "Makefile"),
    }


# =============================================================================
# 6. .jxr HDR Screenshot -> Downscaled/Cropped JPEG/PNG Converter
# =============================================================================

# =============================================================================
# 7. MCP (Model Context Protocol) JSON-RPC 2.0 Stdio Server
# =============================================================================

API_TEXT_LIMIT = 60000


def api_call(client: PS5Client, method: str, path: str, body: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
    """Generic REST call for MCP clients, which never see the PIN. Plain text answers (logs) keep their last part."""
    if method not in ("GET", "POST") or not re.fullmatch(r"/[!-~]*", path) or path.startswith("//"):
        return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": "method GET or POST; path starts with one / and has no spaces (use %20)"}
    if method == "POST":
        return client.request_json("POST", path, body=body or {})
    status, raw = client.request_raw("GET", path)
    try:
        return json.loads(raw)
    except ValueError:
        pass
    if b"\0" in raw[:4096]:
        return {"ok": False, "code": "E_BINARY", "data": {"status": status, "size": len(raw)}, "hint": "binary answer: use ps5_ftp_transfer or ps5_grab_screenshot"}
    text = raw.decode("utf-8", errors="replace")
    return {"ok": 200 <= status < 300, "code": "E_OK" if 200 <= status < 300 else f"E_HTTP_{status}",
            "data": {"status": status, "size": len(raw), "cut": len(text) > API_TEXT_LIMIT, "text": text[-API_TEXT_LIMIT:]}, "hint": ""}


MCP_TOOLS = [
    {"name": "ps5_capabilities", "description": "Get PS5 daemon capabilities, ports, services, and optimal workflows.", "inputSchema": {"type": "object", "properties": {}}},
    {"name": "ps5_snapshot", "description": "Single-call PS5 state bundle (TitleID, PID, ImageBase, perf, modules, patches, freezes, VFS, logs).", "inputSchema": {"type": "object", "properties": {"capture": {"type": "boolean"}}}},
    {"name": "ps5_delta", "description": "Low-token delta update since log cursor & frame hash.", "inputSchema": {"type": "object", "properties": {"since_id": {"type": "integer"}, "frame_hash": {"type": "string"}}}},
    {"name": "ps5_wait_until", "description": "Server-side blocking wait for process_active, log_regex, or mem_equals.", "inputSchema": {"type": "object", "properties": {"condition": {"type": "string"}, "timeout_ms": {"type": "integer"}, "title_id": {"type": "string"}, "regex": {"type": "string"}}}},
    {"name": "ps5_wait_event", "description": "Wait on the console for a new line in a log file and/or for the end of the game (up to 300 s). Answers at once with event match, exit, crash or timeout, so a crash during a level load is noticed. Pass the returned offset to the next call to miss no line. Needs daemon 1.3.2 or newer.", "inputSchema": {"type": "object", "properties": {"path": {"type": "string", "description": "Log file on the console; omit to wait only for the end of the game"}, "pattern": {"type": "string", "description": "Extended regular expression; omit = any new line"}, "timeout": {"type": "integer", "description": "Seconds, default 60, at most 300"}, "offset": {"type": "integer", "description": "offset field of an earlier answer; omit = only lines written from now on"}, "title_id": {"type": "string"}, "start_timeout": {"type": "integer", "description": "Seconds to wait for the game to start, default 10"}, "need_game": {"type": "boolean", "description": "false = wait for the log line even when no game runs"}}}},
    {"name": "ps5_mem_read", "description": "XOM-safe memory read (supports RVA or VA). Refuses direct-memory (device) pages unless allow_device=true.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "len": {"type": "integer"}, "allow_device": {"type": "boolean", "description": "Allow reading direct-memory (device) pages. Can hang the console: leave false."}}, "required": ["addr"]}},
    {"name": "ps5_mem_write", "description": "Safety-guarded memory write (auto save backup on first write).", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "hex": {"type": "string"}}, "required": ["addr", "hex"]}},
    {"name": "ps5_scan_aob", "description": "In-ELF wildcard AOB scan. Skips GPU/direct-memory regions and executable images over 32 MB by default (a live scan of those has hung the daemon): give a start/end window or search a dump on the host.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "pattern": {"type": "string"}, "max_results": {"type": "integer"}, "start": {"type": "string", "description": "Only scan from this address (window)"}, "end": {"type": "string", "description": "Only scan up to this address"}, "include_image": {"type": "boolean", "description": "Also scan executable images over 32 MB live. NOT stable (hung the daemon): prefer a dump or a start/end window."}, "include_device": {"type": "boolean", "description": "Also scan direct memory. Can hang the console."}}, "required": ["pattern"]}},
    {"name": "ps5_watchpoint", "description": "Set DR0-DR7 hardware watchpoint with mandatory crash-safe cleanup.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "size": {"type": "integer"}, "access": {"type": "string"}, "timeout_ms": {"type": "integer"}}, "required": ["addr"]}},
    {"name": "ps5_patch_probe", "description": "Apply patch with original-bytes guard, AOB fallback, and auto-revert probe window.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "name": {"type": "string"}, "addr": {"type": "string"}, "orig_hex": {"type": "string"}, "new_hex": {"type": "string"}, "aob_fallback": {"type": "string"}, "probe_ms": {"type": "integer"}}, "required": ["addr", "new_hex"]}},
    {"name": "ps5_verify_sprx", "description": "Host-side Sony NID preflight auditor for .sprx/.elf binaries.", "inputSchema": {"type": "object", "properties": {"path": {"type": "string"}}, "required": ["path"]}},
    {"name": "ps5_inject_sprx", "description": "Audit NIDs, upload, and inject .sprx into active game.", "inputSchema": {"type": "object", "properties": {"local_path": {"type": "string"}, "remote_path": {"type": "string"}, "pid": {"type": "integer"}, "manual_map": {"type": "boolean", "description": "omit = system loader then manual mapper; true = manual mapper; false = system loader only, returns its error code"}}, "required": ["local_path", "remote_path"]}},
    {"name": "ps5_dlsym_batch", "description": "Resolve many symbols in one request. modules are tried in order for each symbol.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "symbols": {"type": "array", "items": {"type": "string"}}, "modules": {"type": "array", "items": {"type": "string"}}, "module": {"type": "string"}, "is_nid": {"type": "boolean"}}, "required": ["symbols"]}},
    {"name": "ps5_fs_chmod", "description": "Change permissions of a file under /data or /mnt/usb0 (mode is an octal string such as 755).", "inputSchema": {"type": "object", "properties": {"path": {"type": "string"}, "mode": {"type": "string"}}, "required": ["path", "mode"]}},
    {"name": "ps5_disasm_local", "description": "Disassemble x86-64 hex bytes locally on host.", "inputSchema": {"type": "object", "properties": {"hex": {"type": "string"}, "base_addr": {"type": "string"}, "max_insns": {"type": "integer"}}, "required": ["hex"]}},
    {"name": "ps5_scan_xrefs_local", "description": "Search cached eboot.bin for LEA [rip+disp32] and CALL/JMP XREFs.", "inputSchema": {"type": "object", "properties": {"eboot_path": {"type": "string"}, "target_rva": {"type": "string"}}, "required": ["eboot_path", "target_rva"]}},
    {"name": "ps5_convert_patch", "description": "Convert patches between XML, JSON, .shn, and .mc4.", "inputSchema": {"type": "object", "properties": {"content": {"type": "string"}, "in_fmt": {"type": "string"}, "out_fmt": {"type": "string"}}, "required": ["content", "in_fmt", "out_fmt"]}},
    {"name": "ps5_resolve_pointer", "description": "Resolve a multi-level pointer chain [[ImageBase+base_rva]+off0]+...", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "base_rva": {"type": "string"}, "offsets": {"type": "array", "items": {"type": "string"}}}, "required": ["base_rva", "offsets"]}},
    {"name": "ps5_profile_update", "description": "Persist discovered offsets/AOBs/patches into per-TitleID profile.", "inputSchema": {"type": "object", "properties": {"title_id": {"type": "string"}, "offsets": {"type": "object"}, "aobs": {"type": "object"}, "app_ver": {"type": "string"}}, "required": ["title_id"]}},
    {"name": "ps5_gen_header", "description": "Generate #include-ready game_offsets.hpp for a TitleID profile.", "inputSchema": {"type": "object", "properties": {"title_id": {"type": "string"}}, "required": ["title_id"]}},
    {"name": "ps5_scaffold_sprx", "description": "Generate freestanding PS5 SPRX mod template with private 16KB RX trampoline & RO mmap.", "inputSchema": {"type": "object", "properties": {"mod_name": {"type": "string"}, "title_id": {"type": "string"}, "out_dir": {"type": "string"}}, "required": ["mod_name", "out_dir"]}},
    {"name": "ps5_convert_screenshot", "description": "Convert PS5 .jxr HDR screenshot to cropped/downscaled JPEG/PNG.", "inputSchema": {"type": "object", "properties": {"in_path": {"type": "string"}, "out_path": {"type": "string"}, "max_dim": {"type": "integer"}}, "required": ["in_path", "out_path"]}},
    {"name": "ps5_grab_screenshot", "description": "Take a screenshot and save it on the PC as JPEG/PNG. Uses the virtual controller that is connected, or connects one (that disconnects the person's controller) and leaves it connected: do not open and close it around each screenshot. Never returns an old picture as a new one (E_NO_NEW_CAPTURE).", "inputSchema": {"type": "object", "properties": {"out_path": {"type": "string"}, "trigger": {"type": "boolean", "description": "false: only fetch the newest picture that exists"}, "open_pad": {"type": "boolean", "description": "Default true. false while the person is playing: no virtual controller is connected for it"}, "max_dim": {"type": "integer"}}, "required": ["out_path"]}},
    {"name": "ps5_dissect_struct", "description": "Low-token struct dissector: auto-classifies vtables/heap_ptrs/f32/i32, or returns ONLY changed offsets with diff_prev=true.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "size": {"type": "integer"}, "diff_prev": {"type": "boolean"}}, "required": ["addr"]}},
    {"name": "ps5_proc_modules", "description": "Compact list of loaded .sprx/eboot modules with base & size (10x smaller than raw VM_MAP).", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}}}},
    {"name": "ps5_dlsym", "description": "Resolve a symbol or 11-char Sony NID inside a loaded module of the target process.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "module": {"type": "string"}, "symbol": {"type": "string"}, "is_nid": {"type": "boolean"}}, "required": ["module", "symbol"]}},
    {"name": "ps5_import_symbols", "description": "Import Ghidra/IDA RVA->function_name map for a TitleID so watchpoints and disassembly auto-annotate.", "inputSchema": {"type": "object", "properties": {"title_id": {"type": "string"}, "symbols": {"type": "object"}}, "required": ["title_id", "symbols"]}},
    {"name": "ps5_investigate", "description": "1-shot AI macro: reads memory (i32/f32/u64), optionally arms a short watchpoint (with XMM0-7), disassembles hitting RIP locally, and annotates with symbols.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "title_id": {"type": "string"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "watch_ms": {"type": "integer"}}, "required": ["addr"]}},
    {"name": "ps5_hook_install", "description": "Install live inline hook/detour (private 16KB trampoline) or instant ret_int/ret_float override.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "name": {"type": "string"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "mode": {"type": "string"}, "value": {"type": "integer"}, "float_val": {"type": "number"}, "detour": {"type": "string"}, "allow_unknown_prologue": {"type": "boolean", "description": "detour mode only: accept code the decoder does not know (the game can crash)"}}, "required": ["addr", "mode"]}},
    {"name": "ps5_hook_remove", "description": "Remove an active inline hook and restore original bytes.", "inputSchema": {"type": "object", "properties": {"id": {"type": "integer"}}, "required": ["id"]}},
    {"name": "ps5_scan_pointers", "description": "Fast in-PS5 pointer scanner: finds static & heap pointers pointing within max_offset of target addr.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "max_offset": {"type": "integer"}, "max_results": {"type": "integer"}}, "required": ["addr"]}},
    {"name": "ps5_debug_control", "description": "Game debugger controls: action = pause | resume | regs | step.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "action": {"type": "string"}}, "required": ["action"]}},
    {"name": "ps5_assemble_patch", "description": "Generate verified x86-64 patch bytes for presets: nop, ret_true, ret_false, ret_int, ret_float, jmp_short_always, jmp_never.", "inputSchema": {"type": "object", "properties": {"preset": {"type": "string"}, "value": {"type": "number"}, "length": {"type": "integer"}}, "required": ["preset"]}},
    {"name": "ps5_export_ct", "description": "Export a TitleID profile to a Cheat Engine .CT XML table.", "inputSchema": {"type": "object", "properties": {"title_id": {"type": "string"}}, "required": ["title_id"]}},
    {"name": "ps5_import_ct", "description": "Import a Cheat Engine .CT XML table into a TitleID profile.", "inputSchema": {"type": "object", "properties": {"title_id": {"type": "string"}, "ct_xml": {"type": "string"}}, "required": ["title_id", "ct_xml"]}},
    {"name": "ps5_ftp_transfer", "description": "Upload/download a file over the console FTP; reports bytes, seconds and average MB/s (progress lines go to stderr). direction = put | get.", "inputSchema": {"type": "object", "properties": {"direction": {"type": "string"}, "local": {"type": "string"}, "remote": {"type": "string"}}, "required": ["direction", "local", "remote"]}},
    {"name": "ps5_ftp_progress", "description": "Live progress of FTP transfers on the console: bytes, percent, MB/s, ETA. Call repeatedly while a transfer runs.", "inputSchema": {"type": "object", "properties": {}}},
    {"name": "ps5_apps_list", "description": "List all installed PS5/PS4 games & apps (TitleID, name, version) on the console.", "inputSchema": {"type": "object", "properties": {}}},
    {"name": "ps5_console_control", "description": "Full console control: action = launch | kill | suspend | resume | restart | refresh_home (starts the home screen again, for new icons; no game may run) | reboot | shutdown | toast (shows `msg` on the TV, also over a running game: for the person at the console).", "inputSchema": {"type": "object", "properties": {"action": {"type": "string"}, "title_id": {"type": "string"}, "pid": {"type": "integer"}, "msg": {"type": "string"}}, "required": ["action"]}},
    {"name": "ps5_pkg_install", "description": "Install a .pkg file from /data/ or /mnt/usb0/ (or an extracted TitleDir).", "inputSchema": {"type": "object", "properties": {"path": {"type": "string"}, "title_id": {"type": "string"}, "base_dir": {"type": "string"}}}},
    {"name": "ps5_debug_threads", "description": "List all threads (LWPID, RIP, RVA, RSP, RBP) in the active game.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}}}},
    {"name": "ps5_debug_backtrace", "description": "Unwind live call-stack backtrace (RVAs) of a game thread.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "lwpid": {"type": "integer"}}}},
    {"name": "ps5_debug_breakpoint", "description": "Set a crash-safe 1-shot INT3 software breakpoint at addr/RVA and capture GPR+XMM regs.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "is_rva": {"type": "boolean"}, "timeout_ms": {"type": "integer"}}, "required": ["addr"]}},
    {"name": "ps5_proc_files", "description": "List open file descriptors (archives, saves, sockets) in the target process.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}}}},
    {"name": "ps5_pad_send", "description": "Send Virtual DualSense button press / combo. buttons is a bit mask: Create 0x1, Options 0x8, Up 0x10, Right 0x20, Down 0x40, Left 0x80, L1 0x400, R1 0x800, Triangle 0x1000, Circle 0x2000, Cross 0x4000, Square 0x8000. Create held ~1200 ms takes a screenshot (works in games and on the home screen) (optionally with delay + read/screenshot).", "inputSchema": {"type": "object", "properties": {"buttons": {"type": "integer"}, "hold_ms": {"type": "integer"}, "delay_ms": {"type": "integer"}, "capture": {"type": "boolean"}, "require_game": {"type": "boolean", "description": "Press nothing when no game runs (after a crash the press would reach the home screen)"}}}},
    {"name": "ps5_pad_macro", "description": "Run a list of controller steps on the console in one call; it stops as soon as the game ends or crashes, so no press reaches the home screen, and closes the virtual pad at the end. Steps: {\"press\": \"cross\", \"hold_ms\": 100} (names joined with +, sticks lx/ly/rx/ry), {\"sleep\": ms}, {\"wait_log\": {\"path\", \"match\", \"timeout_ms\", \"from\": \"previous_step\"}}, {\"shot\": \"name\"}, {\"repeat\": {\"times\", \"steps\"}}. Look at a screenshot before a macro that confirms menu entries: it can start a new game over a save. Needs daemon 1.3.2 or newer.", "inputSchema": {"type": "object", "properties": {"action": {"type": "string", "description": "run (default), status or cancel"}, "steps": {"type": "array", "items": {"type": "object"}}, "name": {"type": "string", "description": "instead of steps: a macro stored as /data/ps5_mod_env/macros/<name>.json"}, "title_id": {"type": "string", "description": "Only press in this title"}, "start_timeout_ms": {"type": "integer"}, "id": {"type": "string", "description": "For status and cancel; omit = the last macro"}, "wait": {"type": "integer", "description": "Seconds to wait for the end, default 60, at most 300; still running after that: call status again"}}}},
    {"name": "ps5_pad_and_see", "description": "AI Vision-Action loop in 1 call: press Virtual DualSense button(s), wait delay_ms, and immediately grab a live screenshot to PC so the AI can decide the next button.", "inputSchema": {"type": "object", "properties": {"buttons": {"type": "integer"}, "hold_ms": {"type": "integer"}, "delay_ms": {"type": "integer"}, "out_path": {"type": "string"}, "max_dim": {"type": "integer"}, "require_game": {"type": "boolean", "description": "Press nothing when no game runs (after a crash the press would reach the home screen)"}}, "required": ["buttons"]}},
    {"name": "ps5_scan_pointer_chain", "description": "Recursive multi-level pointer scanner (depth 1-4) tracing a dynamic heap address back to static eboot.bin+RVA.", "inputSchema": {"type": "object", "properties": {"pid": {"type": "integer"}, "addr": {"type": "string"}, "max_depth": {"type": "integer"}, "max_offset": {"type": "integer"}}, "required": ["addr"]}},
    {"name": "ps5_game_restart", "description": "Restart a game for the next test in one call: keeps the last crash report, closes the game, waits until it is gone, launches it, watches it for watch_s seconds (answers at once when it exits or crashes) and takes a screenshot. Unsaved progress is lost. Another game that runs is closed only with close_other: true (ask the user first).", "inputSchema": {"type": "object", "properties": {"title_id": {"type": "string"}, "watch_s": {"type": "integer", "description": "Seconds to watch the new run, default 20, at most 300"}, "screenshot": {"type": "boolean", "description": "default true"}, "out_path": {"type": "string"}, "close_other": {"type": "boolean"}}, "required": ["title_id"]}},
    {"name": "ps5_port_check", "description": "First step of a port to the PS5: looks at a folder on this PC (a game, a program or its source code, from a PC or any console), without running anything, and says what it is, which CPU, which graphics, sound and other libraries it needs, the engine, anti-cheat, file names that make trouble on the console, and which ways to the PS5 exist.", "inputSchema": {"type": "object", "properties": {"path": {"type": "string", "description": "Folder or file on this PC"}}, "required": ["path"]}},
    {"name": "ps5_guest_ram", "description": "Make a cheat or patch for a PS1, PS2, PSP, N64 or GameCube game in an emulator, on this PC and without touching the console. action find: compares save states or memory dumps (PCSX2 .p2s, RetroArch state, raw) and lists the addresses whose value fits all of them. action code: writes the code for the emulator (pnach, cwcheat, gameshark-ps1, gameshark-n64). Steps: references/emulators.md.", "inputSchema": {"type": "object", "properties": {"action": {"type": "string", "enum": ["find", "code"]}, "console": {"type": "string", "enum": ["ps1", "ps2", "psp", "n64", "gamecube", "raw", "raw-big"]}, "dumps": {"type": "array", "items": {"type": "string"}, "description": "Files on this PC, oldest first"}, "values": {"type": "array", "items": {"type": ["number", "null"]}, "description": "The number in each dump, null = not known"}, "changes": {"type": "array", "items": {"type": "string", "enum": ["less", "greater", "changed", "same", ""]}, "description": "From each dump to the next"}, "type": {"type": "string", "enum": ["u8", "s8", "u16", "s16", "u32", "s32", "f32"]}, "program": {"type": "string", "description": "The game's ELF or PS-X EXE from the disc: finds the memory in a state, names the .pnach file"}, "offset": {"type": "string", "description": "Where the memory starts in the file, when known"}, "address": {"type": "string"}, "value": {"type": "number"}, "format": {"type": "string", "enum": ["pnach", "cwcheat", "gameshark-ps1", "gameshark-n64"]}, "name": {"type": "string"}, "serial": {"type": "string", "description": "For the file name, for example SLES-12345"}}, "required": ["action"]}},
    {"name": "ps5_sync_folder", "description": "Copy a whole folder over FTP, only the files that are missing or changed: direction put = PC to console, get = console to PC; on the console only below /data/ or /mnt/usb0/. Deletes nothing. data.more true: call it again for the rest. One file: ps5_ftp_transfer.", "inputSchema": {"type": "object", "properties": {"direction": {"type": "string", "enum": ["put", "get"]}, "local": {"type": "string"}, "remote": {"type": "string"}, "dry_run": {"type": "boolean", "description": "Only say what would be copied"}}, "required": ["direction", "local", "remote"]}},
    {"name": "ps5_perf_record", "description": "Measure the running game for a while (up to 300 s): memory first, last, lowest, highest and growth per minute, highest temperatures. Ends at once when the game ends. out_path: also write a CSV file.", "inputSchema": {"type": "object", "properties": {"seconds": {"type": "integer", "description": "default 30"}, "interval": {"type": "number", "description": "default 1"}, "out_path": {"type": "string"}}}},
    {"name": "ps5_klog_record", "description": "Record the console's log to a file on this PC, so the last lines are still there when the whole console goes down (kernel panic). It starts by itself before the first risky tool (injection, memory write, hook, payload, launch, waiting); stop keeps it off. action = start | stop | status | read (the last lines, without memory statistics). status names the kind of loss: daemon_gone, connection_refused or console_lost (crash, rest mode, power cut or network look the same). Ends with this MCP server. The file can hold private details: do not publish it unread.", "inputSchema": {"type": "object", "properties": {"action": {"type": "string", "enum": ["start", "stop", "status", "read"]}, "lines": {"type": "integer", "description": "For read, default 200"}}, "required": ["action"]}},
    {"name": "ps5_api", "description": "Call any REST endpoint of the daemon that has no tool of its own, for example GET /console/crash (last crash), POST /scan/value, GET /tester/report, GET /perf. The PIN is added for you. ps5_capabilities lists the endpoints. The rules of the other tools apply: one memory operation at a time.", "inputSchema": {"type": "object", "properties": {"method": {"type": "string", "enum": ["GET", "POST"]}, "path": {"type": "string", "description": "Path with query, for example /patch/xml_list?title_id=PPSA00000"}, "body": {"type": "object", "description": "JSON body of a POST"}}, "required": ["method", "path"]}},
    {"name": "ps5_install_daemon", "description": "Download the newest ps5-mod-env release from GitHub, check its SHA-256 and send the right ELF to the console: the normal build when the firmware is in the compatibility table or passed the check before, else the tester build. After the tester build: start a game, wait 30 seconds, call this again; after a pass it sends the normal build. Use it when the daemon does not answer. Replaces a normal daemon only with update=true (ask the user) and never while a game runs. Takes up to 2 minutes.", "inputSchema": {"type": "object", "properties": {"firmware": {"type": "string", "description": "Console firmware, for example 13.60; ask the user once"}, "update": {"type": "boolean"}, "tag": {"type": "string", "description": "A certain release instead of the newest, for example v1.3.0"}}, "required": ["firmware"]}},
    {"name": "ps5_send_payload", "description": "Send an .elf or .bin payload to the PS5 loader (auto-detects ports 9021/9020/9022/9023 or uses explicit port). With output_seconds it returns what the payload printed in that time.", "inputSchema": {"type": "object", "properties": {"output_seconds": {"type": "number", "description": "local_path only: 0 to 60"}, "local_path": {"type": "string"}, "remote_path": {"type": "string"}, "port": {"type": "integer"}}}},
    {"name": "ps5_gen_aob", "description": "Auto-generate a unique wildcarded x86-64 AOB signature from a cached eboot.bin at target_rva.", "inputSchema": {"type": "object", "properties": {"eboot_path": {"type": "string"}, "target_rva": {"type": "string"}}, "required": ["eboot_path", "target_rva"]}},
    {"name": "ps5_storage_info", "description": "Get free and total storage (MiB) on /data, /user, and /mnt/usb0.", "inputSchema": {"type": "object", "properties": {}}},
    {"name": "ps5_xml_patches", "description": "XML patch files (PS Patch System / GoldHEN / VI-Patch format) in /data/user/patches/xml_prospero|xml_orbis/<TitleID>.xml. action=list shows the patches and which match the running game version; action=apply saves the selection and applies the named patches (names=[\"*\"] = all that match the version; some are alternatives like 60 FPS / 40 FPS, so choose). Lines of type mask / mask_jump32 search the live image, so they only work on images under 32 MB.", "inputSchema": {"type": "object", "properties": {"action": {"type": "string", "enum": ["list", "apply"]}, "title_id": {"type": "string"}, "pid": {"type": "integer"}, "names": {"type": "array", "items": {"type": "string"}}}, "required": ["action", "title_id"]}},
    {"name": "ps5_pad_control", "description": "The virtual controller: action = open | close | status | reset. open takes over: a message on the TV says so and the person's controller is disconnected. Open it once, leave it connected for the whole task, close it at the end. It closes by itself after 10 minutes without use. When the person connects their controller again the answer is E_USER_HAS_PAD: stop and ask. reset = close and open again when presses do nothing. bind/evict are advanced.", "inputSchema": {"type": "object", "properties": {"action": {"type": "string"}, "takeover": {"type": "boolean", "description": "Default true; false = no message, the person's controller is not disconnected by the daemon"}, "again": {"type": "boolean", "description": "Only after the person agreed (E_USER_HAS_PAD)"}, "owner": {"type": "string", "description": "Optional name: other clients then get E_BUSY; send the same name with every press"}, "device_id": {"type": "string"}, "user_id": {"type": "integer"}}, "required": ["action"]}},
    {"name": "ps5_selftest", "description": "Run internal /selftest/run suite on PS5 daemon.", "inputSchema": {"type": "object", "properties": {}}},
]


# Hints for MCP clients: (title, kind). Taken from what each handler does, on the console and on this PC.
#   READ     changes nothing (apart from the bridge's own call record). Clients may run these in parallel, so a tool that
#            reads game memory, scans or uses the debugger is never READ: several at once have hung the console.
#   ACT      changes state or must run alone, but overwrites nothing that matters
#   DESTROY  can overwrite a file or memory, end or crash the game, install or send code, or lose data
READ, ACT, DESTROY = "read", "act", "destroy"
MCP_HINTS = {
    "ps5_capabilities": ("Daemon capabilities", READ),
    "ps5_snapshot": ("Console and game snapshot", READ),
    "ps5_delta": ("Changes since the last snapshot", READ),
    "ps5_wait_until": ("Wait for a game, log line or value", ACT),        # mem_equals polls game memory
    "ps5_wait_event": ("Wait for a log line or the end of the game", READ),   # reads one log file and the process list
    "ps5_mem_read": ("Read memory", ACT),
    "ps5_mem_write": ("Write memory", DESTROY),
    "ps5_scan_aob": ("Scan for a byte pattern", ACT),
    "ps5_watchpoint": ("Hardware watchpoint", ACT),
    "ps5_patch_probe": ("Try a patch, then revert it", DESTROY),          # a wrong patch crashes the game
    "ps5_verify_sprx": ("Check a plugin's imports", READ),
    "ps5_inject_sprx": ("Upload and inject a plugin", DESTROY),
    "ps5_dlsym_batch": ("Resolve many symbols", ACT),                     # reads the process's symbol tables
    "ps5_fs_chmod": ("Change file permissions", DESTROY),
    "ps5_disasm_local": ("Disassemble bytes on the PC", READ),
    "ps5_scan_xrefs_local": ("Find references in a dump", READ),
    "ps5_convert_patch": ("Convert a patch format", READ),
    "ps5_resolve_pointer": ("Follow a pointer chain", ACT),
    "ps5_profile_update": ("Save offsets to the title's profile", DESTROY),   # replaces values with the same name
    "ps5_gen_header": ("Generate the offsets header", READ),
    "ps5_scaffold_sprx": ("Create a plugin project", DESTROY),            # overwrites main.cpp in out_dir
    "ps5_convert_screenshot": ("Convert a screenshot", DESTROY),          # overwrites out_path
    "ps5_grab_screenshot": ("Take and save a screenshot", DESTROY),       # overwrites out_path
    "ps5_dissect_struct": ("Dissect a struct in memory", ACT),
    "ps5_proc_modules": ("List loaded modules", READ),
    "ps5_dlsym": ("Resolve a symbol", ACT),
    "ps5_import_symbols": ("Import a symbol map", DESTROY),               # replaces the stored map
    "ps5_investigate": ("Investigate an address", ACT),
    "ps5_hook_install": ("Install a hook", DESTROY),
    "ps5_hook_remove": ("Remove a hook", ACT),
    "ps5_scan_pointers": ("Scan for pointers", ACT),
    "ps5_debug_control": ("Pause, resume or step the game", ACT),
    "ps5_assemble_patch": ("Generate patch bytes", READ),
    "ps5_export_ct": ("Export a Cheat Engine table", READ),
    "ps5_import_ct": ("Import a Cheat Engine table", DESTROY),            # replaces values with the same name
    "ps5_ftp_transfer": ("Copy a file over FTP", DESTROY),                # overwrites the target
    "ps5_ftp_progress": ("FTP transfer progress", READ),
    "ps5_apps_list": ("List installed titles", READ),
    "ps5_console_control": ("Launch, close, restart or power off", DESTROY),
    "ps5_pkg_install": ("Install a package", DESTROY),
    "ps5_debug_threads": ("List game threads", ACT),
    "ps5_debug_backtrace": ("Thread backtrace", ACT),
    "ps5_debug_breakpoint": ("One-shot breakpoint", ACT),
    "ps5_proc_files": ("List open files", READ),
    "ps5_pad_send": ("Press controller buttons", DESTROY),                # a press can confirm "delete" or overwrite a save
    "ps5_pad_macro": ("Run controller steps", DESTROY),                   # presses can overwrite a save
    "ps5_pad_and_see": ("Press buttons and take a screenshot", DESTROY),  # same, and overwrites out_path
    "ps5_scan_pointer_chain": ("Scan for pointer chains", ACT),
    "ps5_game_restart": ("Close a game and start it again", DESTROY),
    "ps5_port_check": ("Check a folder before a port to the PS5", READ),
    "ps5_guest_ram": ("Find values in save states of an emulator", READ),
    "ps5_sync_folder": ("Copy changed files of a folder", DESTROY),       # overwrites files with the same name
    "ps5_perf_record": ("Measure memory and temperature", ACT),           # may write a CSV file
    "ps5_klog_record": ("Record the console log on the PC", ACT),         # writes its own files only
    "ps5_api": ("Call any daemon endpoint", DESTROY),
    "ps5_install_daemon": ("Install or update the daemon", DESTROY),
    "ps5_send_payload": ("Send a payload to the loader", DESTROY),
    "ps5_gen_aob": ("Generate a byte pattern from a dump", READ),
    "ps5_storage_info": ("Free storage", READ),
    "ps5_xml_patches": ("List or apply XML patches", DESTROY),
    "ps5_pad_control": ("Open or close the virtual controller", ACT),
    "ps5_selftest": ("Daemon self-test", ACT),                            # adds a test redirect, log lines and a pad state
}
for _tool in MCP_TOOLS:
    _title, _kind = MCP_HINTS[_tool["name"]]
    _tool["annotations"] = {"title": _title, "readOnlyHint": _kind == READ, "destructiveHint": _kind == DESTROY}


_klog: Dict[str, Any] = {"recorder": None, "auto": False}     # auto: switched on by the MCP server

# A crash of the whole console leaves nothing behind on the console: the log has to be on the PC before one of these runs
RECORD_BEFORE = frozenset((
    "ps5_mem_write", "ps5_patch_probe", "ps5_xml_patches", "ps5_inject_sprx", "ps5_hook_install", "ps5_hook_remove", "ps5_watchpoint",
    "ps5_investigate", "ps5_debug_control", "ps5_debug_breakpoint", "ps5_scan_aob", "ps5_scan_pointers", "ps5_scan_pointer_chain",
    "ps5_send_payload", "ps5_console_control", "ps5_game_restart", "ps5_pad_macro", "ps5_wait_event", "ps5_wait_until"))


def record_before(client: PS5Client, name: str) -> None:
    rec = _klog["recorder"]
    if _klog["auto"] and name in RECORD_BEFORE and not (rec and rec.running()):
        rec = _klog["recorder"] = klog_record.KlogRecorder(client, CACHE_DIR / "klog")
        rec.start()


def console_gone() -> str:
    """What the recorder found out while a tool waits: the kind of loss, or nothing."""
    rec = _klog["recorder"]
    return rec.loss if rec and rec.running() else ""


def patient(client: PS5Client, path: str, params: Dict[str, Any], wait_s: int) -> Dict[str, Any]:
    """GET that waits on the console. It ends early when the recorder sees that the console is gone: a dead console never answers."""
    box: List[Dict[str, Any]] = []
    t = threading.Thread(target=lambda: box.append(client.request_json("GET", path, params=params, timeout=wait_s + 30)), daemon=True)
    t.start()
    while t.is_alive():
        t.join(0.5)
        gone = console_gone()
        if t.is_alive() and gone:
            return {"ok": False, "code": "E_NET", "data": {"kind": gone}, "hint": "The console stopped answering during the wait"}
    return box[0] if box else {"ok": False, "code": "E_NET", "data": {}, "hint": "No answer from the console"}


def last_log_lines() -> Dict[str, Any]:
    rec = _klog["recorder"]
    if not rec or not rec.file:
        return {}
    return {"klog_file": str(rec.file), "klog_last_lines": klog_record.read_tail(rec.file, 25)}


def game_restart(client: PS5Client, args: Dict[str, Any]) -> Dict[str, Any]:
    title, t0 = str(args["title_id"]), time.monotonic()
    st = client.request_json("GET", "/console/status")
    if not st.get("ok"):
        return st
    out: Dict[str, Any] = {"closed": ""}
    now = st["data"]
    if now.get("running"):
        if now.get("title_id") != title and not args.get("close_other"):
            return {"ok": False, "code": "E_GAME_RUNNING", "data": now,
                    "hint": f"{now.get('title_id')} is running and would lose unsaved progress. Ask the user, then close_other: true"}
        killed = client.request_json("POST", "/console/kill", body={})
        if not killed.get("ok"):
            return killed
        out["closed"] = now.get("title_id")
    crash = client.request_json("GET", "/console/crash")
    if (crash.get("data") or {}).get("has_crash"):
        out["crash_before"] = crash["data"]
    while now.get("running") or now.get("ending"):
        if time.monotonic() - t0 > 40:
            return {"ok": False, "code": "E_TIMEOUT", "data": out, "hint": "The game did not end within 40 s, nothing was launched"}
        time.sleep(0.5)
        st = client.request_json("GET", "/console/status")
        if not st.get("ok"):
            return st
        now = st["data"]
    if out["closed"]:
        time.sleep(2)      # the shell still cleans up right after the process is gone
    started = client.request_json("POST", "/console/launch", body={"title_id": title})
    if not started.get("ok") and (started.get("data") or {}).get("state") not in ("already_launching", "already_running"):
        return started
    watch_s = min(300, max(0, int(args.get("watch_s", 20))))
    for starts in range(3):
        seen = patient(client, "/watch", {"title_id": title, "timeout": watch_s, "start_timeout": 30}, watch_s + 30)
        if not seen.get("ok"):
            return seen
        d = seen["data"]
        if d["event"] != "exit":
            break
        # Some titles (launchers, RetroArch) start themselves again while loading: that is not the end
        time.sleep(2)
        st = client.request_json("GET", "/console/status")
        if not (st.get("data") or {}).get("running") or st["data"].get("title_id") != title:
            break
        out["started_itself_again"] = starts + 1
    out.update(event="running" if d["event"] == "timeout" else d["event"], reason=d["reason"], crash=d["crash"], status=d["status"])
    if out["event"] != "running":
        return {"ok": False, "code": "E_GAME_ENDED", "data": out, "hint": "The game did not stay up: read data.crash and GET /console/crash before the next start"}
    if args.get("screenshot", True):
        out["screenshot"] = client.grab_screenshot(Path(args.get("out_path") or CACHE_DIR / "game_restart.jpg"))
    return {"ok": True, "code": "E_OK", "data": out, "hint": ""}


def klog_call(client: PS5Client, action: str, lines: int) -> Dict[str, Any]:
    folder = CACHE_DIR / "klog"
    rec = _klog["recorder"]
    if action == "start" and not (rec and rec.running()):
        rec = _klog["recorder"] = klog_record.KlogRecorder(client, folder)
        rec.poll()      # the answer already says whether the console is there
        rec.start()
    elif action == "stop":
        _klog["auto"] = False
        if rec:
            rec.stop()
    elif action == "read":
        path = rec.file if rec and rec.file else klog_record.newest(folder)
        if not path:
            return {"ok": False, "code": "E_FILE_NOT_FOUND", "data": {}, "hint": "nothing was recorded yet: action start"}
        return {"ok": True, "code": "E_OK", "data": {"file": str(path), "lines": klog_record.read_tail(path, lines)}, "hint": ""}
    elif action not in ("start", "stop", "status"):
        return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": "action is start, stop, status or read"}
    return {"ok": True, "code": "E_OK", "data": rec.status() if rec else {"running": False}, "hint": ""}


PAD_OPEN_TIMEOUT = 45   # an open can take half a minute; a second try in between would only wait for the first


def press(client: PS5Client, path: str, body: Dict[str, Any]) -> Dict[str, Any]:
    """Press on the virtual pad that is connected; connect one only when there is none, and leave it connected."""
    r = client.request_json("POST", path, body=body)
    if r.get("ok") and (r.get("data") or {}).get("pressed") is False:
        o = client.request_json("POST", "/pad/open", body={"takeover": True, **{k: body[k] for k in ("owner",) if k in body}}, timeout=PAD_OPEN_TIMEOUT)
        if not o.get("ok"):
            return o
        if not o["data"].get("opened"):
            return {"ok": False, "code": "E_VPAD", "data": o["data"], "hint": "The virtual pad did not open, nothing was pressed: " + str(o["data"].get("detail", ""))}
        r = client.request_json("POST", path, body=body)
    return r


def handle_mcp_call(client: PS5Client, name: str, args: Dict[str, Any]) -> Any:
    if name == "ps5_capabilities":
        return client.request_json("GET", "/ai/capabilities")
    if name == "ps5_snapshot":
        return client.request_json("GET", "/ai/snapshot", params={"capture": "1" if args.get("capture") else "0"})
    if name == "ps5_delta":
        return client.request_json("GET", "/ai/delta", params={"since_id": args.get("since_id", 0), "frame_hash": args.get("frame_hash", "0")})
    if name == "ps5_wait_until":
        return client.request_json("POST", "/wait/until", body=args)
    if name == "ps5_wait_event":
        wait_s = min(300, max(0, int(args.get("timeout", 60))))
        q = {k: args.get(k) for k in ("path", "pattern", "title_id", "offset", "start_timeout")}
        q["timeout"] = wait_s
        if args.get("need_game") is False:
            q["need_game"] = 0
        return patient(client, "/watch", q, wait_s)      # its HTTP timeout is longer than the wait: 17 s for a crash report
    if name == "ps5_mem_read":
        return client.request_json("POST", "/mem/read", body=args)
    if name == "ps5_mem_write":
        return client.request_json("POST", "/mem/write", body=args)
    if name == "ps5_scan_aob":
        return client.request_json("POST", "/scan/aob", body=args)
    if name == "ps5_watchpoint":
        return client.request_json("POST", "/watchpoint/set", body=args)
    if name == "ps5_patch_probe":
        return client.request_json("POST", "/patch/probe", body=args)
    if name == "ps5_verify_sprx":
        return verify_sprx(Path(args["path"]))
    if name == "ps5_inject_sprx":
        return client.upload_and_inject_sprx(
            Path(args["local_path"]), args["remote_path"], args.get("pid"), args.get("manual_map"))
    if name == "ps5_disasm_local":
        base = int(str(args.get("base_addr", "0")), 0)
        return debug_disasm(bytes.fromhex(args["hex"]), base, int(args.get("max_insns", 64)))
    if name == "ps5_scan_xrefs_local":
        return scan_xrefs(Path(args["eboot_path"]).read_bytes(), int(str(args["target_rva"]), 0))
    if name == "ps5_convert_patch":
        return {"converted": convert_patch(args["content"], args["in_fmt"], args["out_fmt"])}
    if name == "ps5_resolve_pointer":
        offs = [int(str(x), 0) for x in args.get("offsets", [])]
        return resolve_pointer_chain(client, args.get("pid"), int(str(args["base_rva"]), 0), offs)
    if name == "ps5_profile_update":
        prof = load_profile(args["title_id"])
        if args.get("app_ver"):
            prof["app_ver"] = args["app_ver"]
        if args.get("offsets"):
            prof["offsets"].update(args["offsets"])
        if args.get("aobs"):
            prof["aobs"].update(args["aobs"])
        p = save_profile(args["title_id"], prof)
        return {"ok": True, "profile_path": str(p), "profile": prof}
    if name == "ps5_gen_header":
        return {"ok": True, "header": generate_offsets_header(args["title_id"])}
    if name == "ps5_scaffold_sprx":
        return {"ok": True, **scaffold_sprx(Path(args["out_dir"]), args["mod_name"], args.get("title_id", "PPSA00000"))}
    if name == "ps5_convert_screenshot":
        return convert_screenshot(Path(args["in_path"]), Path(args["out_path"]), None, int(args.get("max_dim", 1280)))
    if name == "ps5_grab_screenshot":
        return client.grab_screenshot(Path(args["out_path"]), bool(args.get("trigger", True)), None, int(args.get("max_dim", 1280)),
                                      open_pad=args.get("open_pad") is not False)
    if name == "ps5_dissect_struct":
        return client.request_json("POST", "/mem/dissect", body=args)
    if name == "ps5_proc_modules":
        return client.request_json("GET", "/proc/modules", params={"pid": args.get("pid")})
    if name == "ps5_dlsym":
        return client.request_json("POST", "/proc/dlsym", body=args)
    if name == "ps5_dlsym_batch":
        return client.request_json("POST", "/proc/dlsym/batch", body=args, timeout=120)
    if name == "ps5_fs_chmod":
        return client.request_json("POST", "/fs/chmod", body=args)
    if name == "ps5_import_symbols":
        p = save_symbols(args["title_id"], args["symbols"])
        return {"ok": True, "saved": str(p), "count": len(args["symbols"])}
    if name == "ps5_investigate":
        rd = client.request_json("POST", "/mem/read", body={
            "pid": args.get("pid"), "addr": args["addr"], "is_rva": bool(args.get("is_rva", False)), "len": 8
        })
        out: Dict[str, Any] = {"ok": rd.get("ok", False), "read": rd.get("data", {})}
        if rd.get("ok") and rd["data"].get("hex"):
            raw = bytes.fromhex(rd["data"]["hex"])
            if len(raw) >= 4:
                out["i32"] = struct.unpack_from("<i", raw, 0)[0]
                out["f32"] = round(struct.unpack_from("<f", raw, 0)[0], 5)
            if len(raw) >= 8:
                out["u64"] = hex(struct.unpack_from("<Q", raw, 0)[0])
        watch_ms = int(args.get("watch_ms", 0))
        if watch_ms > 0:
            wp = client.request_json("POST", "/watchpoint/set", body={
                "pid": args.get("pid"), "addr": args["addr"], "is_rva": bool(args.get("is_rva", False)),
                "timeout_ms": watch_ms,
            })
            hits = wp.get("data", {}).get("hits", [])
            tid = args.get("title_id", "")
            for h in hits:
                if h.get("insn_hex"):
                    h["disasm"] = debug_disasm(bytes.fromhex(h["insn_hex"]), int(h["rip"], 16), 4)
                if tid and h.get("rva"):
                    sym = resolve_symbol_rva(tid, int(h["rva"], 16))
                    if sym:
                        h["symbol"] = sym
            out["watchpoint_hits"] = hits
        return out
    if name == "ps5_hook_install":
        return client.request_json("POST", "/hook/install", body=args)
    if name == "ps5_hook_remove":
        return client.request_json("POST", "/hook/remove", body=args)
    if name == "ps5_scan_pointers":
        return client.request_json("POST", "/scan/pointers", body=args)
    if name == "ps5_debug_control":
        act = args.get("action", "regs")
        if act == "regs":
            return client.request_json("GET", "/debug/regs", params={"pid": args.get("pid")})
        return client.request_json("POST", f"/debug/{act}", body={"pid": args.get("pid")})
    if name == "ps5_assemble_patch":
        return assemble_patch_preset(args["preset"], args.get("value", 0), int(args.get("length", 1)))
    if name == "ps5_export_ct":
        return {"ok": True, "ct_xml": export_cheat_table(args["title_id"])}
    if name == "ps5_import_ct":
        return import_cheat_table(args["ct_xml"], args["title_id"])
    if name == "ps5_apps_list":
        return client.request_json("GET", "/apps/list")
    if name == "ps5_console_control":
        act = args.get("action", "toast")
        return client.request_json("POST", f"/console/{act}", body=args, timeout=45 if act == "refresh_home" else None)
    if name == "ps5_ftp_progress":
        return client.request_json("GET", "/ftp/progress")
    if name == "ps5_ftp_transfer":
        if args.get("direction", "put") not in ("put", "get"):
            return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": "direction is put or get"}
        moved = ftp_transfer(client.host, client.api_key, args.get("direction", "put"), args["local"], args["remote"], quiet=True)
        return {"ok": moved["ok"], "code": "E_OK" if moved["ok"] else "E_SIZE_MISMATCH", "data": moved,
                "hint": "" if moved["ok"] else "The copy is not complete: the sizes differ"}
    if name == "ps5_pkg_install":
        if args.get("title_id"):
            return client.request_json("POST", "/pkg/install_dir", body=args)
        return client.request_json("POST", "/pkg/install", body=args)
    if name == "ps5_debug_threads":
        return client.request_json("GET", "/debug/threads", params={"pid": args.get("pid")})
    if name == "ps5_debug_backtrace":
        return client.request_json("GET", "/debug/backtrace", params={"pid": args.get("pid"), "lwpid": args.get("lwpid")})
    if name == "ps5_debug_breakpoint":
        return client.request_json("POST", "/debug/bp", body=args)
    if name == "ps5_proc_files":
        return client.request_json("GET", "/proc/files", params={"pid": args.get("pid")})
    if name == "ps5_pad_send":
        ep = "/pad/combo" if (args.get("delay_ms") or args.get("capture")) else "/pad/inject"
        return press(client, ep, args)
    if name == "ps5_pad_macro":
        action = args.get("action", "run")
        if action not in ("run", "status", "cancel"):
            return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": "action is run, status or cancel"}
        mid = args.get("id")
        if action == "cancel":
            return client.request_json("POST", "/pad/macro/cancel", body={"id": mid} if mid else {})
        if action == "run":
            started = client.request_json("POST", "/pad/macro", body={k: args[k] for k in ("steps", "name", "title_id", "start_timeout_ms", "owner", "takeover", "again", "close_pad") if k in args})
            if not started.get("ok"):
                return started
            mid = started["data"]["id"]
        wait_s = min(300, max(0, int(args.get("wait", 60))))
        return patient(client, "/pad/macro/status", {"id": mid, "wait": wait_s}, wait_s)
    if name == "ps5_pad_and_see":
        import time as _time
        pressed = press(client, "/pad/inject", {
            "buttons": int(args["buttons"]), "hold_ms": int(args.get("hold_ms", 120)), "require_game": bool(args.get("require_game", False))
        })
        if not pressed.get("ok"):
            return pressed
        delay = int(args.get("delay_ms", 350))
        if delay > 0:
            _time.sleep(delay / 1000.0)
        out_p = Path(args.get("out_path", str(CACHE_DIR / "ai_vision_step.jpg")))
        return client.grab_screenshot(out_p, trigger=True, max_dim=int(args.get("max_dim", 1280)))
    if name == "ps5_scan_pointer_chain":
        max_depth = min(4, max(1, int(args.get("max_depth", 3))))
        max_off = int(args.get("max_offset", 0x1000))
        frontier = [(args["addr"], [])]
        chains = []
        visited = set()
        for _depth in range(max_depth):
            next_frontier = []
            for target_a, offsets in frontier[:8]:
                if target_a in visited:
                    continue
                visited.add(target_a)
                r = client.request_json("POST", "/scan/pointers", body={
                    "pid": args.get("pid"), "addr": target_a, "max_offset": max_off, "max_results": 12
                })
                for p in r.get("data", {}).get("pointers", []):
                    chain_offs = [p["offset"]] + offsets
                    if p.get("static"):
                        chains.append({"base_rva": p["rva"], "offsets": chain_offs})
                    else:
                        next_frontier.append((p["ptr_addr"], chain_offs))
            frontier = next_frontier
            if not frontier or len(chains) >= 16:
                break
        return {"ok": True, "static_chains": chains, "count": len(chains)}
    if name == "ps5_port_check":
        return {"ok": True, "code": "E_OK", "data": portkit.port_check(Path(args["path"])), "hint": ""}
    if name == "ps5_guest_ram":
        try:
            return {"ok": True, "code": "E_OK", "data": guestram.run(args), "hint": ""}
        except (guestram.GuestError, OSError, KeyError, ValueError, struct.error, zipfile.BadZipFile, zlib.error) as e:
            return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": f"{type(e).__name__}: {e}" if not isinstance(e, guestram.GuestError) else str(e)}
    if name == "ps5_sync_folder":
        return portkit.sync_folder(lambda: ftp_connect(client.host, client.api_key), str(args["direction"]), Path(args["local"]), str(args["remote"]),
                                   CACHE_DIR / "sync", bool(args.get("dry_run")))
    if name == "ps5_perf_record":
        return portkit.perf_record(client, float(args.get("seconds", 30)), float(args.get("interval", 1)), Path(args["out_path"]) if args.get("out_path") else None)
    if name == "ps5_game_restart":
        return game_restart(client, args)
    if name == "ps5_klog_record":
        return klog_call(client, str(args.get("action", "")), int(args.get("lines", 200)))
    if name == "ps5_api":
        return api_call(client, str(args.get("method", "GET")).upper(), str(args.get("path", "")), args.get("body"))
    if name == "ps5_install_daemon":
        return daemon_release.install(client, str(args.get("firmware", "")), CACHE_DIR, tag=str(args.get("tag") or ""), update=bool(args.get("update")))
    if name == "ps5_send_payload":
        if args.get("local_path"):
            return client.send_payload(Path(args["local_path"]), int(args.get("port", 0)), float(args.get("output_seconds", 0)))
        return client.request_json("POST", "/payload/send", body={"path": args.get("remote_path", ""), "port": int(args.get("port", 0))})
    if name == "ps5_gen_aob":
        return generate_unique_aob(Path(args["eboot_path"]).read_bytes(), int(str(args["target_rva"]), 0))
    if name == "ps5_storage_info":
        return client.request_json("GET", "/console/storage")
    if name == "ps5_xml_patches":
        tid = args["title_id"]
        pid = args.get("pid")
        if args.get("action") == "list":
            q = f"/patch/xml_list?title_id={tid}" + (f"&pid={pid}" if pid else "")
            return client.request_json("GET", q)
        names = args.get("names") or []
        for n in names:
            if n != "*":
                client.request_json("POST", "/patch/xml_enable", body={"title_id": tid, "name": n, "enabled": True})
        body = {"title_id": tid, "names": names}
        if pid:
            body["pid"] = pid
        return client.request_json("POST", "/patch/load_xml", body=body)
    if name == "ps5_pad_control":
        act = args.get("action", "status")
        if act == "status":
            return client.request_json("GET", "/pad/status")
        if act in ("open", "reset"):
            return client.request_json("POST", f"/pad/{act}", body={"takeover": True, **args}, timeout=PAD_OPEN_TIMEOUT)
        return client.request_json("POST", f"/pad/{act}", body=args)
    if name == "ps5_selftest":
        return client.request_json("POST", "/selftest/run", body={})
    return {"ok": False, "code": "E_UNKNOWN_TOOL", "hint": f"Unknown tool: {name}"}


UNREACHABLE_AFTER = 3
_net = {"failures": 0}


def safe_mcp_call(client: PS5Client, name: str, args: Dict[str, Any]) -> Dict[str, Any]:
    """Counts requests without an answer in a row. From the third on the answer says what is down and to stop trying."""
    record_before(client, name)
    r = _safe_call(client, name, args)
    if not isinstance(r, dict) or r.get("code") not in ("E_NET", "E_CONSOLE_UNREACHABLE"):
        if isinstance(r, dict) and r.get("ok") and name not in ("ps5_klog_record",) and "data" in r:
            _net["failures"] = 0
        return r
    _net["failures"] += 1
    if _net["failures"] < UNREACHABLE_AFTER and not console_gone():     # the recorder has already tried three times
        return r
    kind = klog_record.loss_kind(klog_record.port_state(client.host, client.http_port), klog_record.port_state(client.host, 9021))
    advice = {"daemon_gone": "The console is on, the daemon is not running: ps5_install_daemon.",
              "connection_refused": "The console is on, but the daemon and the payload loader are not running: the user has to load the jailbreak and elfldr again.",
              "console_lost": "The console is not reachable at this address: off, in rest mode, crashed, on another network or its address changed."}[kind]
    return {"ok": False, "code": "E_CONSOLE_UNREACHABLE", "data": {"failures": _net["failures"], "kind": kind, **last_log_lines()},
            "hint": f"{_net['failures']} requests in a row got no answer. {advice} Stop trying: tell the user now and go on with work that needs no console."}


def _safe_call(client: PS5Client, name: str, args: Dict[str, Any]) -> Dict[str, Any]:
    """One failing tool must not end the server: the agent would lose every tool when the console goes off."""
    try:
        return handle_mcp_call(client, name, args)
    except KeyError as e:
        return {"ok": False, "code": "E_INVALID_ARG", "data": {}, "hint": f"missing argument or field: {e}"}
    except FileNotFoundError as e:
        return {"ok": False, "code": "E_FILE_NOT_FOUND", "data": {}, "hint": str(e)}
    except OSError as e:   # refused, timeout, URLError
        return {"ok": False, "code": "E_NET", "data": {}, "hint": f"No answer from the console or a file error: {e}. Do not retry in a loop"}
    except Exception as e:
        return {"ok": False, "code": "E_BRIDGE", "data": {}, "hint": f"{type(e).__name__}: {e}"}


def run_mcp_stdio(client: PS5Client) -> None:
    _klog["auto"] = True
    if hasattr(sys.stdin, "reconfigure"):       # Windows reads a pipe in the local code page: other letters in a path would break
        sys.stdin.reconfigure(encoding="utf-8", errors="replace")
    for raw_line in sys.stdin:
        line = raw_line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            continue
        if not isinstance(msg, dict) or "id" not in msg:       # a notification gets no answer
            continue
        req_id = msg["id"]
        method = msg.get("method", "")
        params = msg.get("params") or {}

        if method == "initialize":
            res = {
                "protocolVersion": "2024-11-05",
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "ps5-ai-bridge", "version": __version__},
            }
        elif method == "tools/list":
            res = {"tools": MCP_TOOLS}
        elif method == "tools/call":
            result = safe_mcp_call(client, params.get("name", ""), params.get("arguments") or {})
            call_record.record(daemon_release.STATE_DIR, params.get("name", ""), params.get("arguments") or {}, result)
            res = {"content": [{"type": "text", "text": json.dumps(result, indent=2)}]}
        elif method == "ping":
            res = {}
        else:
            res = {"error": {"code": -32601, "message": f"Method not found: {method}"}}
            sys.stdout.write(json.dumps({"jsonrpc": "2.0", "id": req_id, **res}) + "\n")
            sys.stdout.flush()
            continue

        sys.stdout.write(json.dumps({"jsonrpc": "2.0", "id": req_id, "result": res}) + "\n")
        sys.stdout.flush()


# =============================================================================
# 8. CLI Entrypoint
# =============================================================================

def _fmt_bytes(n: float) -> str:
    for u in ("B", "KB", "MB", "GB"):
        if n < 1024 or u == "GB":
            return f"{n:.1f}{u}"
        n /= 1024.0
    return f"{n:.1f}GB"


class _Progress:
    """Progress bar with rate and ETA; prints a plain line every `interval` s so logs stay readable for AI agents."""

    def __init__(self, label: str, total: int, interval: float = 2.0, quiet: bool = False):
        self.label, self.total, self.interval, self.quiet = label, total, interval, quiet
        self.t0 = time.time()
        self.last = 0.0
        self.done = 0

    def update(self, n: int) -> None:
        self.done += n
        now = time.time()
        if self.quiet or (now - self.last < self.interval and self.done < self.total):
            return
        self.last = now
        el = max(now - self.t0, 1e-6)
        rate = self.done / el
        pct = (100.0 * self.done / self.total) if self.total else 0.0
        eta = (self.total - self.done) / rate if rate > 0 and self.total else 0
        bar = "#" * int(pct / 5) + "-" * (20 - int(pct / 5))
        sys.stderr.write(f"[{bar}] {pct:5.1f}% {_fmt_bytes(self.done)}/{_fmt_bytes(self.total)} "
                         f"{rate / 1048576:.2f} MB/s ETA {int(eta)}s  {self.label}\n")
        sys.stderr.flush()

    def summary(self) -> Dict[str, Any]:
        el = max(time.time() - self.t0, 1e-6)
        return {"bytes": self.done, "seconds": round(el, 1), "avg_mb_s": round(self.done / el / 1048576, 2)}


def ftp_connect(host: str, pin: str, port: int = 1337) -> Any:
    import ftplib
    f = ftplib.FTP(encoding="utf-8")
    f.connect(host, port, timeout=20)
    f.login("ps5", pin)
    return f


def ftp_transfer(host: str, pin: str, direction: str, local: str, remote: str,
                 ftp_port: int = 1337, quiet: bool = False) -> Dict[str, Any]:
    """Upload/download over the daemon FTP with a progress bar. direction = 'put' | 'get'."""
    f = ftp_connect(host, pin, ftp_port)
    try:
        if direction == "put":
            total = os.path.getsize(local)
            pr = _Progress(remote, total, quiet=quiet)
            try:
                f.voidcmd(f"ALLO {total}")
            except Exception:
                pass
            with open(local, "rb") as fh:
                f.storbinary("STOR " + remote, fh, blocksize=1 << 20, callback=lambda b: pr.update(len(b)))
            remote_size = f.size(remote)
            ok = remote_size == total
            res = pr.summary()
            res.update({"ok": ok, "remote": remote, "remote_size": remote_size, "local_size": total})
            return res
        total = f.size(remote) or 0
        pr = _Progress(remote, total, quiet=quiet)
        part = local + ".part"       # a failed download must not destroy the file that is there
        try:
            with open(part, "wb") as fh:
                def cb(b: bytes) -> None:
                    fh.write(b)
                    pr.update(len(b))
                f.retrbinary("RETR " + remote, cb, blocksize=1 << 20)
            if not total or pr.done == total:
                os.replace(part, local)
        finally:
            if os.path.exists(part):
                os.unlink(part)
        res = pr.summary()
        res.update({"ok": (not total) or res["bytes"] == total, "local": local})
        return res
    finally:
        try:
            f.quit()
        except Exception:
            pass


def main() -> int:
    ap = argparse.ArgumentParser(description="PS5 Mod Env Host CLI & MCP Bridge")
    ap.add_argument("--host", default=os.environ.get("PS5_HOST", "127.0.0.1"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("PS5_HTTP_PORT", "9500")))
    ap.add_argument("--bin-port", type=int, default=int(os.environ.get("PS5_BIN_PORT", "9501")))
    ap.add_argument("--api-key", default=os.environ.get("PS5_API_KEY", ""))
    ap.add_argument("--mcp", action="store_true", help="Run as MCP JSON-RPC stdio server")

    sub = ap.add_subparsers(dest="cmd")
    sub.add_parser("capabilities")
    sub.add_parser("snapshot")
    sub.add_parser("selftest")

    p_dump = sub.add_parser("dump-eboot")
    p_dump.add_argument("--pid", type=int, default=None)
    p_dump.add_argument("--out", type=Path, default=None)

    p_ver = sub.add_parser("verify-sprx")
    p_ver.add_argument("path", type=Path)

    p_inj = sub.add_parser("inject-sprx")
    p_inj.add_argument("local_path", type=Path)
    p_inj.add_argument("remote_path")
    p_inj.add_argument("--pid", type=int, default=None)
    p_inj.add_argument("--manual-map", action="store_true")
    p_inj.add_argument("--system-loader", action="store_true", help="system loader only; report its error")

    p_dis = sub.add_parser("disasm")
    p_dis.add_argument("hex_bytes")
    p_dis.add_argument("--base", default="0x0")

    p_str = sub.add_parser("scan-strings")
    p_str.add_argument("binary", type=Path)
    p_str.add_argument("--query", default="")

    p_xr = sub.add_parser("scan-xrefs")
    p_xr.add_argument("binary", type=Path)
    p_xr.add_argument("target_rva")

    p_conv = sub.add_parser("convert-patch")
    p_conv.add_argument("input", type=Path)
    p_conv.add_argument("--in-fmt", required=True)
    p_conv.add_argument("--out-fmt", required=True)
    p_conv.add_argument("--out", type=Path, default=None)

    p_hdr = sub.add_parser("gen-header")
    p_hdr.add_argument("title_id")
    p_hdr.add_argument("--out", type=Path, default=None)

    p_scaf = sub.add_parser("scaffold-sprx")
    p_scaf.add_argument("mod_name")
    p_scaf.add_argument("--title-id", default="PPSA00000")
    p_scaf.add_argument("--out-dir", type=Path, required=True)

    p_img = sub.add_parser("convert-screenshot")
    p_img.add_argument("input", type=Path)
    p_img.add_argument("output", type=Path)
    p_img.add_argument("--crop", default=None, help="x,y,w,h")
    p_img.add_argument("--max-dim", type=int, default=1280)

    p_grab = sub.add_parser("grab-screen", help="Fast zero-interaction PS5 -> PC screenshot bridge")
    p_grab.add_argument("--out", type=Path, default=Path("ps5_screen.jpg"))
    p_grab.add_argument("--no-trigger", action="store_true", help="Grab latest existing capture without triggering new shot")
    p_grab.add_argument("--crop", default=None, help="x,y,w,h")
    p_grab.add_argument("--max-dim", type=int, default=1280)
    p_grab.add_argument("--watch", type=float, default=0.0, help="Continuously grab every N seconds")

    p_ins = sub.add_parser("install-daemon", help="Download the newest release, check it and send the right ELF to the console")
    p_ins.add_argument("--firmware", required=True, help="console firmware, for example 13.60")
    p_ins.add_argument("--update", action="store_true", help="replace a daemon that already runs")
    p_ins.add_argument("--tag", default="", help="a certain release instead of the newest")
    p_pay = sub.add_parser("send-payload", help="Send .elf/.bin payload to PS5 (auto-probes 9021/9020/9022/9023)")
    p_pay.add_argument("path", type=Path)
    p_pay.add_argument("--port", type=int, default=0)
    p_pay.add_argument("--output", type=float, default=0, help="wait this many seconds and show what the payload prints")
    p_klog = sub.add_parser("klog-record", help="Record the console's log to a file on this PC until Ctrl+C")
    p_klog.add_argument("--dir", type=Path, default=CACHE_DIR / "klog")

    for nm, hp in (("ftp-put", "Upload PC file -> PS5 over FTP with progress bar"),
                   ("ftp-get", "Download PS5 file -> PC over FTP with progress bar")):
        pf = sub.add_parser(nm, help=hp)
        pf.add_argument("local")
        pf.add_argument("remote")
        pf.add_argument("--ftp-port", type=int, default=1337)
    sub.add_parser("ftp-progress", help="Live progress of FTP transfers running on the console")

    p_aob = sub.add_parser("gen-aob", help="Generate unique wildcarded AOB signature from cached eboot.bin")
    p_aob.add_argument("eboot", type=Path)
    p_aob.add_argument("target_rva")

    args = ap.parse_args()
    client = PS5Client(args.host, args.api_key, args.port, args.bin_port)

    if args.mcp:
        run_mcp_stdio(client)
        return 0

    if args.cmd == "capabilities":
        print(json.dumps(client.request_json("GET", "/ai/capabilities"), indent=2))
    elif args.cmd == "snapshot":
        print(json.dumps(client.request_json("GET", "/ai/snapshot"), indent=2))
    elif args.cmd == "selftest":
        print(json.dumps(client.request_json("POST", "/selftest/run", body={}), indent=2))
    elif args.cmd == "dump-eboot":
        out = client.dump_eboot(args.pid, args.out)
        print(json.dumps({"ok": True, "saved": str(out), "bytes": out.stat().st_size}, indent=2))
    elif args.cmd == "verify-sprx":
        res = verify_sprx(args.path)
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 2
    elif args.cmd == "inject-sprx":
        manual = True if args.manual_map else (False if args.system_loader else None)
        res = client.upload_and_inject_sprx(args.local_path, args.remote_path, args.pid, manual)
        print(json.dumps(res, indent=2))
        return 0 if res.get("ok") else 1
    elif args.cmd == "disasm":
        print(json.dumps(debug_disasm(bytes.fromhex(args.hex_bytes), int(args.base, 0)), indent=2))
    elif args.cmd == "scan-strings":
        print(json.dumps(scan_strings(args.binary.read_bytes(), args.query), indent=2))
    elif args.cmd == "scan-xrefs":
        print(json.dumps(scan_xrefs(args.binary.read_bytes(), int(args.target_rva, 0)), indent=2))
    elif args.cmd == "convert-patch":
        converted = convert_patch(args.input.read_text(encoding="utf-8"), args.in_fmt, args.out_fmt)
        if args.out:
            args.out.write_text(converted, encoding="utf-8")
        else:
            print(converted)
    elif args.cmd == "gen-header":
        hdr = generate_offsets_header(args.title_id)
        if args.out:
            args.out.write_text(hdr, encoding="utf-8")
        else:
            print(hdr)
    elif args.cmd == "scaffold-sprx":
        print(json.dumps(scaffold_sprx(args.out_dir, args.mod_name, args.title_id), indent=2))
    elif args.cmd == "convert-screenshot":
        crop = tuple(int(x) for x in args.crop.split(",")) if args.crop else None
        print(json.dumps(convert_screenshot(args.input, args.output, crop, args.max_dim), indent=2))
    elif args.cmd == "grab-screen":
        import time as _time
        crop = tuple(int(x) for x in args.crop.split(",")) if args.crop else None
        if args.watch and args.watch > 0:
            while True:
                res = client.grab_screenshot(args.out, trigger=not args.no_trigger, crop=crop, max_dim=args.max_dim)
                print(json.dumps(res), flush=True)
                _time.sleep(args.watch)
        else:
            res = client.grab_screenshot(args.out, trigger=not args.no_trigger, crop=crop, max_dim=args.max_dim)
            print(json.dumps(res, indent=2))
            return 0 if res.get("ok") else 1
    elif args.cmd == "install-daemon":
        res = daemon_release.install(client, args.firmware, CACHE_DIR, tag=args.tag, update=args.update)
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1
    elif args.cmd == "send-payload":
        res = client.send_payload(args.path, args.port, args.output)
        print(json.dumps(res, indent=2))
        return 0 if res.get("ok") else 1
    elif args.cmd == "klog-record":
        rec = klog_record.KlogRecorder(client, args.dir)
        print(f"Recording to {args.dir} (Ctrl+C to stop)", flush=True)
        try:
            rec.run()
        except KeyboardInterrupt:
            pass
        print(json.dumps(rec.status(), indent=2))
        if rec.loss and rec.file:
            print("\n".join(klog_record.read_tail(rec.file)))
    elif args.cmd in ("ftp-put", "ftp-get"):
        res = ftp_transfer(args.host, client.api_key, args.cmd[4:], args.local, args.remote, args.ftp_port)
        print(json.dumps(res, indent=2))
        return 0 if res.get("ok") else 1
    elif args.cmd == "ftp-progress":
        print(json.dumps(client.request_json("GET", "/ftp/progress"), indent=2))
    elif args.cmd == "gen-aob":
        print(json.dumps(generate_unique_aob(args.eboot.read_bytes(), int(args.target_rva, 0)), indent=2))
    else:
        ap.print_help()
    return 0


if __name__ == "__main__":
    sys.exit(main())
