"""Keeps the console's log on the PC, so that the last lines are still there when the whole console goes down (stdlib only).

It asks GET /logs for the new lines and appends them to klog-<start>.txt, flushed at once. A daemon from 1.3.3 on answers as
soon as there is a new line, an older one is asked once a second. The very last lines before a sudden end can still be missing. A file can hold private details (game and account names): do not publish it unread.
The PIN and the console's address are replaced before a line is written.
"""

import re
import socket
import threading
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

NOISE = "[SceShellCore] FMEM"
OWN_FILE = re.compile(r"klog-\d{8}-\d{6}(-\d+)?\.txt")
MAX_FILE_BYTES = 20 * 1024 * 1024
MAX_FILES = 20
WAIT_MS = 1000         # how long the daemon may wait for a new line
PAUSE_S = 0.05         # between two such questions: a busy log comes in blocks, not line by line
GIVE_UP_S = 30 * 60

LOSS = {
    "daemon_gone": "the daemon does not answer, but the payload loader on port 9021 does: the console runs",
    "connection_refused": "the console answers on the network, but neither the daemon nor the loader runs (for example after a restart)",
    "console_lost": "the console does not answer at all. This can be a crash of the whole console, rest mode, a power cut or a lost network",
}


def port_state(host: str, port: int, timeout: float = 2.0) -> str:
    try:
        socket.create_connection((host, port), timeout=timeout).close()
        return "open"
    except ConnectionRefusedError:
        return "refused"
    except OSError:
        return "silent"


def loss_kind(daemon: str, loader: str) -> str:
    """States of the daemon's port and the loader's port -> key of LOSS."""
    if loader == "open":
        return "daemon_gone"
    return "connection_refused" if "refused" in (daemon, loader) or daemon == "open" else "console_lost"


