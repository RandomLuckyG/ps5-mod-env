"""Every tool call is recorded on the PC without secrets, and ps5_dlsym_batch really reaches the console."""
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import calls  # noqa: E402


class McpCalls(unittest.TestCase):
    def test_dlsym_batch_reaches_the_daemon(self):
        """It passed a timeout that the client did not accept, so every call failed."""
        r = bridge.safe_mcp_call(bridge.PS5Client("127.0.0.1", http_port=1, timeout=1), "ps5_dlsym_batch", {"symbols": ["open"]})
        self.assertEqual(r["code"], "E_NET")

    def test_unreachable_after_three(self):
        """The third failure in a row says what is down and to stop; an answer in between starts the count again."""
        client, quiet = bridge.PS5Client("127.0.0.1", http_port=1, timeout=1), {"failures": 0}
        with unittest.mock.patch.object(bridge, "_net", quiet), unittest.mock.patch.object(bridge.klog_record, "port_state", return_value="silent"):
            codes = [bridge.safe_mcp_call(client, "ps5_apps_list", {})["code"] for _ in range(4)]
            self.assertEqual(codes, ["E_NET", "E_NET", "E_CONSOLE_UNREACHABLE", "E_CONSOLE_UNREACHABLE"])
            with unittest.mock.patch.object(client, "request_json", return_value={"ok": True, "code": "E_OK", "data": {}}):
                self.assertTrue(bridge.safe_mcp_call(client, "ps5_apps_list", {})["ok"])
            self.assertEqual(bridge.safe_mcp_call(client, "ps5_apps_list", {})["code"], "E_NET")

    def test_waiting_tools(self):
        """The HTTP timeout must be longer than the wait, and a refused press must not take a screenshot."""
        sent = []

        class Fake:
            def request_json(self, method, path, body=None, params=None, timeout=None):
                sent.append((method, path, body, params, timeout))
                if path == "/pad/inject":
                    return {"ok": False, "code": "E_NO_ACTIVE_GAME", "data": {}}
                return {"ok": True, "code": "E_OK", "data": {"id": "m1"}}

        call = bridge.handle_mcp_call
        call(Fake(), "ps5_wait_event", {"path": "/data/x.log", "timeout": 999, "need_game": False})
        self.assertEqual(sent[-1][3]["timeout"], 300)
        self.assertEqual(sent[-1][3]["need_game"], 0)
        self.assertGreater(sent[-1][4], 317)
        call(Fake(), "ps5_pad_macro", {"steps": [{"press": "down"}], "wait": 5})
        self.assertEqual([x[1] for x in sent[-2:]], ["/pad/macro", "/pad/macro/status"])
        self.assertEqual(sent[-1][3], {"id": "m1", "wait": 5})
        self.assertEqual(call(Fake(), "ps5_pad_and_see", {"buttons": 64, "require_game": True})["code"], "E_NO_ACTIVE_GAME")

    def test_pin_file_is_not_recorded(self):
        with tempfile.TemporaryDirectory() as d:
            calls.record(Path(d), "ps5_api", {"path": "/fs?path=/data/ps5_mod_env/pin.log"}, {"ok": True, "data": {"size": 11, "text": "PIN=123456\n"}})
            text = (Path(d) / "calls.jsonl").read_text(encoding="utf-8")
        self.assertNotIn("123456", text)
        self.assertIn('"data.size": 11', text)


if __name__ == "__main__":
    unittest.main()
