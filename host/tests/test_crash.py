import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from ps5mod.crash import collect_context, diagnose, nearest_symbol  # noqa: E402

BASE = 0x400000 + 0x10000000  # the game's live image base in these synthetic files


def crash(rip, **kw):
    d = {"ts_ms": 1, "pid": 100, "proc_name": "eboot.bin", "title_id": "PPSA01234", "fault_rip": hex(rip), "fault_rva": hex(rip - BASE) if rip >= BASE else "0x0",
         "registers": "rax=1", "trigger_line": "fault", "klog_tail_50": []}
    d.update(kw)
    return d


def vmmap(*entries):
    return {"vmas": [{"start": hex(s), "end": hex(e), "prot": p, "type": 0, "name": n} for s, e, p, n in entries]}


GAME = [(BASE, BASE + 0x100000, 5, "eboot.bin"), (BASE + 0x100000, BASE + 0x200000, 3, "eboot.bin"),
        (0x7000000000, 0x7000100000, 7, "mymod.sprx"), (0x6000000000, 0x6000010000, 7, "")]


class Diagnose(unittest.TestCase):
    def test_fault_in_eboot_with_symbol_and_patch(self):
        rip = BASE + 0x1234
        ctx = {"vmmap": vmmap(*GAME), "symbols": [(0x1000, "Player::Update"), (0x2000, "Other")],
               "patches": [{"id": 3, "name": "God mode", "addr": hex(BASE + 0x1230), "active": True},
                           {"id": 4, "name": "far", "addr": hex(BASE + 0x9000), "active": True},
                           {"id": 5, "name": "off", "addr": hex(BASE + 0x1230), "active": False}]}
        r = diagnose(crash(rip), ctx)
        self.assertEqual(r["fault"]["module"], "eboot.bin")
        self.assertEqual(r["fault"]["module_offset"], "0x1234")
        self.assertEqual(r["fault"]["symbol"], "Player::Update+0x234")
        self.assertEqual([s["id"] for s in r["suspects"]], ["patch 3 God mode"])
        self.assertEqual(r["suspects"][0]["confidence"], 0.7)
        self.assertIn("evidence only", r["verdict"])

    def test_fault_inside_plugin_names_the_plugin(self):
        ctx = {"vmmap": vmmap(*GAME), "plugins": [{"id": 1, "path": "/data/mods/x/mymod.sprx", "healthy_3000ms": True},
                                                  {"id": 2, "path": "/data/mods/x/other.sprx", "healthy_3000ms": True}]}
        r = diagnose(crash(0x7000000800), ctx)
        self.assertEqual(r["suspects"][0]["id"], "/data/mods/x/mymod.sprx")
        self.assertEqual(r["suspects"][0]["kind"], "plugin")
        self.assertGreaterEqual(r["suspects"][0]["confidence"], 0.9)
        self.assertEqual(len(r["suspects"]), 1)

    def test_fault_in_anonymous_exec_memory_points_at_hooks(self):
        ctx = {"vmmap": vmmap(*GAME), "hooks": [{"id": 9, "name": "damage", "mode": "detour", "target": hex(BASE + 0x5000),
                                                   "trampoline": hex(0x6000000000), "active": True}]}
        r = diagnose(crash(0x6000000100), ctx)
        self.assertIn("anonymous executable", r["fault"]["region_kind"])
        self.assertEqual(r["suspects"][0]["kind"], "hook")
        self.assertEqual(r["suspects"][0]["confidence"], 0.8)
        self.assertTrue(any("anonymous memory" in n for n in r["notes"]))

    def test_enabled_mod_range_near_fault(self):
        rva = 0x45EC831
        journal = {"id": "fps-mod", "state": "enabled", "ranges": [{"start": hex(0x400000 + rva - 4), "bytes": "90909090"}]}
        gone = {"id": "disabled-mod", "state": "installing", "ranges": [{"start": hex(0x400000 + rva), "bytes": "90"}]}
        r = diagnose(crash(BASE + rva), {"vmmap": vmmap((BASE, BASE + 0x6000000, 5, "eboot.bin")), "mod_journals": [journal, gone]})
        self.assertEqual([s["id"] for s in r["suspects"]], ["fps-mod"])

    def test_no_suspects_says_so(self):
        r = diagnose(crash(BASE + 0x50), {"vmmap": vmmap(*GAME), "patches": [{"id": 1, "name": "x", "addr": hex(BASE + 0x90000), "active": True}]})
        self.assertEqual(r["suspects"], [])
        self.assertTrue(any("unrelated" in n for n in r["notes"]))

    def test_klog_mention_adds_evidence(self):
        ctx = {"vmmap": vmmap(*GAME), "plugins": [{"id": 1, "path": "/data/mods/x/mymod.sprx", "healthy_3000ms": True}]}
        r = diagnose(crash(BASE + 0x50, klog_tail_50=["loading mymod.sprx failed"]), ctx)
        self.assertEqual(r["suspects"][0]["confidence"], 0.3)

    def test_degenerate_inputs_do_not_raise(self):
        for c in ({}, {"fault_rip": "garbage"}, {"fault_rip": "0x0", "fault_rva": "0x0"}, {"fault_rip": None}):
            r = diagnose(c, None)
            self.assertIn("verdict", r)
        r = diagnose(crash(BASE + 0x10), {"vmmap": {"vmas": [{"start": "bad", "end": "bad"}]}, "patches": [{"addr": "x"}], "hooks": [{}], "plugins": [{}],
                                          "mod_journals": [{"id": "m", "state": "enabled", "ranges": [{}]}]})
        self.assertIn("fault", r)

    def test_nearest_symbol(self):
        syms = [(0x10, "a"), (0x100, "b")]
        self.assertEqual(nearest_symbol(syms, 0x100), "b")
        self.assertEqual(nearest_symbol(syms, 0x108), "b+0x8")
        self.assertIsNone(nearest_symbol(syms, 0x8))
        self.assertIsNone(nearest_symbol(syms, 0x100000))

    def test_cli_reads_files(self):
        from ps5mod.crash.diagnose import main
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "c.json"
            p.write_text(json.dumps(crash(BASE + 0x1234)))
            self.assertEqual(main([str(p)]), 0)