class KlogRecorder:
    def __init__(self, client: Any, folder: Path, interval: float = 1.0, probe: Callable[[str, int], str] = port_state):
        self.client, self.folder, self.interval, self.probe = client, Path(folder), interval, probe
        self.file: Optional[Path] = None
        self.lines = self.gaps = self.failures = self.parts = 0
        self.last: Optional[Dict[str, Any]] = None      # last entry written
        self.loss = ""
        self.ended = ""
        self.last_status: Dict[str, Any] = {}
        self._status_at = self._lost_at = 0.0
        self._newest = 0                                # latest id the daemon named
        self.follows = False                            # the daemon waits for new lines itself
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None

    # --- files
    def _new_part(self, why: str) -> None:
        self.folder.mkdir(parents=True, exist_ok=True)
        stem = time.strftime("klog-%Y%m%d-%H%M%S")
        path, n = self.folder / f"{stem}.txt", 1
        while path.exists():
            n += 1
            path = self.folder / f"{stem}-{n}.txt"
        self.file = path
        self.parts += 1
        self._write(f"=== {why} ===")
        own = sorted((p for p in self.folder.iterdir() if OWN_FILE.fullmatch(p.name)), key=lambda p: p.stat().st_mtime)
        for p in own[:-MAX_FILES]:
            if p != path:
                p.unlink(missing_ok=True)

    def _write(self, text: str) -> None:
        for secret, name in ((getattr(self.client, "api_key", ""), "<PIN>"), (getattr(self.client, "host", ""), "<console>")):
            if secret:
                text = text.replace(secret, name)
        assert self.file is not None
        with open(self.file, "a", encoding="utf-8", newline="\n") as fh:
            fh.write(time.strftime("%H:%M:%S ") + text.replace("\r", " ").replace("\n", " ") + "\n")

    # --- one round
    def poll(self) -> bool:
        """True when the daemon answered."""
        since = max(0, self.last["id"] - 1) if self.last else 0     # the last known line comes again: is it still the same log?
        params: Dict[str, Any] = {"since_id": since, "source": "all", "tail": 2048}
        if self._newest and not self.failures:
            params.update(after=self._newest, wait_ms=WAIT_MS)
        r = self.client.request_json("GET", "/logs", params=params, timeout=4)
        if self.file is None:
            self._new_part("recording started")
        if not r.get("ok"):
            self._failed(str(r.get("hint") or r.get("code")))
            self._newest, self.follows = 0, False
            return False
        self._newest, self.follows = int(r["data"].get("latest_id") or 0), bool(r["data"].get("waited"))
        entries: List[Dict[str, Any]] = r["data"].get("entries") or []
        if self.failures:
            self._write(f"--- the daemon answers again after {self.failures} failed requests ---")
            self.failures, self.loss = 0, ""
        if self.last:
            same = entries[0] if entries and entries[0]["id"] == self.last["id"] else None
            restarted = r["data"].get("latest_id", 0) < self.last["id"] or (same is not None and same["msg"] != self.last["msg"])
            if restarted:
                self._new_part("the daemon was restarted: its log begins again")
                self.last = None
                return self.poll()
            if same is not None:
                if same.get("repeat", 1) > self.last.get("repeat", 1):
                    self._write(f"    (the line above {same['repeat']} times)")
                self.last = same
                entries = entries[1:]
            elif entries and entries[0]["id"] > self.last["id"] + 1:
                self.gaps += 1
                self._write(f"--- {entries[0]['id'] - self.last['id'] - 1} lines missing ---")
        for e in entries:
            self._write(f"{e['source']} {e['msg']}" + (f"    (x{e['repeat']})" if e.get("repeat", 1) > 1 else ""))
            self.last = e
            self.lines += 1
        if self.file and self.file.stat().st_size > MAX_FILE_BYTES:
            self._new_part("next part")
        if time.time() - self._status_at > 10:
            self._status_at = time.time()
            st = self.client.request_json("GET", "/console/status", timeout=4)
            if st.get("ok"):
                self.last_status = {"at": time.strftime("%H:%M:%S"), **st["data"]}
        return True

    def _failed(self, why: str) -> None:
        self.failures += 1
        if self.failures == 1:
            self._lost_at = time.time()
            self._write(f"no answer: {why}")
        # Looked at again later: a console that restarts is silent first, then refuses
        if self.failures == 3 or (self.failures > 3 and self.failures % 10 == 0):
            kind = loss_kind(self.probe(self.client.host, getattr(self.client, "http_port", 9500)), self.probe(self.client.host, 9021))
            if kind != self.loss:
                self.loss = kind
                self._write(f"--- {kind}: {LOSS[kind]} ---")

    # --- control
    def run(self) -> None:
        while not self._stop.is_set():
            try:
                ok = self.poll()
            except Exception as e:   # a full disk or a strange answer must not end the recording silently
                self.ended, ok = f"{type(e).__name__}: {e}", False
                self.failures += 1
            if ok:
                self.ended = ""
            elif self.failures and self._lost_at and time.time() - self._lost_at > GIVE_UP_S:
                self.ended = "stopped: no answer for 30 minutes"
                return
            if ok and self.follows:
                self._stop.wait(min(PAUSE_S, self.interval))
                continue
            self._stop.wait(self.interval if self.failures < 5 else max(self.interval, min(5.0, self.interval * 5)))

    def start(self) -> None:
        self._stop.clear()
        self._thread = threading.Thread(target=self.run, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread:
            self._thread.join(timeout=15)

    def running(self) -> bool:
        return bool(self._thread and self._thread.is_alive())

    def status(self) -> Dict[str, Any]:
        return {"running": self.running(), "file": str(self.file or ""), "lines": self.lines, "parts": self.parts, "gaps": self.gaps,
                "failed_requests": self.failures, "loss": self.loss, "loss_means": LOSS.get(self.loss, ""), "ended": self.ended,
                "last_status": self.last_status}


def read_tail(path: Path, lines: int = 200, noise: bool = False) -> List[str]:
    """The last lines of a recording; the memory statistics are left out here, never in the file."""
    with open(path, "rb") as fh:
        fh.seek(0, 2)
        fh.seek(max(0, fh.tell() - 4 * 1024 * 1024))
        text = fh.read().decode("utf-8", errors="replace").splitlines()
    return [x for x in text if noise or NOISE not in x][-max(1, min(lines, 2000)):]


def newest(folder: Path) -> Optional[Path]:
    files = [p for p in Path(folder).glob("klog-*.txt") if OWN_FILE.fullmatch(p.name)]
    return max(files, key=lambda p: (p.stat().st_mtime, p.name)) if files else None
