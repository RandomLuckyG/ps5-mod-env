#!/usr/bin/env python3
"""Build and run every tests/cpp/*.cpp under ASan + UBSan (PC only; the PS5 build is not involved).

Windows: needs MSYS2 CLANG64 (pacman -S mingw-w64-clang-x86_64-clang mingw-w64-clang-x86_64-compiler-rt).
Linux/macOS: any clang++ or g++ with sanitizer support. Override with CLANGXX=<path>.
Exit code is non-zero if a test fails or a sanitizer reports a bug.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "san"
LINK_NT = ["-lws2_32", "-lpthread"]
LINK_POSIX = ["-pthread"]


def find_compiler():
    cand = os.environ.get("CLANGXX")
    if cand:
        return cand
    if os.name == "nt":
        p = Path("C:/msys64/clang64/bin/clang++.exe")
        return str(p) if p.exists() else None
    return shutil.which("clang++") or shutil.which("g++")


def main():
    cxx = find_compiler()
    if not cxx:
        print("no sanitizer-capable compiler found (see the docstring)")
        return 2
    OUT.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env["PATH"] = str(Path(cxx).parent) + os.pathsep + env.get("PATH", "")
    env["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=0"
    rc = 0
    for src in sorted((ROOT / "tests" / "cpp").glob("*.cpp")):
        exe = OUT / (src.stem + (".exe" if os.name == "nt" else ""))
        cmd = [cxx, "-std=c++17", "-g", "-O1", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
               "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", f"-I{ROOT / 'src'}",
               f"-I{ROOT / 'sdk' / 'include'}", f"-I{ROOT / 'sdk' / 'src'}", str(src), "-o", str(exe),
               *(LINK_NT if os.name == "nt" else LINK_POSIX)]
        print("+", src.name, flush=True)
        if subprocess.call(cmd, env=env) != 0:
            rc = 1
            continue
        r = subprocess.run([str(exe)], env=env, capture_output=True, text=True)
        print("  ", (r.stdout.strip().splitlines() or ["(no output)"])[-1])
        if r.returncode != 0:
            print(r.stdout[-2000:], r.stderr[-4000:])
            rc = 1
    print("SANITIZERS OK" if rc == 0 else "SANITIZER FAILURES")
    return rc


if __name__ == "__main__":
    sys.exit(main())
