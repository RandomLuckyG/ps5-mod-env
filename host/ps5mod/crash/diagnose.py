"""Maps /data/ps5_mod_env/crashes/crash_*.json (from the daemon's panic watch) to evidence.

Input: the crash report plus an optional context captured while the game was still up (vmmap, active patches, hooks,
plugins, enabled mod journals, symbols). Output: where the fault is (module, offset, symbol) and a ranked list of
suspects, each with its evidence. This is evidence, not a verdict: the report says so and never claims a cause.

Confidence is a heuristic score in [0, 1], not a probability. Rules (each adds a named piece of evidence):
  plugin   fault address inside a mapping named after the plugin                          0.90
           plugin path/name appears in the kernel log tail                               +0.30 (cap 0.95)
  hook     fault address inside the hook's trampoline page                                0.80
           fault address within 0x20 bytes of the hooked address                          0.80
  patch    fault address within 0x20 bytes of an active patch                             0.70
           within 0x400 bytes (same function, probably)                                   0.30
  mod      an enabled mod's patch range within 0x20 / 0x400 bytes of the fault RVA        0.80 / 0.30
"""
import json
import re
from typing import Any, Dict, List, Optional, Tuple

PROT_R, PROT_W, PROT_X = 1, 2, 4
DEFAULT_BASE = 0x400000


def _hex(v: Any) -> int:
    try:
        return int(str(v), 0)
    except (TypeError, ValueError):
        return 0


def nearest_symbol(symbols: List[Tuple[int, str]], rva: int, max_distance: int = 0x4000) -> Optional[str]:
    best = None
    for r, name in symbols:
        if r <= rva and (best is None or r > best[0]):
            best = (r, name)
    if best and rva - best[0] <= max_distance:
        off = rva - best[0]
        return best[1] if off == 0 else f"{best[1]}+0x{off:x}"
    return None


def _module_of(rip: int, vmas: List[Dict[str, Any]]) -> Dict[str, Any]:
    hit = None
    for v in vmas:
        if _hex(v.get("start")) <= rip < _hex(v.get("end")):
            hit = v
            break
    if not hit:
        return {}
    name = hit.get("name") or ""
    base = _hex(hit.get("start"))
    if name:  # a module is made of several mappings with the same name: its base is the lowest start
        base = min(_hex(v.get("start")) for v in vmas if v.get("name") == name)
    prot = int(hit.get("prot", 0))
    return {"name": name, "base": base, "offset": rip - base, "prot": prot, "start": _hex(hit.get("start")), "end": _hex(hit.get("end"))}


def _add(suspects: Dict[Tuple[str, str], Dict[str, Any]], kind: str, ident: str, conf: float, why: str) -> None:
    s = suspects.setdefault((kind, ident), {"kind": kind, "id": ident, "confidence": 0.0, "evidence": []})
    s["confidence"] = round(min(0.95, max(s["confidence"], conf)), 2)
    s["evidence"].append(why)


