"""Record of what the daemon really answered: the only accepted evidence for a bug report (stdlib only).

One JSON line per MCP tool call in ~/.ps5-mod-env/calls.jsonl, newest last, at most MAX_CALLS. It stays on this PC.
IP addresses, PINs and long texts are left out before anything is written.
"""

import json
import re
import time
import uuid
from pathlib import Path
from typing import Any, Dict

MAX_CALLS = 300
MAX_FIELDS = 80
SECRET = re.compile(r"(?i)key|pin$|pass|secret|token|nonce|(^|_)ip$|host|user|account")
PRIVATE = re.compile(r"\d{1,3}(?:\.\d{1,3}){3}|(?<![\w.])\d{6}(?!\w)")   # an IP address or a 6-digit PIN (GET /fs of pin.log)


def flat(value: Any, name: str = "", out: Any = None) -> Dict[str, Any]:
    """{"data": {"cpu": 0}} -> {"data.cpu": 0}; numbers, booleans and short texts only."""
    out = {} if out is None else out
    if len(out) >= MAX_FIELDS or SECRET.search(name.rsplit(".", 1)[-1]):
        return out
    if isinstance(value, dict):
        for k, v in value.items():
            flat(v, f"{name}.{k}" if name else str(k), out)
    elif isinstance(value, (bool, int, float)) or value is None:
        out[name] = value
    elif isinstance(value, str) and len(value) <= 60 and not PRIVATE.search(value):
        out[name] = value
    return out


def record(folder: Path, tool: str, args: Dict[str, Any], answer: Any) -> None:
    """Never raises: a full disk must not break the tool call."""
    try:
        answer = answer if isinstance(answer, dict) else {}
        path = str(args.get("path", "")).split("?", 1)[0] if tool == "ps5_api" else ""
        line = {"id": uuid.uuid4().hex[:8], "time": int(time.time()), "call": f"{tool} {args.get('method', 'GET')} {path}" if path else tool,
                "ok": answer.get("ok"), "code": answer.get("code", ""), "fields": flat({"data": answer.get("data")})}
        folder.mkdir(parents=True, exist_ok=True)
        file = folder / "calls.jsonl"
        old = file.read_text(encoding="utf-8").splitlines()[-(MAX_CALLS - 1):] if file.is_file() else []
        file.write_text("\n".join(old + [json.dumps(line)]) + "\n", encoding="utf-8")
    except Exception:
        pass
