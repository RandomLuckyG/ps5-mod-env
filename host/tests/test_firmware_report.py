import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import firmware_report as fr  # noqa: E402


class Decode(unittest.TestCase):
    def test_versions(self):
        self.assertEqual(fr.decode_fw("0x13600000"), "13.60")
        self.assertEqual(fr.decode_fw("0x14220000"), "14.22")
        self.assertEqual(fr.decode_fw("0x1000000"), "1.00")
        self.assertEqual(fr.decode_fw("0x08000000"), "8.00")

    def test_garbage_is_returned_unchanged(self):
        self.assertEqual(fr.decode_fw("?"), "?")
        self.assertEqual(fr.decode_fw(""), "")


class Verdict(unittest.TestCase):
    def test_cases(self):
        self.assertEqual(fr.area_verdict(["PASS", "PASS"]), "PASS")
        self.assertEqual(fr.area_verdict(["FAIL", "FAIL"]), "FAIL")
        self.assertEqual(fr.area_verdict(["PASS", "FAIL"]), "PARTIAL")
        self.assertEqual(fr.area_verdict([]), "NOT RUN")
        self.assertEqual(fr.area_verdict(["SKIP"]), "NOT RUN")
        self.assertEqual(fr.area_verdict(["PASS", "SKIP"]), "PASS")


class Report(unittest.TestCase):
    RES = [{"tool": "proc/vmmap", "status": "PASS", "detail": "120 VMAs"},
           {"tool": "watchpoint/set", "status": "FAIL", "detail": "E_NO_DEBUGGER | x"},
           {"tool": "perf", "status": "PASS", "detail": "E_OK"},
           {"tool": "something new", "status": "SKIP", "detail": ""}]

    def test_report_content(self):
        t = fr.build_report({"fw": "12.40", "fw_raw": "0x12400000", "version": "1.2.0", "flavor": "tester", "title": "PPSA1", "kind": "PS5 (PPSA)"}, self.RES)
        self.assertIn("**12.40**", t)
        self.assertIn("tester build", t)
        self.assertIn("1 failed", t.replace("2 passed, ", ""))
        self.assertIn("Debugger (needs kstuff / ptrace) | **FAIL**", t)
        self.assertIn("something new: SKIP", t)            # a check outside every area is still listed
        self.assertIn("E_NO_DEBUGGER / x", t)               # pipes in details do not break the table
        self.assertIn("- **watchpoint/set**", t)

    def test_redaction(self):
        t = fr.redact("host 10.1.2.3 pin 123456 hash a123456b and 123456.", "10.1.2.3", "123456")
        self.assertNotIn("10.1.2.3", t)
        self.assertIn("<pin>", t)
        self.assertIn("a123456b", t)                         # a 6-digit run inside a word is not the PIN
        self.assertNotIn(" 123456 ", t)


if __name__ == "__main__":
    unittest.main()
