#!/usr/bin/env python3
"""Run every offline test: host C++ unit tests + Python suite + repo consistency checks.

    python tests/run_all.py            # everything
    python tests/run_all.py --no-cpp   # skip C++ (no compiler)

Needs only Python 3 and, for the C++ part, any C++17 compiler (g++/clang++).
The PS5 SDK is NOT required: these tests cover the platform-independent code.
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
CPP_TESTS = sorted(p.stem for p in (ROOT / "tests" / "cpp").glob("test_*.cpp"))  # every host test
# static on Windows so the tests do not depend on MinGW DLLs being on PATH (sockets, threads, filesystem)
LINK_ALL = ["-static", "-lws2_32"] if os.name == "nt" else ["-pthread"]


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    return subprocess.call([str(c) for c in cmd], **kw)


def cpp_tests():
    cxx = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
    if not cxx:
        print("no C++ compiler found; skipping C++ tests (use --no-cpp to silence)")
        return 1
    BUILD.mkdir(exist_ok=True)
    rc = 0
    for name in CPP_TESTS:
        exe = BUILD / (name + (".exe" if os.name == "nt" else ""))
        rc |= run([cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{ROOT / 'src'}",
                   f"-I{ROOT / 'sdk' / 'include'}", f"-I{ROOT / 'sdk' / 'src'}", ROOT / "tests" / "cpp" / f"{name}.cpp", "-o", exe, *LINK_ALL])
        if rc == 0:
            rc |= run([exe])
    return rc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-cpp", action="store_true")
    args = ap.parse_args()
    rc = 0
    if not args.no_cpp:
        rc |= cpp_tests()
    rc |= run([sys.executable, "-m", "unittest", "discover", "-v", "-s", ROOT / "tests", "-p", "test_*.py"])
    rc |= run([sys.executable, "-m", "unittest", "discover", "-s", ROOT / "host" / "tests", "-p", "test_*.py"])
    print("\nALL OK" if rc == 0 else "\nFAILURES")
    return 1 if rc else 0


if __name__ == "__main__":
    sys.exit(main())
