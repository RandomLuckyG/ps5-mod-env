import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod import vfs_hook as v  # noqa: E402

# All three listings were disassembled with objdump (-M intel) and read instruction by instruction.
REDIRECT = ("51415241534989fa4c8d1df1070000418a0a413a0b752084c9740849ffc249ffc3ebecf048ff05dd030000488d3dce080000e900000000"
            "415b415a59ff25be030000")
REDIRECT2 = ("51415241534989fa4c8d1df1070000418a0a413a0b752084c9740849ffc249ffc3ebecf048ff05dd030000488d3dce080000e9320000004989fa"
             "4c8d1dbf090000418a0a413a0b752084c9740849ffc249ffc3ebecf048ff05ab030000488d3d9c0a0000e900000000415b415a59ff258c030000")
RECORDER = ("51524152415341bb01000000f04c0fc11df30000004983e33f49c1e3074c8d15dc0300004d01da4989fbb97f000000418a13"
            "41881249ffc349ffc284d27408ffc975ec41c60200415b415a5a59ff25ad000000")


class Redirect(unittest.TestCase):
    def test_code_is_the_verified_listing(self):
        img = v.build_cave("/app0/Media/a", "/data/x/a")
        self.assertEqual(img[: len(REDIRECT) // 2].hex(), REDIRECT)

    def test_two_entries_are_the_verified_listing(self):
        img = v.build_cave([("/app0/Media/a", "/data/x/a"), ("/app0/b", "/data/y")])
        self.assertEqual(img[: len(REDIRECT2) // 2].hex(), REDIRECT2)

    def test_layout(self):
        img = v.build_cave([("/app0/Media/a", "/data/x/a"), ("/app0/b", "/data/y")])
        self.assertEqual(len(img), v.CAVE_MIN)
        e0, e1 = v.ENTRY_BASE, v.ENTRY_BASE + v.ENTRY_STRIDE
        self.assertEqual(img[e0: e0 + 14], b"/app0/Media/a\0")
        self.assertEqual(img[e0 + v.DST_DELTA: e0 + v.DST_DELTA + 10], b"/data/x/a\0")
        self.assertEqual(img[e1: e1 + 8], b"/app0/b\0")
        self.assertEqual(img[v.SLOT_OFF: v.SLOT_OFF + 16], bytes(16))  # slot and counter start at zero
        self.assertGreater(v.SLOT_OFF, len(REDIRECT2) // 2)

    def test_entry_count_limits(self):
        with self.assertRaises(ValueError):
            v.build_cave([])
        with self.assertRaises(ValueError):
            v.build_cave([("/a", "/b")] * (v.MAX_ENTRIES + 1))
        v.build_cave([("/a", "/b")] * v.MAX_ENTRIES)

    def test_rejects_bad_paths(self):
        for src, dst in [("", "/a"), ("/a", ""), ("a", "/b"), ("/a", "b"), ("/" + "x" * 255, "/b"), ("/a\0b", "/c"), ("/é", "/c")]:
            with self.assertRaises((ValueError, UnicodeEncodeError)):
                v.build_cave(src, dst)

    def test_longest_path_fits(self):
        v.build_cave("/" + "x" * 254, "/" + "y" * 254)


class Recorder(unittest.TestCase):
    def test_code_is_the_verified_listing(self):
        self.assertEqual(v.build_recorder()[: len(RECORDER) // 2].hex(), RECORDER)

    def test_size_and_ring(self):
        img = bytearray(v.build_recorder())
        self.assertEqual(len(img), v.REC_CAVE_MIN)
        for n, p in enumerate(["/a", "/b", "/c"]):
            off = v.REC_RING_OFF + n * v.REC_ENTRY
            img[off: off + len(p) + 1] = p.encode() + b"\0"
        self.assertEqual(v.read_ring(bytes(img), 3), ["/a", "/b", "/c"])
        self.assertEqual(v.read_ring(bytes(img), 0), [])

    def test_ring_wraps_oldest_first(self):
        img = bytearray(v.build_recorder())
        for n in range(70):
            off = v.REC_RING_OFF + (n % 64) * v.REC_ENTRY
            p = f"/p{n}".encode() + b"\0"
            img[off: off + len(p)] = p
        ring = v.read_ring(bytes(img), 70)
        self.assertEqual(len(ring), 64)
        self.assertEqual((ring[0], ring[-1]), ("/p6", "/p69"))


if __name__ == "__main__":
    unittest.main()
