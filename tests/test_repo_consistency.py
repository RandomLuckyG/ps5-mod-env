"""Guards against the docs/build files drifting away from the source of truth."""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


class VersionSync(unittest.TestCase):
    def test_versions_match(self):
        make = re.search(r'PS5_MOD_ENV_VERSION=\\"([\d.]+)\\"', read("Makefile")).group(1)
        cmake = re.search(r"project\(ps5_mod_env VERSION ([\d.]+)", read("CMakeLists.txt")).group(1)
        common = re.search(r'#define PS5_MOD_ENV_VERSION "([\d.]+)"', read("src/common.hpp")).group(1)
        self.assertEqual({make, cmake, common}, {make}, f"Makefile={make} CMake={cmake} common.hpp={common}")
        others = {
            "pyproject.toml": re.search(r'^version = "([\d.]+)"', read("pyproject.toml"), re.M).group(1),
            "ps5mod.__version__": re.search(r'^__version__ = "([\d.]+)"', read("host/ps5mod/__init__.py"), re.M).group(1),
            "openapi.json": json.loads(read("docs/openapi.json"))["info"]["version"],
            "README /health example": re.search(r'"status":"up","version":"([\d.]+)"', read("README.md")).group(1),
        }
        self.assertEqual({v for v in others.values()}, {make}, f"Makefile={make} {others}")
        self.assertRegex(read("host/ps5_ai_bridge.py"), r'"serverInfo": \{[^}]*"version": __version__\}')
        self.assertIn(f"## [{make}]", read("CHANGELOG.md"), "CHANGELOG has no entry for the current version")


class PortsSync(unittest.TestCase):
    def test_default_ports_agree(self):
        http = re.search(r"http_port = (\d+)", read("src/safety.hpp")).group(1)
        binp = re.search(r"bin_port = (\d+)", read("src/safety.hpp")).group(1)
        bridge = read("host/ps5mod/client.py")
        self.assertIn(f"http_port: int = {http}", bridge)
        self.assertIn(f"bin_port: int = {binp}", bridge)
        readme = read("README.md")
        self.assertIn(f":{http}", readme)
        self.assertIn(f":{binp}", readme)


class MarkdownLinks(unittest.TestCase):
    def test_links_between_files_resolve(self):
        def anchors(path):
            heads = re.findall(r"^#+ (.+)$", path.read_text(encoding="utf-8"), re.M)
            return {re.sub(r"[^\w\- ]", "", h.lower()).strip().replace(" ", "-") for h in heads}

        for md in [*ROOT.glob("*.md"), *(ROOT / "docs").glob("*.md")]:
            for link in re.findall(r"\]\(([^)\s]+)\)", re.sub(r"```.*?```|`[^`]*`", "", md.read_text(encoding="utf-8"), flags=re.S)):
                if re.match(r"https?:|mailto:|\.\./\.\./", link):   # ../../ = a page of the GitHub site
                    continue
                target, _, anchor = link.partition("#")
                path = (md.parent / target) if target else md
                self.assertTrue(path.exists(), f"{md.name}: {link}")
                if anchor:
                    self.assertIn(anchor, anchors(path), f"{md.name}: {link}")


class SourcesListed(unittest.TestCase):
    def test_every_cpp_is_in_both_build_systems(self):
        srcs = sorted(p.relative_to(ROOT / "src").as_posix() for p in (ROOT / "src").rglob("*.cpp"))
        make, cmake = read("Makefile"), read("CMakeLists.txt")
        for s in srcs:
            self.assertIn(f"src/{s}", make, f"{s} missing from Makefile")
            self.assertIn(f"src/{s}", cmake, f"{s} missing from CMakeLists.txt")


class NoUnsafeLibc(unittest.TestCase):
    def test_no_banned_functions(self):
        banned = re.compile(r"\b(strcpy|strcat|sprintf|vsprintf|gets)\s*\(")
        for p in (ROOT / "src").rglob("*.[ch]pp"):
            for n, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
                if line.lstrip().startswith("//"):
                    continue
                self.assertIsNone(banned.search(line), f"{p.name}:{n}: {line.strip()}")


if __name__ == "__main__":
    unittest.main()
