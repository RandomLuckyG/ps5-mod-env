"""Image cache: dump once per title + version, scan on the PC, verify with one read. No console involved."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from ps5mod import imagecache  # noqa: E402

IMAGE = bytes(range(256)) * 40  # 10240 bytes: every byte value repeats, so patterns have many hits
INFO = {"pid": 7, "title_id": "CUSA00001", "app_ver": "01.00", "image_base": "0x400000", "image_size": len(IMAGE)}


class FakeClient:
    def __init__(self, info=None, image=IMAGE):
        self.info = dict(info or INFO)
        self.image = image
        self.dumps = 0
        self.reads = []

    def dump_eboot(self, pid=None, out_path=None):
        self.dumps += 1
        Path(out_path).write_bytes(self.image)
        return Path(out_path)

    def request_json(self, method, path, body=None, params=None):
        if path == "/proc/active":
            return {"ok": True, "data": self.info}
        if path == "/mem/read":
            addr = int(body["addr"], 16)
            self.reads.append((addr, body["size"]))
            off = addr - 0x400000
            return {"ok": True, "data": {"hex": self.image[off:off + body["size"]].hex()}}
        return {"ok": False}


class ImageCacheTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.old = imagecache.IMAGE_CACHE
        imagecache.IMAGE_CACHE = Path(self.tmp.name) / "images"

    def tearDown(self):
        imagecache.IMAGE_CACHE = self.old
        self.tmp.cleanup()

    def test_dump_once_then_cache(self):
        c = FakeClient()
        r1 = imagecache.scan_active(c, "10 11 12")
        r2 = imagecache.scan_active(c, "10 11 12")
        self.assertEqual(c.dumps, 1)
        self.assertFalse(r1["from_cache"])
        self.assertTrue(r2["from_cache"])
        self.assertEqual(len(r1["hits"]), 40)
        self.assertEqual(r1["hits"][0]["offset"], "0x10")
        self.assertEqual(r1["hits"][0]["address"], hex(0x400010))

    def test_new_version_is_a_new_cache_entry(self):
        c = FakeClient()
        imagecache.scan_active(c, "00")
        c.info["app_ver"] = "01.01"
        imagecache.scan_active(c, "00")
        self.assertEqual(c.dumps, 2)
        c.info["app_ver"] = "01.00"
        imagecache.scan_active(c, "00")
        self.assertEqual(c.dumps, 2, "the first version is still cached")

    def test_corrupted_cache_is_dumped_again(self):
        c = FakeClient()
        imagecache.scan_active(c, "00")
        img = imagecache.IMAGE_CACHE / (imagecache.cache_key(INFO) + ".bin")
        img.write_bytes(b"x" * len(IMAGE))
        imagecache.scan_active(c, "00")
        self.assertEqual(c.dumps, 2)
        self.assertEqual(img.read_bytes(), IMAGE)

    def test_wildcards_and_limits(self):
        c = FakeClient()
        r = imagecache.scan_active(c, "05 ?? 07 ??", max_hits=3)
        self.assertEqual([h["offset"] for h in r["hits"]], ["0x5", "0x105", "0x205"])
        self.assertTrue(r["truncated"])
        with self.assertRaises(ValueError):
            imagecache.compile_pattern("48 ZZ")
        with self.assertRaises(ValueError):
            imagecache.compile_pattern("   ")

    def test_verify_uses_one_small_read_per_hit(self):
        c = FakeClient()
        r = imagecache.scan_active(c, "20 21 22", verify=True, max_hits=2)
        self.assertTrue(all(h["verified_live"] for h in r["hits"]))
        self.assertEqual(len(c.reads), 2)
        self.assertTrue(all(size <= 16 for _, size in c.reads))
        c.image = bytes(len(IMAGE))  # the console memory no longer matches the cached dump
        self.assertFalse(imagecache.verify_hit(c, 0x400020, "20 21 22"))

    def test_no_active_game(self):
        c = FakeClient(info={"pid": 0})
        self.assertEqual(imagecache.scan_active(c, "00")["code"], "E_NO_ACTIVE_GAME")
        self.assertEqual(c.dumps, 0)


if __name__ == "__main__":
    unittest.main()
