import random
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import synth_image as si  # noqa: E402
from ps5mod.port import NewIndex, port_site, port_xml  # noqa: E402
from ps5mod.port.x86mask import code_mask, scan_ops  # noqa: E402


class Mask(unittest.TestCase):
    def test_call_and_lea_are_masked(self):
        code = b"\x55\xE8\x10\x20\x30\x40\x48\x8D\x05\x01\x02\x03\x04\xC3"
        wild = code_mask(code)
        self.assertEqual([i for i, w in enumerate(wild) if w], [2, 3, 4, 5, 9, 10, 11, 12])
        self.assertEqual([k for _, k in scan_ops(code)], ["call", "rip"])

    def test_plain_code_not_masked_and_truncation_safe(self):
        code = b"\x48\x89\xE5\x31\xC0\xC3"
        self.assertFalse(any(code_mask(code)))
        full = b"\xE8\x01\x02\x03\x04\x0F\x85\x01\x02\x03\x04\x48\x8D\x05\x01\x02\x03\x04"
        for n in range(len(full) + 1):
            code_mask(full[:n])  # must never raise or read past the end


class Synthetic(unittest.TestCase):
    def run_scenario(self, seed, **evolve_kw):
        rng = random.Random(seed)
        funcs, strings = si.make_program(rng)
        old, old_pos = si.build(funcs, strings)
        new_funcs, _ = si.evolve(rng, funcs, strings, **evolve_kw)
        new, new_pos = si.build(new_funcs, strings)
        idx = NewIndex(new)
        stats = dict(total=0, relocated=0, wrong=0, changed=0, changed_relocated=0, missed=0)
        for uid, off, ln in si.raw_sites(funcs, old_pos, rng, per_func=2):
            r = port_site(old, new, off, ln, idx)
            old_b = si.raw_bytes_of(funcs, uid)
            new_b = si.raw_bytes_of(new_funcs, uid)
            stats["total"] += 1
            if new_b != old_b:  # the instruction itself changed: porting it would be wrong
                stats["changed"] += 1
                if r["status"] == "relocated":
                    stats["changed_relocated"] += 1
                continue
            if r["status"] == "relocated":
                stats["relocated"] += 1
                if r["new_off"] != new_pos[uid]:
                    stats["wrong"] += 1
            else:
                stats["missed"] += 1
        return stats

    def test_precision_is_perfect_and_recall_high(self):
        for seed in range(6):
            s = self.run_scenario(seed)
            self.assertEqual(s["wrong"], 0, (seed, s))                 # a wrong relocation is the worst outcome
            self.assertEqual(s["changed_relocated"], 0, (seed, s))     # changed code must not be "ported"
            unchanged = s["relocated"] + s["missed"]
            self.assertGreaterEqual(s["relocated"] / unchanged, 0.85, (seed, s))

    def test_shuffled_layout(self):
        s = self.run_scenario(11, shuffle=True)
        self.assertEqual(s["wrong"], 0, s)
        self.assertEqual(s["changed_relocated"], 0, s)
        self.assertGreaterEqual(s["relocated"] / (s["relocated"] + s["missed"]), 0.8, s)

    def test_identical_copies_are_never_guessed(self):
        rng = random.Random(3)
        body = [("raw", si.rand_raw(rng), i) for i in range(80)] + [("raw", b"\xC3", 80)]
        funcs = [si.Func("f0", list(body)), si.Func("f1", [("raw", o[1], o[2] + 1000) for o in body])]
        old, pos = si.build(funcs, {})
        new, _ = si.build(funcs, {})
        site = next(u for u in range(38, 42) if len(body[u][1]) >= 5)
        r = port_site(old, new, pos[site], len(body[site][1]))
        self.assertEqual(r["status"], "unresolved", r)
        self.assertIn("ambiguous", r["reason"])

    def test_out_of_range_and_garbage(self):
        r = port_site(b"\x00" * 16, b"\x00" * 16, 14, 8)
        self.assertEqual(r["status"], "unresolved")
        self.assertEqual(port_site(b"", b"", 0, 1)["status"], "unresolved")
        self.assertEqual(port_site(b"\x90" * 64, b"\x90" * 64, 10, 3)["status"], "unresolved")  # all-NOP: no information
        self.assertEqual(port_site(b"\x00" * 4096, b"\x00" * 4096, 100, 8)["status"], "unresolved")


