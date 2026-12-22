import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_openapi  # noqa: E402
import gen_routes  # noqa: E402


class OpenApi(unittest.TestCase):
    def test_spec_matches_sources(self):
        self.assertEqual(gen_openapi.OUT.read_text(encoding="utf-8"), gen_openapi.render(),
                         "docs/openapi.json is stale: python tests/gen_openapi.py --write")

    def test_every_manifest_route_is_documented(self):
        spec = json.loads(gen_openapi.OUT.read_text(encoding="utf-8"))
        for line in (gen_routes.MANIFEST).read_text(encoding="utf-8").splitlines():
            if not line.strip() or line.startswith("#"):
                continue
            method, path = line.split(None, 1)
            if method == "PREFIX":
                continue
            self.assertIn(path, spec["paths"], line)
            if method != "*":
                self.assertIn(method.lower(), spec["paths"][path], line)

    def test_security_and_no_private_data(self):
        text = gen_openapi.OUT.read_text(encoding="utf-8")
        spec = json.loads(text)
        self.assertEqual(spec["components"]["securitySchemes"]["ApiKey"]["name"], "X-API-Key")
        self.assertEqual(spec["paths"]["/health"]["get"]["security"], [])
        self.assertNotIn("security", spec["paths"]["/mem/write"]["post"])  # inherits the global ApiKey requirement
        self.assertIn("addr", spec["paths"]["/mem/read"]["post"]["requestBody"]["content"]["application/json"]["schema"]["properties"])
        self.assertNotRegex(text, r"\b(?:192\.168|172\.(?:1[6-9]|2\d|3[01])|10\.\d+)\.\d+\.\d+\b")


if __name__ == "__main__":
    unittest.main()
