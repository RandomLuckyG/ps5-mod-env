"""python -m ps5mod.port OLD_DUMP NEW_DUMP PATCH.xml [--new-app-ver V] [-o OUT.xml] [--report R.json]"""
import argparse
import json
import sys
from pathlib import Path

from . import port_xml


def main() -> int:
    ap = argparse.ArgumentParser(prog="python -m ps5mod.port", description=__doc__)
    ap.add_argument("old_dump")
    ap.add_argument("new_dump")
    ap.add_argument("patch_xml")
    ap.add_argument("--new-app-ver", default="", help="AppVer written to blocks that port completely")
    ap.add_argument("--old-base", default="0x400000")
    ap.add_argument("--new-base", default="", help="ImageBase of the new image if it differs")
    ap.add_argument("--min-confidence", type=float, default=0.8)
    ap.add_argument("-o", "--out", default="")
    ap.add_argument("--report", default="")
    a = ap.parse_args()
    res = port_xml(Path(a.old_dump).read_bytes(), Path(a.new_dump).read_bytes(),
                   Path(a.patch_xml).read_text(encoding="utf-8"), a.new_app_ver, int(a.old_base, 0),
                   int(a.new_base, 0) if a.new_base else None, a.min_confidence)
    out = Path(a.out) if a.out else Path(a.patch_xml).with_suffix(".ported.xml")
    out.write_text(res["xml"], encoding="utf-8")
    rep = {k: v for k, v in res.items() if k != "xml"}
    if a.report:
        Path(a.report).write_text(json.dumps(rep, indent=2), encoding="utf-8")
    print(json.dumps(rep["summary"], indent=2))
    print("wrote", out)
    return 0 if rep["summary"]["lines_not_ported"] == 0 else 2


if __name__ == "__main__":
    sys.exit(main())
