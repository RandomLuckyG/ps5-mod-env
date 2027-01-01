"""tools/sdk_check.py: the newest source counts, and a change only in samples or texts is no reason for a new build."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import sdk_check  # noqa: E402

NEW, OLD = "a" * 40, "b" * 40


class SdkCheck(unittest.TestCase):
    def status(self, have, files=()):
        def get(path):
            if path.startswith("commits"):
                return [{"sha": NEW, "commit": {"committer": {"date": "2026-12-27T00:00:00Z"}}}]
            self.assertEqual(path, f"compare/{OLD}...{NEW}")
            return {"files": [{"filename": f} for f in files]}
        with tempfile.TemporaryDirectory() as d:
            if have:
                (Path(d) / "SDK_COMMIT").write_text(have + "\n")
            return sdk_check.check(Path(d), get)["status"]

    def test_states(self):
        self.assertEqual(self.status(""), "unknown")
        self.assertEqual(self.status(NEW), "newest")
        self.assertEqual(self.status(OLD, ["crt/kernel.c", "README.md"]), "old")
        self.assertEqual(self.status(OLD, ["samples/x/main.c", "AGENTS.md"]), "newest")
        self.assertEqual(self.status(OLD), "old")      # GitHub gave no list: do not guess


if __name__ == "__main__":
    unittest.main()
