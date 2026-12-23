"""Reads the log written by the crashlog plugin (sdk/experiments/crashlog) and turns it into crash-report fields.

The kernel log only says `# signal: 4 (SIGILL)`; the plugin runs inside the game and writes the fault address and the
registers first. Merging them gives `diagnose()` a real `fault_rip`.
"""

import re
from typing import Any, Dict

_LINE = re.compile(r"^CRASH \[crashlog\] (\w+)=0x([0-9A-Fa-f]+)\s*$")


def parse_crashlog(text: str) -> Dict[str, Any]:
    """Fields of the LAST crash in the log, or {} when the log holds none."""
    regs: Dict[str, int] = {}
    for line in text.splitlines():
        if line.startswith("INFO [crashlog] install_result"):
            regs = {}  # a new plugin start: forget an older crash
        m = _LINE.match(line.strip())
        if m:
            key, val = m.group(1), int(m.group(2), 16)
            if key == "signal":
                regs = {}
            regs[key] = val
    if "rip" not in regs and "fault_addr" not in regs:
        return {}
    rip = regs.get("rip") or regs.get("fault_addr", 0)
    out: Dict[str, Any] = {"fault_rip": hex(rip), "signal_number": regs.get("signal"),
                           "fault_addr": hex(regs.get("fault_addr", 0)), "source": "crashlog plugin"}
    out["registers"] = {k: hex(v) for k, v in regs.items() if k not in ("signal", "si_code", "fault_addr")}
    return out


def merge_into(crash: Dict[str, Any], log_text: str) -> Dict[str, Any]:
    """Adds the plugin's fields to a crash report that has no fault address of its own."""
    extra = parse_crashlog(log_text)
    if not extra:
        return crash
    merged = dict(crash)
    if str(merged.get("fault_rip", "0x0")).strip().lower() in ("", "0", "0x0", "none"):
        merged.update(extra)          # the report had no address: the plugin's one is used
    else:
        merged["crashlog"] = extra    # the report has its own address: keep it, attach the plugin's for comparison
    return merged