class NoFaultAddress(unittest.TestCase):
    """The console's kernel log prints only '# signal: 4 (SIGILL)': no rip. What was active is then the only thing to report."""

    def test_active_things_are_listed_at_low_confidence_with_the_signal(self):
        c = {"fault_rip": "0x0", "fault_rva": "0x0", "title_id": "T", "proc_name": "eboot.bin", "klog_tail_50": ["# signal: 4 (SIGILL)"]}
        ctx = {"hooks": [{"id": 1, "name": "h", "active": True}, {"id": 2, "name": "gone", "active": False}],
               "plugins": [{"path": "/data/x/p.sprx"}], "patches": [], "mod_journals": [{"id": "m", "state": "enabled", "ranges": []}]}
        r = diagnose(c, ctx)
        self.assertEqual(r["fault"]["signal"], "SIGILL (4)")
        ids = {(s["kind"], s["id"]): s["confidence"] for s in r["suspects"]}
        self.assertEqual(ids, {("hook", "hook 1 h"): 0.2, ("plugin", "/data/x/p.sprx"): 0.2, ("mod", "m"): 0.2})
        self.assertTrue(all("co-occurrence only" in s["evidence"][0] for s in r["suspects"]))

    def test_with_a_fault_address_nothing_changes(self):
        r = diagnose(crash(BASE + 0x1234), {"hooks": [{"id": 1, "name": "h", "active": True}]})
        self.assertNotIn("signal", r["fault"])
        self.assertEqual(r["suspects"], [])


class FakeClient:
    def request_json(self, method, path, body=None, params=None):
        data = {"/proc/vmmap": vmmap(*GAME), "/patch/list": {"patches": []}, "/hook/list": {"hooks": []}, "/sprx/list": {"modules": []},
                "/mods/list": {"mods": [{"id": "a", "state": "enabled"}, {"id": "b", "state": "not_installed"}]},
                "/mods/journal": {"id": (params or {}).get("id"), "state": "enabled", "ranges": []}}.get(path)
        return {"ok": data is not None, "data": data or {}}


class Collect(unittest.TestCase):
    def test_collect_context_reads_only_and_pulls_enabled_journals(self):
        ctx = collect_context(FakeClient(), [(1, "x")])
        self.assertEqual([j["id"] for j in ctx["mod_journals"]], ["a"])
        self.assertEqual(len(ctx["vmmap"]["vmas"]), 4)


if __name__ == "__main__":
    unittest.main()
