import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ps5mod import vfs_hook as v  # noqa: E402

# Both listings were disassembled with objdump (-M intel) and read instruction by instruction.
REDIRECT = ("51415241534989fa4c8d1df1010000418a0a413a0b751b84c9740849ffc249ffc3ebecf048ff05dd000000488d3dce020000"
            "415b415a59ff25c3000000")
RECORDER = ("51524152415341bb01000000f04c0fc11df30000004983e33f49c1e3074c8d15dc0300004d01da4989fbb97f000000418a13"
            "41881249ffc349ffc284d27408ffc975ec41c60200415b415a5a59ff25ad000000")


class Redirect(unittest.TestCase):
    def test_code_is_the_verified_listing(self):
        img = v.build_cave("/app0/Media/a", "/data/x/a")
        self.assertEqual(img[: len(REDIRECT) // 2].hex(), REDIRECT)

    def test_layout(self):
        img = v.build_cave("/app0/Media/a", "/data/x/a")
        self.assertEqual(len(img), v.CAVE_MIN)
        self.assertEqual(img[v.SRC_OFF: v.SRC_OFF + 14], b"/app0/Media/a\0")
        self.assertEqual(img[v.DST_OFF: v.DST_OFF + 10], b"/data/x/a\0")
        self.assertEqual(img[v.SLOT_OFF: v.SLOT_OFF + 16], bytes(16))  # slot and counter start at zero
        self.assertGreater(v.SLOT_OFF, len(REDIRECT) // 2)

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
