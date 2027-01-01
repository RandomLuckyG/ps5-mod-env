#!/usr/bin/env python3
"""Extracts the HTTP route table (method + path) from the daemon sources.

    python tests/gen_routes.py            # print the manifest
    python tests/gen_routes.py --write    # update tests/routes.manifest and src/route_list.inc ("did you mean")

tests/test_routes_manifest.py fails when the sources and the committed manifest disagree, so a refactor of
dispatch() cannot silently drop or rename an endpoint. A "*" method means the handler does not check it.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / "tests" / "routes.manifest"
ROUTE_LIST = ROOT / "src" / "route_list.inc"


def sources():
    files = [ROOT / "src" / "net_server.cpp"] + sorted((ROOT / "src" / "handlers").glob("*.cpp"))
    return "\n".join(p.read_text(encoding="utf-8") for p in files if p.exists())


def routes(text):
    out = set()
    # method && path   |   method && (path || path ...)
    for m in re.finditer(r'req\.method == "([A-Z]+)"\s*&&\s*\(?((?:\s*\|*\s*req\.path == "[^"]+")+)\s*\)?', text):
        for p in re.findall(r'req\.path == "([^"]+)"', m.group(2)):
            out.add((m.group(1), p))
    paired = {p for _, p in out}
    # path only (method not checked)
    for m in re.finditer(r'req\.path == "([^"]+)"', text):
        if m.group(1) not in paired:
            out.add(("*", m.group(1)))
    # prefix routes
    for m in re.finditer(r'req\.path\.compare\(0,\s*\d+,\s*"([^"]+)"\)\s*==\s*0', text):
        out.add(("PREFIX", m.group(1)))
    return sorted(out, key=lambda t: (t[1], t[0]))


def render():
    return "".join(f"{m} {p}\n" for m, p in routes(sources()))


def render_list():
    """The same routes for the daemon; the internal /daemon/ ones are left out."""
    rows = [(m, p) for m, p in routes(sources()) if m != "PREFIX" and not p.startswith("/daemon/")]
    return "// Written by tests/gen_routes.py --write\n" + "".join(f'"{"ANY" if m == "*" else m} {p}",\n' for m, p in rows)


if __name__ == "__main__":
    text = render()
    if "--write" in sys.argv:
        MANIFEST.write_text(text, encoding="utf-8", newline="\n")
        ROUTE_LIST.write_text(render_list(), encoding="utf-8", newline="\n")
        print(f"wrote {MANIFEST} ({text.count(chr(10))} routes)")
    else:
        sys.stdout.write(text)
