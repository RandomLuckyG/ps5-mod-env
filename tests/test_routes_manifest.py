"""Guards the REST surface: the sources, tests/routes.manifest and the README must agree."""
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

    def test_readme_endpoints_exist(self):
        paths = {p for _, p in gen_routes.routes(gen_routes.sources())}
        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        section = readme[readme.index("### HTTP REST Endpoints"):readme.index("### Raw TCP Binary Stream")]
        missing = []
        for tok in re.findall(r"`([^`]+)`", section):
            for m in re.finditer(r"(?:GET|POST|PUT|DELETE|/)[A-Z/]*\s*(/[A-Za-z0-9_/]*)", tok):
                p = m.group(1).rstrip("/") or "/"
                if p not in paths and not any(q.startswith(p + "/") for q in paths if q != p):
                    missing.append(p)
        self.assertEqual(sorted(set(missing)), [], "README documents endpoints the code does not have")


if __name__ == "__main__":
    unittest.main()