def diagnose(crash: Dict[str, Any], ctx: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
    ctx = ctx or {}
    rip = _hex(crash.get("fault_rip"))
    rva = _hex(crash.get("fault_rva"))
    vmas = (ctx.get("vmmap") or {}).get("vmas") or ctx.get("vmas") or []
    notes: List[str] = []
    image_base = _hex(ctx.get("image_base")) or (rip - rva if rip and rva and rip >= rva else 0)
    mod = _module_of(rip, vmas) if rip else {}
    if not rip:
        notes.append("the crash report has no fault address (rip): nothing can be mapped")
    if not vmas:
        notes.append("no vmmap in the context: the module is guessed from the RVA only")
    fault: Dict[str, Any] = {"rip": hex(rip), "rva": hex(rva), "title_id": crash.get("title_id", ""), "proc_name": crash.get("proc_name", ""),
                             "module": mod.get("name") or ("eboot (by rva)" if rva else "unknown"), "module_offset": hex(mod["offset"]) if mod else ""}
    if mod:
        p = mod["prot"]
        fault["region"] = {"start": hex(mod["start"]), "end": hex(mod["end"]), "prot": ("r" if p & PROT_R else "-") + ("w" if p & PROT_W else "-") + ("x" if p & PROT_X else "-")}
        if not mod["name"]:
            fault["region_kind"] = "anonymous executable memory (hook trampoline, code cave or plugin image)" if p & PROT_X else "anonymous data memory"
            if p & PROT_X:
                notes.append("executing from anonymous memory: look at hooks, caves and manually mapped plugins first")
        elif p & PROT_X == 0:
            fault["region_kind"] = "non-executable mapping (jump into data?)"
    syms = [(int(r), n) for r, n in ctx.get("symbols", [])]
    fault["symbol"] = nearest_symbol(syms, rva) if rva else None

    suspects: Dict[Tuple[str, str], Dict[str, Any]] = {}
    klog = " ".join((crash.get("klog_before") or []) + (crash.get("klog_tail_50") or [])) + " " + str(crash.get("trigger_line", ""))
    for pl in ctx.get("plugins", []):
        path = pl.get("path", "")
        base = path.rsplit("/", 1)[-1]
        ident = path or str(pl.get("id"))
        if mod and mod.get("name") and base and base in mod["name"]:
            _add(suspects, "plugin", ident, 0.90, f"fault address is inside mapping '{mod['name']}'")
        if base and base in klog:
            _add(suspects, "plugin", ident, 0.30, f"'{base}' appears in the kernel log tail")
        if pl.get("healthy_3000ms") is False:
            _add(suspects, "plugin", ident, 0.30, "plugin was reported unhealthy after injection")
    for h in ctx.get("hooks", []):
        if not h.get("active", True):
            continue
        ident = f"hook {h.get('id')} {h.get('name', '')}".strip()
        tramp, target = _hex(h.get("trampoline")), _hex(h.get("target"))
        if tramp and tramp <= rip < tramp + 0x1000:
            _add(suspects, "hook", ident, 0.80, f"fault address is inside the hook's trampoline page ({hex(tramp)})")
        if target and abs(rip - target) <= 0x20:
            _add(suspects, "hook", ident, 0.80, f"fault address is {abs(rip - target)} bytes from the hooked address {hex(target)}")
    for p in ctx.get("patches", []):
        if not p.get("active", True):
            continue
        ident = f"patch {p.get('id')} {p.get('name', '')}".strip()
        d = abs(rip - _hex(p.get("addr")))
        if d <= 0x20:
            _add(suspects, "patch", ident, 0.70, f"fault address is {d} bytes from the patched address {p.get('addr')}")
        elif d <= 0x400:
            _add(suspects, "patch", ident, 0.30, f"patched address is {d} bytes away (same function, probably)")
    if crash.get("signal"):
        fault["signal"] = crash["signal"]
    if _hex(crash.get("fault_addr")):
        fault["fault_addr"] = crash["fault_addr"]
        if crash.get("fault_module"):
            fault["fault_addr_module"] = crash["fault_module"]
    if "XO_VIOLATION" in str(crash.get("signal", "")):
        notes.append("execute-only violation: the code at rip READ memory that is execute-only (typically a hook or detour reading libkernel code); "
                     "fault_addr is the address it read")
    for j in ctx.get("mod_journals", []):
        if j.get("state") != "enabled":
            continue
        for r in j.get("ranges", []):
            r_rva = _hex(r.get("start")) - DEFAULT_BASE  # journal ranges are normalised to the default image base
            length = len(str(r.get("bytes", ""))) // 2
            d = 0 if r_rva <= rva < r_rva + max(length, 1) else min(abs(rva - r_rva), abs(rva - (r_rva + length)))
            if rva and d <= 0x20:
                _add(suspects, "mod", j["id"], 0.80, f"its patch at RVA {hex(r_rva)} is {d} bytes from the fault RVA")
            elif rva and d <= 0x400:
                _add(suspects, "mod", j["id"], 0.30, f"its patch at RVA {hex(r_rva)} is {d} bytes from the fault RVA")
    if not rip:
        # No fault address (the console's kernel log prints only the signal): all we can say is what was active.
        m = re.search(r"signal:\s*(\d+)\s*\(([A-Z]+)\)", klog)
        if m:
            fault["signal"] = f"{m.group(2)} ({m.group(1)})"
        why = "was active when the game crashed (the report has no fault address: co-occurrence only, not evidence of cause)"
        for h in ctx.get("hooks", []):
            if h.get("active", True):
                _add(suspects, "hook", f"hook {h.get('id')} {h.get('name', '')}".strip(), 0.20, why)
        for p in ctx.get("patches", []):
            if p.get("active", True):
                _add(suspects, "patch", f"patch {p.get('id')} {p.get('name', '')}".strip(), 0.20, why)
        for pl in ctx.get("plugins", []):
            _add(suspects, "plugin", pl.get("path", "") or str(pl.get("id")), 0.20, why)
        for j in ctx.get("mod_journals", []):
            if j.get("state") == "enabled":
                _add(suspects, "mod", j["id"], 0.20, why)
    ranked = sorted(suspects.values(), key=lambda s: -s["confidence"])
    if not ranked:
        notes.append("no enabled mod, patch, hook or plugin is near the fault: the crash may be unrelated to the mods")
    return {"verdict": "evidence only, not a diagnosis", "fault": fault, "suspects": ranked, "notes": notes,
            "image_base": hex(image_base) if image_base else ""}


def collect_context(client: Any, symbols: Optional[List[Tuple[int, str]]] = None) -> Dict[str, Any]:
    """Reads what the daemon can tell about the running game. Only GET requests; the game must still be running."""
    def data(path: str) -> Dict[str, Any]:
        r = client.request_json("GET", path)
        return r.get("data") or {} if r.get("ok") else {}

    ctx: Dict[str, Any] = {"vmmap": data("/proc/vmmap"), "patches": data("/patch/list").get("patches", []),
                           "hooks": data("/hook/list").get("hooks", []), "plugins": data("/sprx/list").get("modules", []),
                           "symbols": symbols or [], "mod_journals": []}
    for m in data("/mods/list").get("mods", []):
        if m.get("state") == "enabled":
            r = client.request_json("GET", "/mods/journal", params={"id": m["id"]})
            if r.get("ok"):
                ctx["mod_journals"].append(r["data"])
    return ctx


def main(argv: Optional[List[str]] = None) -> int:
    import argparse
    ap = argparse.ArgumentParser(prog="python -m ps5mod.crash", description="Map a crash report to a module, symbol and plausible mods.")
    ap.add_argument("crash_json")
    ap.add_argument("--context", help="JSON saved by collect_context() while the game was up")
    ap.add_argument("--symbols", help="profile symbols file {rva: name}")
    ap.add_argument("--crashlog", help="plugin_logs/crashlog.log written by the crashlog plugin (gives the fault address)")
    a = ap.parse_args(argv)
    with open(a.crash_json, encoding="utf-8") as fh:
        crash = json.load(fh)
    if a.crashlog:
        from .crashlog import merge_into
        with open(a.crashlog, encoding="utf-8") as fh:
            crash = merge_into(crash, fh.read())
    ctx: Dict[str, Any] = {}
    if a.context:
        with open(a.context, encoding="utf-8") as fh:
            ctx = json.load(fh)
    if a.symbols:
        with open(a.symbols, encoding="utf-8") as fh:
            ctx["symbols"] = [(int(str(k), 0), str(v)) for k, v in json.load(fh).items()]
    print(json.dumps(diagnose(crash, ctx), indent=2))
    return 0
