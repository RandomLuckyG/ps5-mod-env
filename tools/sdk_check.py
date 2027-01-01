#!/usr/bin/env python3
"""Is the installed ps5-payload-sdk the newest one? Run it before every build that is meant for a release.

    python tools/sdk_check.py --sdk <SDK folder>                    compare with GitHub (exit code 1: not the newest)
    python tools/sdk_check.py --sdk <SDK folder> --record <commit>  note the commit after building the SDK from source

The SDK does not say which source it was built from, so the commit is noted in <SDK folder>/SDK_COMMIT. The newest source
counts, not the newest release: v0.50 has no offsets for firmware 14.23, 14.40 and 14.42. How to update: CONTRIBUTING.md.
"""
import argparse
import json
import re
import sys
import urllib.request
from pathlib import Path
from typing import Any, Callable, Dict, List

API = "https://api.github.com/repos/ps5-payload-dev/sdk/"
# A change only in these cannot change what the daemon is built from
NOT_BUILT = re.compile(r"(samples/|\.github/|[^/]*\.(md|txt)$|LICENSE|COPYING|\.git)", re.I)


def fetch(path: str) -> Any:
    req = urllib.request.Request(API + path, headers={"User-Agent": "sdk-check", "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(req, timeout=20) as r:
        return json.loads(r.read())


def check(sdk: Path, get: Callable[[str], Any] = fetch) -> Dict[str, Any]:
    note = sdk / "SDK_COMMIT"
    have = note.read_text(encoding="utf-8").strip() if note.is_file() else ""
    head = get("commits?per_page=1")[0]
    out: Dict[str, Any] = {"installed": have, "newest": head["sha"], "newest_date": head["commit"]["committer"]["date"]}
    if not have:
        return {**out, "status": "unknown", "hint": "SDK_COMMIT is missing: nobody noted what this SDK was built from. Build the newest one and use --record"}
    if have == head["sha"]:
        return {**out, "status": "newest"}
    files: List[str] = [f["filename"] for f in get(f"compare/{have}...{head['sha']}").get("files", [])]
    relevant = [f for f in files if not NOT_BUILT.match(f)]
    if files and not relevant:
        return {**out, "status": "newest", "hint": "newer commits change only samples or texts"}
    return {**out, "status": "old", "changed": relevant[:40], "hint": "build the newest SDK into a new folder (CONTRIBUTING.md), then test on a console before a release"}


def main() -> int:
    ap = argparse.ArgumentParser(description="Compare the installed ps5-payload-sdk with the newest source")
    ap.add_argument("--sdk", type=Path, required=True)
    ap.add_argument("--record", default="")
    a = ap.parse_args()
    if not (a.sdk / "target" / "lib" / "crt1.o").is_file():
        print(f"no SDK in {a.sdk}")
        return 2
    if a.record:
        if not re.fullmatch(r"[0-9a-f]{40}", a.record):
            print("--record needs the full commit (git rev-parse HEAD)")
            return 2
        (a.sdk / "SDK_COMMIT").write_text(a.record + "\n", encoding="utf-8", newline="\n")
    r = check(a.sdk)
    print(json.dumps(r, indent=2))
    return 0 if r["status"] == "newest" else 1


if __name__ == "__main__":
    sys.exit(main())
