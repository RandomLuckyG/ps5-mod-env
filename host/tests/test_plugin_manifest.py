"""The Claude Code plugin files must point at things that exist (claude itself is not needed for this test)."""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent


class PluginManifest(unittest.TestCase):
    def setUp(self):
        self.text = (ROOT / ".claude-plugin" / "plugin.json").read_text(encoding="utf-8")
        self.plugin = json.loads(self.text)

    def test_marketplace_lists_the_plugin(self):
        market = json.loads((ROOT / ".claude-plugin" / "marketplace.json").read_text(encoding="utf-8"))
        self.assertEqual([p["name"] for p in market["plugins"]], [self.plugin["name"]])

    def test_paths_and_options_exist(self):
        for rel in re.findall(r"\$\{CLAUDE_PLUGIN_ROOT\}/([^\"]+)", self.text):
            self.assertTrue((ROOT / rel).is_file(), rel)
        self.assertTrue(list((ROOT / self.plugin["skills"]).glob("*/SKILL.md")))
        used = set(re.findall(r"\$\{user_config\.(\w+)\}", self.text))
        self.assertEqual(used, set(self.plugin["userConfig"]))

    def test_pin_is_kept_secret(self):
        self.assertTrue(self.plugin["userConfig"]["ps5_pin"]["sensitive"])
        self.assertNotIn("default", self.plugin["userConfig"]["ps5_pin"])


if __name__ == "__main__":
    unittest.main()
