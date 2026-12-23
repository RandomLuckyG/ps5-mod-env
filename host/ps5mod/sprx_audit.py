"""Host-side Sony NID preflight auditor for plugin binaries (no libc, libkernel names only)."""

import re
import struct
from pathlib import Path
from typing import Any, Dict, List

_FORBIDDEN_LIBC_SYMS = {
    "memcpy", "memset", "memmove", "memcmp", "strlen", "strcpy", "strncpy",
    "strcmp", "strncmp", "malloc", "calloc", "realloc", "free", "printf",
    "snprintf", "vsnprintf", "sprintf", "puts", "fopen", "fread", "fwrite",
    "fclose", "exit", "abort", "__stack_chk_fail", "__assert_fail",
    "__cxa_atexit", "__cxa_finalize", "__cxa_pure_virtual",
    "_Unwind_Resume", "operator new", "operator delete",
}

_NID_RE = re.compile(r"^[A-Za-z0-9+\-_]{11}(#[A-Za-z0-9+\-_]+#[A-Za-z0-9+\-_]+)?$")


# Plain-named libkernel exports that the injector can resolve in the game process
_LIBKERNEL_SYSCALLS = frozenset({
    "mmap", "munmap", "mprotect", "open", "close", "read", "write", "lseek",
    "usleep", "nanosleep", "getpid", "ioctl", "stat", "fstat", "mkdir", "unlink",
    "pthread_create",  # crash logger thread self-test only
    "sigaction",  # crash logger plugin; if libkernel does not export it the injector refuses the load cleanly
})


def verify_sprx(path: Path) -> Dict[str, Any]:
    """
    Parse ELF64 .dynsym / .dynstr (unwrapping FSELF if needed) and block
    injection if any unresolved libc/C++ symbol exists instead of 11-char Sony NIDs.
    """
    raw = path.read_bytes()
    elf_off = 0
    if raw[:4] == b"\x4f\x15\x3d\x1d":  # FSELF magic
        idx = raw.find(b"\x7fELF", 0x20)
        if idx < 0:
            return {"ok": False, "error": "FSELF without embedded uncompressed ELF64", "offending_symbols": []}
        elf_off = idx

    elf = raw[elf_off:]
    if len(elf) < 64 or elf[:4] != b"\x7fELF" or elf[4] != 2:
        return {"ok": False, "error": "Not a valid ELF64 binary", "offending_symbols": []}

    e_shoff = struct.unpack_from("<Q", elf, 40)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", elf, 58)

    dynsym_sec = None
    dynstr_sec = None

    if e_shoff and e_shnum:
        shdrs = []
        for i in range(e_shnum):
            off = e_shoff + i * e_shentsize
            if off + 64 > len(elf):
                break
            sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_info, sh_addralign, sh_entsize = (
                struct.unpack_from("<IIQQQQIIQQ", elf, off)
            )
            shdrs.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))
        for sh_type, sh_offset, sh_size, sh_link, sh_entsize in shdrs:
            if sh_type == 11:  # SHT_DYNSYM
                dynsym_sec = (sh_offset, sh_size, sh_entsize or 24)
                if 0 <= sh_link < len(shdrs):
                    _, str_off, str_sz, _, _ = shdrs[sh_link]
                    dynstr_sec = (str_off, str_sz)
                break

    if not dynsym_sec or not dynstr_sec:
        return {
            "ok": True,
            "path": str(path),
            "imported_count": 0,
            "verified_nids": [],
            "offending_symbols": [],
            "note": "No .dynsym section (fully freestanding/static binary)",
        }

    sym_off, sym_sz, ent_sz = dynsym_sec
    str_off, str_sz = dynstr_sec
    dynstr = elf[str_off : str_off + str_sz]

    verified_nids: List[str] = []
    offending: List[Dict[str, str]] = []
    count = sym_sz // ent_sz

    for i in range(count):
        off = sym_off + i * ent_sz
        if off + 24 > len(elf):
            break
        st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", elf, off)
        if st_shndx != 0 or st_name == 0:  # SHN_UNDEF only
            continue
        end = dynstr.find(b"\x00", st_name)
        name = dynstr[st_name : end if end >= 0 else len(dynstr)].decode("utf-8", errors="replace")
        if not name:
            continue

        if name in _FORBIDDEN_LIBC_SYMS or name.startswith("_Z") or name.startswith("__cxa_") or name.startswith("__stack_chk"):
            offending.append({"symbol": name, "reason": "Unresolved libc/C++ runtime symbol (use freestanding helper or Sony NID)"})
        elif _NID_RE.match(name) or name.startswith("sceKernel") or name in _LIBKERNEL_SYSCALLS:
            verified_nids.append(name)
        else:
            offending.append({"symbol": name, "reason": "Non-NID unresolved import (expected 11-char Sony libkernel NID)"})

    return {
        "ok": len(offending) == 0,
        "path": str(path),
        "imported_count": len(verified_nids) + len(offending),
        "verified_nids": verified_nids,
        "offending_symbols": offending,
    }