class XmlPorting(unittest.TestCase):
    def setUp(self):
        rng = random.Random(5)
        self.funcs, strings = si.make_program(rng, n_funcs=60)
        self.old, self.old_pos = si.build(self.funcs, strings)
        # new version: two instructions added at the start of the first function; everything after it moves
        nf = [si.Func(f.name, list(f.ops)) for f in self.funcs]
        nf[0].ops = [("raw", si.rand_raw(rng), 90001), ("raw", si.rand_raw(rng), 90002)] + nf[0].ops
        self.new, self.new_pos = si.build(nf, strings)
        self.sites = si.raw_sites(self.funcs[10:], self.old_pos, rng)[:3]
        self.assertNotEqual(self.old_pos[self.sites[0][0]], self.new_pos[self.sites[0][0]])

    def xml(self):
        lines = "\n".join(f'      <Line Type="bytes" Address="0x{si.BASE + off:x}" Value="{"90" * ln}"/>' for _, off, ln in self.sites)
        return ('<Patch><TitleID><ID>PPSA00001</ID></TitleID>\n  <Metadata Title="t" Name="NOPs" AppVer="01.000" AppElf="eboot.bin" '
                'ImageBase="0x400000">\n    <PatchList>\n' + lines + "\n    </PatchList>\n  </Metadata>\n</Patch>\n")

    def test_complete_block_gets_new_version_and_addresses(self):
        res = port_xml(self.old, self.new, self.xml(), new_app_ver="01.001")
        self.assertEqual(res["summary"]["lines_not_ported"], 0, res["blocks"])
        self.assertIn('AppVer="01.001"', res["xml"])
        for uid, _, _ in self.sites:
            self.assertIn(f'Address="0x{si.BASE + self.new_pos[uid]:x}"', res["xml"])
        self.assertTrue(res["blocks"][0]["complete"])

    def test_partial_block_keeps_old_version(self):
        broken = self.xml().replace('Value="9090', 'Value="9090', 1)
        # add a line pointing at garbage outside the image
        broken = broken.replace("    </PatchList>", '      <Line Type="bytes" Address="0x7fffff00" Value="90"/>\n    </PatchList>')
        res = port_xml(self.old, self.new, broken, new_app_ver="01.001")
        self.assertEqual(res["summary"]["lines_not_ported"], 1)
        self.assertIn('AppVer="01.000"', res["xml"])        # NOT applied to the new version
        self.assertNotIn('AppVer="01.001"', res["xml"])
        self.assertIn("NOT PORTED", res["xml"])
        self.assertFalse(res["blocks"][0]["complete"])

    def test_mask_lines_are_checked_not_rewritten(self):
        _, o, ln = next(x for x in self.sites if x[2] >= 5)
        pat = " ".join(f"{b:02X}" for b in self.old[o:o + ln])
        xml = ('<Patch><Metadata Name="m" AppVer="01.000"><PatchList>'
               f'<Line Type="mask" Address="{pat}" Value="90"/>'
               '<Line Type="mask" Address="DE AD BE EF 00 11 22 33 44 55 66" Value="90"/>'
               "</PatchList></Metadata></Patch>")
        res = port_xml(self.old, self.new, xml, new_app_ver="01.001")
        st = [ln["status"] for ln in res["blocks"][0]["lines"]]
        self.assertEqual(st, ["ok", "unresolved"])
        self.assertIn(f'Address="{pat}"', res["xml"])
        self.assertIn('AppVer="01.000"', res["xml"])

    def test_no_comment_injection_from_attributes(self):
        xml = '<Patch><Metadata Name="x" AppVer="1"><PatchList><Line Type="bytes" Address="0x7fffffff" Value="9--0"/></PatchList></Metadata></Patch>'
        res = port_xml(self.old, self.new, xml)
        self.assertNotIn("--->", res["xml"])
        self.assertEqual(res["xml"].count("-->"), 1)


if __name__ == "__main__":
    unittest.main()
