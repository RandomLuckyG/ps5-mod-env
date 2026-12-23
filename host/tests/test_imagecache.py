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
        if path.startswith("/proc/vmmap"):
            return {"ok": True, "data": {"vmas": getattr(self, "vmas", [])}}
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

class CodeDataTests(ImageCacheTests):
    VMAS = [{"start": "0x400000", "end": "0x401800", "prot": 5},      # code: 0x0000-0x1800
            {"start": "0x401800", "end": "0x402800", "prot": 3},      # writable data: 0x1800-0x2800
            {"start": "0x500000", "end": "0x501000", "prot": 3}]      # outside the image: ignored

    def test_volatile_ranges(self):
        self.assertEqual(imagecache.volatile_ranges(self.VMAS, 0x400000, len(IMAGE)), [[0x1800, 0x2800]])
        merged = imagecache.volatile_ranges([{"start": "0x400000", "end": "0x400100", "prot": 3},
                                             {"start": "0x400100", "end": "0x400200", "prot": 3},
                                             {"start": "0x400200", "end": "0x400300", "prot": 7}], 0x400000, 0x1000)
        self.assertEqual(merged, [[0, 0x200]])   # writable+executable (RWX) counts as code

    def test_stable_hash_ignores_writable_bytes(self):
        a, b = Path(self.tmp.name) / "a.bin", Path(self.tmp.name) / "b.bin"
        a.write_bytes(IMAGE)
        changed = bytearray(IMAGE)
        changed[0x1900] ^= 0xFF                                        # inside the writable range
        b.write_bytes(bytes(changed))
        r = [[0x1800, 0x2800]]
        self.assertEqual(imagecache.stable_sha256(a, r), imagecache.stable_sha256(b, r))
        changed[0x100] ^= 0xFF                                         # in code: must change the hash
        b.write_bytes(bytes(changed))
        self.assertNotEqual(imagecache.stable_sha256(a, r), imagecache.stable_sha256(b, r))

    def test_scan_separates_code_and_data(self):
        c = FakeClient()
        c.vmas = self.VMAS
        code = imagecache.scan_active(c, "10 11 12")                    # pattern occurs every 256 bytes
        self.assertTrue(all(h["region"] == "code" and not h.get("snapshot") for h in code["hits"]))
        self.assertTrue(all(int(h["offset"], 16) < 0x1800 for h in code["hits"]))
        self.assertGreater(code["skipped_data_hits"], 0)
        both = imagecache.scan_active(c, "10 11 12", include_data=True)
        data = [h for h in both["hits"] if h["region"] == "data"]
        self.assertTrue(data and all(h["snapshot"] for h in data))

    def test_cache_survives_a_change_in_writable_data_only(self):
        c = FakeClient()
        c.vmas = self.VMAS
        imagecache.scan_active(c, "10 11 12")
        key = imagecache.cache_key(c.info)
        img = imagecache.IMAGE_CACHE / (key + ".bin")
        data = bytearray(img.read_bytes())
        data[0x1900] ^= 0xFF
        img.write_bytes(bytes(data))
        self.assertIsNotNone(imagecache.cached_image(c.info))           # data changed: still valid
        data[0x100] ^= 0xFF
        img.write_bytes(bytes(data))
        self.assertIsNone(imagecache.cached_image(c.info))              # code changed: dump again


if __name__ == "__main__":
    unittest.main()
