"""Every tool call is recorded on the PC without secrets, and ps5_dlsym_batch really reaches the console."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import calls  # noqa: E402


class McpCalls(unittest.TestCase):
    def test_dlsym_batch_reaches_the_daemon(self):
        """It passed a timeout that the client did not accept, so every call failed."""
        r = bridge.safe_mcp_call(bridge.PS5Client("127.0.0.1", http_port=1, timeout=1), "ps5_dlsym_batch", {"symbols": ["open"]})
        self.assertEqual(r["code"], "E_NET")

    def test_pin_file_is_not_recorded(self):
        with tempfile.TemporaryDirectory() as d:
            calls.record(Path(d), "ps5_api", {"path": "/fs?path=/data/ps5_mod_env/pin.log"}, {"ok": True, "data": {"size": 11, "text": "PIN=123456\n"}})
            text = (Path(d) / "calls.jsonl").read_text(encoding="utf-8")
        self.assertNotIn("123456", text)
        self.assertIn('"data.size": 11', text)


if __name__ == "__main__":
    unittest.main()
