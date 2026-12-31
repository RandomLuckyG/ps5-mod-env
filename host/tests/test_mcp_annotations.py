"""Every MCP tool tells the client what it can do, and nothing that must run alone is marked read-only."""
import io
import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import __version__  # noqa: E402

HINTS = {t["name"]: t.get("annotations", {}) for t in bridge.MCP_TOOLS}
# Game memory, scans, watchpoints, debugger, symbol tables: several at once have hung the console
MEMORY_TOOLS = {"ps5_mem_read", "ps5_mem_write", "ps5_scan_aob", "ps5_scan_pointers", "ps5_scan_pointer_chain", "ps5_resolve_pointer",
                "ps5_dissect_struct", "ps5_investigate", "ps5_watchpoint", "ps5_wait_until", "ps5_debug_control", "ps5_debug_threads",
                "ps5_debug_backtrace", "ps5_debug_breakpoint", "ps5_dlsym", "ps5_dlsym_batch", "ps5_patch_probe", "ps5_hook_install", "ps5_hook_remove"}
MUST_WARN = {"ps5_api", "ps5_mem_write", "ps5_console_control", "ps5_send_payload", "ps5_install_daemon", "ps5_pkg_install", "ps5_inject_sprx",
             "ps5_ftp_transfer", "ps5_fs_chmod", "ps5_xml_patches"}
# The only requests a read-only tool may send: light reads that change nothing
LIGHT_READS = {"/ai/capabilities", "/ai/snapshot", "/ai/delta", "/proc/modules", "/proc/files", "/apps/list", "/console/storage", "/ftp/progress",
               "/watch"}   # waits: reads one log file and the process list, never game memory


class Recorder:
    """Stands in for the console: remembers the requests, refuses everything that is not a plain request."""

    def __init__(self):
        self.sent = []

    def request_json(self, method, path, body=None, params=None, timeout=None):
        self.sent.append((method, path))
        return {"ok": True, "data": {}}


class Annotations(unittest.TestCase):
    def test_every_tool_has_all_hints(self):
        self.assertEqual(set(HINTS), set(bridge.MCP_HINTS))
        for name, a in HINTS.items():
            self.assertTrue(a["title"], name)
            self.assertIsInstance(a["readOnlyHint"], bool, name)
            self.assertIsInstance(a["destructiveHint"], bool, name)
            self.assertFalse(a["readOnlyHint"] and a["destructiveHint"], name)
        self.assertEqual(len({a["title"] for a in HINTS.values()}), len(HINTS))

    def test_no_memory_tool_is_read_only(self):
        self.assertLessEqual(MEMORY_TOOLS, set(HINTS))
        for name in HINTS:
            if name in MEMORY_TOOLS or name.startswith(("ps5_mem_", "ps5_debug_", "ps5_scan_")) and not name.endswith("_local"):
                self.assertFalse(HINTS[name]["readOnlyHint"], name)

    def test_dangerous_tools_say_so(self):
        for name in MUST_WARN:
            self.assertTrue(HINTS[name]["destructiveHint"], name)

    def test_read_only_tools_change_nothing(self):
        """Runs each one: only light GET requests, and no file or folder is created."""
        with tempfile.TemporaryDirectory() as d:
            image = Path(d) / "image.bin"
            image.write_bytes(bytes(range(256)))
            args = {"path": str(image), "eboot_path": str(image), "target_rva": "0x10", "hex": "90c3", "title_id": "PPSA00000", "preset": "nop",
                    "content": '{"patches": []}', "in_fmt": "json", "out_fmt": "xml", "capture": True}
            profiles = Path(d) / "profiles"
            for name in (n for n, a in HINTS.items() if a["readOnlyHint"]):
                client = Recorder()
                with unittest.mock.patch.object(bridge, "PROFILES_DIR", profiles):
                    bridge.handle_mcp_call(client, name, dict(args))
                for method, path in client.sent:
                    self.assertEqual(method, "GET", name)
                    self.assertIn(path, LIGHT_READS, name)
                self.assertEqual([p.name for p in Path(d).iterdir()], ["image.bin"], name)

    def test_the_server_sends_them(self):
        lines = "\n".join(json.dumps({"jsonrpc": "2.0", "id": i, "method": m}) for i, m in enumerate(("initialize", "tools/list")))
        out = io.StringIO()
        with unittest.mock.patch.object(sys, "stdin", io.StringIO(lines)), unittest.mock.patch.object(sys, "stdout", out):
            bridge.run_mcp_stdio(Recorder())
        first, tools = (json.loads(x)["result"] for x in out.getvalue().splitlines())
        self.assertEqual(first["serverInfo"]["version"], __version__)
        self.assertTrue(all("annotations" in t for t in tools["tools"]))


if __name__ == "__main__":
    unittest.main()
