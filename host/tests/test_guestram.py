"""Values in save states: each kind of file, both byte orders, and the code for each emulator."""
import random
import struct
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ps5_ai_bridge as bridge  # noqa: E402
from ps5mod import guestram as g  # noqa: E402


class States(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)

    def put(self, name, data):
        (self.dir / name).write_bytes(data)
        return str(self.dir / name)

    def call(self, **args):
        return bridge.handle_mcp_call(None, "ps5_guest_ram", args)

    def test_ps2_states(self):
        files = []
        for i, health in enumerate((100, 80, 55)):
            ram = bytearray(32 << 20)
            struct.pack_into("<H", ram, 0x1415F8, health)
            struct.pack_into("<H", ram, 0x200000, 100)           # the same number somewhere else, does not change
            struct.pack_into("<f", ram, 0x300000, health - 0.001)
            files.append(str(self.dir / f"{i}.p2s"))
            with zipfile.ZipFile(files[-1], "w", zipfile.ZIP_DEFLATED) as z:
                z.writestr("eeMemory.bin", bytes(ram))
        r = self.call(action="find", console="ps2", dumps=files, values=[100, 80, 55], type="u16")["data"]
        self.assertEqual([a["address"] for a in r["addresses"]], ["0x001415f8"])
        r = self.call(action="find", console="ps2", dumps=files, changes=["less", "less"], type="u16")["data"]
        self.assertIn("0x001415f8", [a["address"] for a in r["addresses"]])
        self.assertNotIn("0x00200000", [a["address"] for a in r["addresses"]])
        r = self.call(action="find", console="ps2", dumps=files[:2], values=[100, 80], type="f32")["data"]
        self.assertEqual([a["address"] for a in r["addresses"]], ["0x00300000"])

    def test_ps1_memory_inside_a_compressed_state(self):
        code = random.Random(1).randbytes(0x4000)
        exe = (b"PS-X EXE".ljust(0x18, b"\0") + struct.pack("<II", 0x80010000, len(code))).ljust(0x800, b"\0") + code
        ram = bytearray(2 << 20)
        ram[0x10000:0x10000 + len(code)] = code
        struct.pack_into("<H", ram, 0x95C00, 321)
        state = bytes(777) + bytes(ram) + bytes(5000)
        packed = b"#RZIPv\x01#" + struct.pack("<IQ", 1 << 17, len(state))
        for at in range(0, len(state), 1 << 17):
            part = zlib.compress(state[at:at + (1 << 17)])
            packed += struct.pack("<I", len(part)) + part
        args = {"action": "find", "console": "ps1", "dumps": [self.put("a.state", packed)], "values": [321], "type": "u16"}
        self.assertIn("program", self.call(**args)["hint"])
        r = self.call(**args, program=self.put("SLUS", exe))
        self.assertEqual([a["address"] for a in r["data"]["addresses"]], ["0x80095c00"])
        other = exe[:0x800] + random.Random(2).randbytes(0x4000)
        self.assertIn("not found", self.call(**args, program=self.put("OTHER", other))["hint"])
        self.assertIn("cut off", self.call(**{**args, "dumps": [self.put("b.state", packed[:-900])]})["hint"])

    def test_big_endian(self):
        ram = bytearray(8 << 20)
        struct.pack_into(">I", ram, 0x1000, 0x12345)
        r = self.call(action="find", console="n64", dumps=[self.put("n", bytes(ram))], values=[0x12345], type="u32")["data"]
        self.assertEqual(r["addresses"], [{"address": "0x80001000", "value": 0x12345}])

    def test_wrong_use(self):
        a, b = self.put("a", bytes(16)), self.put("b", bytes(32))
        for args in ({"console": "ps9", "dumps": [a]}, {"console": "raw", "dumps": []}, {"console": "raw", "dumps": [a]},
                     {"console": "raw", "dumps": [a, b], "values": [0]}, {"console": "raw", "dumps": [a], "values": [300], "type": "u8"},
                     {"console": "raw", "dumps": [a], "values": [1, 2]}, {"console": "raw", "dumps": [str(self.dir / "none")], "values": [1]},
                     {"console": "raw", "dumps": [self.put("z.p2s", b"PK\x03\x04 broken")], "values": [1]}):
            r = self.call(action="find", **args)
            self.assertEqual(r["code"], "E_INVALID_ARG", args)
            self.assertTrue(r["hint"])

    def test_codes(self):
        elf = struct.pack("<4I", 0x464C457F, 1, 2, 0xF0000000)
        r = g.code("pnach", 0x1415F8, "u16", 999, "My [cheat]", elf, "SLES-00000")
        self.assertEqual(r["text"], "[My (cheat)]\npatch=1,EE,001415F8,short,03E7\n")
        self.assertEqual(r["file"], f"SLES-00000_{0x464C457F ^ 1 ^ 2 ^ 0xF0000000:08X}.pnach")
        self.assertIn(",word,3F800000", g.code("pnach", 0x100, "f32", 1.0)["text"])
        self.assertIn("_L 0x20112340 0x00000064", g.code("cwcheat", 0x08912340, "u32", 100)["text"])
        self.assertEqual(g.code("gameshark-ps1", 0x80095C00, "u16", 255)["text"], "80095C00 00FF\n")
        self.assertEqual(g.code("gameshark-ps1", 0x80095C00, "u32", 0x11223344)["text"], "80095C00 3344\n80095C02 1122\n")
        self.assertEqual(g.code("gameshark-n64", 0x80001000, "u32", 0x11223344)["text"], "81001000 1122\n81001002 3344\n")
        self.assertIn('cheat0_code = "30095C00 0009"', g.code("gameshark-ps1", 0x80095C00, "u8", 9)["retroarch_cht"])
        for args in (("pnach", 0x3000000, "u8", 1), ("cwcheat", 0x100, "u8", 1), ("x", 0, "u8", 1), ("pnach", 0, "u8", 256), ("gameshark-ps1", 0x80200000, "u8", 1)):
            with self.assertRaises(g.GuestError):
                g.code(*args)


if __name__ == "__main__":
    unittest.main()
