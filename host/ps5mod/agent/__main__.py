"""python -m ps5mod.agent TASK.json --host <PS5_IP> --api-key <PIN> --run-dir DIR [--resume] [--max-seconds N] [--max-steps N] [--max-writes N]

Talks to the console named by --host. Nothing in the test suite does that; tests use a fake client.
Create the file DIR/KILL to stop a run at the next step.
"""
import argparse
import json
import sys
from pathlib import Path

from ..client import PS5Client
from .runner import Limits, Runner, load_task


def main() -> int:
    ap = argparse.ArgumentParser(prog="python -m ps5mod.agent", description=__doc__)
    ap.add_argument("task")
    ap.add_argument("--host", required=True)
    ap.add_argument("--api-key", default="")
    ap.add_argument("--run-dir", required=True)
    ap.add_argument("--resume", action="store_true")
    ap.add_argument("--max-steps", type=int, default=200)
    ap.add_argument("--max-seconds", type=float, default=600)
    ap.add_argument("--max-writes", type=int, default=0)
    a = ap.parse_args()
    runner = Runner(PS5Client(a.host, a.api_key), Path(a.run_dir), load_task(Path(a.task)),
                    Limits(a.max_steps, a.max_seconds, a.max_writes))
    summary = runner.run(resume=a.resume)
    print(json.dumps(summary, indent=2))
    return 0 if summary.get("status") == "done" else 1


if __name__ == "__main__":
    sys.exit(main())
