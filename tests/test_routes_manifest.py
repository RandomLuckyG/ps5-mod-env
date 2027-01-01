"""Guards the REST surface: the sources, tests/routes.manifest and docs/API_REFERENCE.md must agree."""
import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_routes  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


class RoutesManifest(unittest.TestCase):
    def test_manifest_matches_sources(self):
        committed = gen_routes.MANIFEST.read_text(encoding="utf-8")
        self.assertEqual(committed, gen_routes.render(),
                         "route table changed: if intended run `python tests/gen_routes.py --write` and review the diff "
                         "(removing or renaming an endpoint breaks API compatibility)")

    def test_route_list_matches_sources(self):
        self.assertEqual(gen_routes.ROUTE_LIST.read_text(encoding="utf-8"), gen_routes.render_list(), "run `python tests/gen_routes.py --write`")

    def test_documented_endpoints_exist(self):
        paths = {p for _, p in gen_routes.routes(gen_routes.sources())}
        doc = (ROOT / "docs/API_REFERENCE.md").read_text(encoding="utf-8")
        section = doc[doc.index("## HTTP REST Endpoints"):doc.index("## Raw TCP Binary Stream")]
        missing = []
        for tok in re.findall(r"`([^`]+)`", section):
            for m in re.finditer(r"(?:GET|POST|PUT|DELETE|/)[A-Z/]*\s*(/[A-Za-z0-9_/]*)", tok):
                p = m.group(1).rstrip("/") or "/"
                if p not in paths and not any(q.startswith(p + "/") for q in paths if q != p):
                    missing.append(p)
        self.assertEqual(sorted(set(missing)), [], "docs/API_REFERENCE.md documents endpoints the code does not have")


if __name__ == "__main__":
    unittest.main()
