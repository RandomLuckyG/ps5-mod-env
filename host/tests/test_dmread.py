import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod import dmread  # noqa: E402

# Shape and values taken from a real Stormboy VM map (firmware 13.60)
VMAS = [
    {"start": "0x400000", "end": "0x1954000", "prot": 7, "type": 9},
    {"start": "0xfe0200000", "end": "0xfe0204000", "prot": 3, "type": 4},
    {"start": "0xfe0000000", "end": "0xfe0010000", "prot": 0, "type": 4},
    {"start": "0x7eeffc000", "end": "0x7ef000000", "prot": 5, "type": 5},
]


class CheckRequest(unittest.TestCase):
    def test_device_page_ok(self):
        self.assertEqual(dmread.check_request(VMAS, 0xFE0200000, 4096)["type"], 4)

    def test_last_bytes_ok_one_past_refused(self):
        dmread.check_request(VMAS, 0xFE0203FFF, 1)
        with self.assertRaises(dmread.DirectReadRefused):
            dmread.check_request(VMAS, 0xFE0203FFF, 2)

    def test_length_limits(self):
        for n in (0, -1, 4097):
            with self.assertRaises(dmread.DirectReadRefused):
                dmread.check_request(VMAS, 0xFE0200000, n)

    def test_not_readable_refused(self):
        with self.assertRaisesRegex(dmread.DirectReadRefused, "not readable"):
            dmread.check_request(VMAS, 0xFE0000000, 16)

    def test_other_types_refused(self):
        for a in (0x400000, 0x7EEFFC000):
            with self.assertRaisesRegex(dmread.DirectReadRefused, "not DEVICE"):
                dmread.check_request(VMAS, a, 16)

    def test_unmapped_refused(self):
        with self.assertRaisesRegex(dmread.DirectReadRefused, "not inside"):
            dmread.check_request(VMAS, 0x1000, 16)

    def test_parse_done(self):
        self.assertEqual(dmread.parse_done("OK 77 fe0200000 4096\n"), {"ok": True, "id": 77, "addr": 0xFE0200000, "len": 4096})
        self.assertEqual(dmread.parse_done("ERR 5 bad request file\n"), {"ok": False, "id": 5, "error": "bad request file"})
        with self.assertRaises(dmread.DirectReadFailed):
            dmread.parse_done("garbage")


if __name__ == "__main__":
    unittest.main()
