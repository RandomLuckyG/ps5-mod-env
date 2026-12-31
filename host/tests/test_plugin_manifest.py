"""The Claude Code plugin files must point at things that exist (claude itself is not needed for this test)."""
import json
import re
import struct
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

    def test_icon(self):
        data = (ROOT / self.plugin["icon"]).read_bytes()
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack(">II", data[16:24]), (1024, 1024))
        self.assertLess(len(data), 2_000_000)

    def test_every_internet_host_is_declared(self):
        files = [ROOT / "host/ps5_ai_bridge.py", *(ROOT / "host/ps5mod").rglob("*.py"), *(ROOT / ".claude/skills").rglob("*.py")]
        used = {h for f in files for h in re.findall(r"https?://([a-z0-9-]+(?:\.[a-z0-9-]+)*\.[a-z]{2,})", f.read_text(encoding="utf-8"))}
        redirect = "release-assets.githubusercontent.com"   # where github.com sends a release download
        self.assertEqual(set(self.plugin["network"]["hosts"]), used | {redirect})
        privacy = (ROOT / "PRIVACY.md").read_text(encoding="utf-8")
        for host in self.plugin["network"]["hosts"]:
            self.assertIn(f"`{host}`", privacy)

    def test_listing_links(self):
        for key in ("documentationUrl", "supportUrl", "privacyPolicyUrl"):
            self.assertTrue(self.plugin[key].startswith(self.plugin["repository"]), key)
        self.assertTrue((ROOT / self.plugin["privacyPolicyUrl"].split("/blob/main/")[1]).is_file())

    def test_tool_count_in_the_description(self):
        market = json.loads((ROOT / ".claude-plugin" / "marketplace.json").read_text(encoding="utf-8"))
        count = len(re.findall(r'^    \{"name": "ps5_', (ROOT / "host/ps5_ai_bridge.py").read_text(encoding="utf-8"), re.M))
        self.assertIn(f"{count} tools", market["plugins"][0]["description"])


if __name__ == "__main__":
    unittest.main()
