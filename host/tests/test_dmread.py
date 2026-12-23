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

class BulkRange(unittest.TestCase):
    class Fake:
        def __init__(self, fail_at=None):
            self.reads, self.fail_at = [], fail_at

        def request_json(self, method, path, body=None, params=None):
            return {"ok": True, "data": {"vmas": VMAS}}

    def run_range(self, addr, length, fail_at=None):
        fake = self.Fake(fail_at)
        calls = []

        def fake_read(client, pid, a, n, plugin=None, timeout_s=8.0):
            calls.append((a, n))
            if fail_at is not None and len(calls) == fail_at:
                raise dmread.DirectReadFailed("stalled")
            return bytes([(a + i) & 0xFF for i in range(n)])

        old = dmread.read_direct
        dmread.read_direct = fake_read
        try:
            return dmread.read_direct_range(fake, 1, addr, length), calls
        finally:
            dmread.read_direct = old

    def test_chunks_and_content(self):
        data, calls = self.run_range(0xFE0200000, 0x2800)   # 10 KB: 4096 + 4096 + 2048 ... inside 16 KB mapping
        self.assertEqual([n for _, n in calls], [4096, 4096, 2048])
        self.assertEqual(data[0x1000], (0xFE0201000) & 0xFF)
        self.assertEqual(len(data), 0x2800)

    def test_range_past_mapping_refused_before_any_read(self):
        with self.assertRaises(dmread.DirectReadRefused):
            self.run_range(0xFE0200000, 0x5000)              # mapping is only 16 KB

    def test_first_failure_stops_and_reports_progress(self):
        with self.assertRaisesRegex(dmread.DirectReadFailed, "stopped after 4096 of 12288"):
            self.run_range(0xFE0200000, 0x3000, fail_at=2)

    def test_size_limit(self):
        with self.assertRaises(dmread.DirectReadRefused):
            self.run_range(0xFE0200000, dmread.MAX_RANGE + 1)


if __name__ == "__main__":
    unittest.main()
