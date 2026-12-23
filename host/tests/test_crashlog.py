"""The crashlog plugin's log (real text from a SIGILL in a game thread on a console, 2026-12-23) feeds the crash mapper."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from ps5mod.crash import diagnose  # noqa: E402
from ps5mod.crash.crashlog import merge_into, parse_crashlog  # noqa: E402

REAL = """INFO [crashlog] install_result(0=ok)=0x0000000000000000
INFO [crashlog] crash handler installed for SIGILL, SIGBUS, SIGSEGV, SIGFPE
INFO [crashlog] pthread_create(0=ok)=0x0000000000000000
INFO [crashlog] THREAD-SELFTEST ud2 address (the log must show this as rip)=0x000000021038418b
CRASH [crashlog] signal=0x0000000000000004
CRASH [crashlog] si_code=0x0000000000000005
CRASH [crashlog] fault_addr=0x000000021038418b
CRASH [crashlog] rip=0x000000021038418b
CRASH [crashlog] rsp=0x00000007ee68bfc0
CRASH [crashlog] rdi=0x0000000880f55540
CRASH [crashlog] rflags=0x0000000000010202
CRASH [crashlog] passing the signal on to the previous handler
"""


class CrashlogTests(unittest.TestCase):
    def test_parse_real_log(self):
        d = parse_crashlog(REAL)
        self.assertEqual(d["fault_rip"], "0x21038418b")
        self.assertEqual(d["signal_number"], 4)
        self.assertEqual(d["registers"]["rsp"], "0x7ee68bfc0")
        self.assertNotIn("si_code", d["registers"])

    def test_no_crash_in_log(self):
        self.assertEqual(parse_crashlog("INFO [crashlog] crash handler installed\n"), {})
        self.assertEqual(parse_crashlog(""), {})

    def test_last_crash_wins_and_restart_forgets_old_one(self):
        two = REAL + REAL.replace("21038418b", "210000000")
        self.assertEqual(parse_crashlog(two)["fault_rip"], "0x210000000")
        restarted = REAL + "INFO [crashlog] install_result(0=ok)=0x0000000000000000\n"
        self.assertEqual(parse_crashlog(restarted), {})

    def test_merge_fills_a_missing_address_but_never_overrides_one(self):
        report = {"fault_rip": "0x0", "fault_rva": "0x0", "title_id": "CUSA14233"}
        self.assertEqual(merge_into(report, REAL)["fault_rip"], "0x21038418b")
        own = {"fault_rip": "0x500000", "fault_rva": "0x100000"}
        m = merge_into(own, REAL)
        self.assertEqual(m["fault_rip"], "0x500000")
        self.assertEqual(m["crashlog"]["fault_rip"], "0x21038418b")

    def test_diagnose_gets_an_address_from_the_plugin(self):
        merged = merge_into({"fault_rip": "0x0", "fault_rva": "0x0"}, REAL)
        res = diagnose(merged, {})
        self.assertFalse(any("no fault address" in n for n in res.get("notes", [])))


if __name__ == "__main__":
    unittest.main()
