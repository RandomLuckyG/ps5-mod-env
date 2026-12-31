#!/usr/bin/env python3
"""Prepare a GitHub issue about ps5-mod-env itself. This script never sends anything (stdlib only).

    python report.py firmware 14.42            (the check that ps5_install_daemon stored)
    python report.py calls                     (what the daemon answered lately, with ids)
    python report.py bug --calls ID,ID [--field data.name] --title "..." --what "..." --steps "..." --expected "..."
    python report.py off | on | setting        (stop or allow the offers on this PC, for every agent)

Nothing is reported on somebody's word: a firmware report needs the log that came from the console, a bug needs at least
two recorded answers that show it. Firmware and daemon version come from those records, never from an argument.
A firmware report is rebuilt from a fixed list of fields, so nothing else of the log can get in. Free text is refused
when it looks like it holds an address, a PIN, an account or a path. Prints JSON: status "ask" (show title and body to
the user and ask), "off" / "known" / "nothing_new" / "not_ready" (do not ask), or "refused" (rewrite the text).
"""

import argparse
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import urllib.parse
import urllib.request
from pathlib import Path

REPO = "RandomLuckyG/ps5-mod-env"
TABLE = f"https://raw.githubusercontent.com/{REPO}/main/docs/compatibility.json"
VERIFIED = ("13.60",)   # the published table (docs/compatibility.json) is used when the script runs
HOME = Path.home() / ".ps5-mod-env"   # written by the bridge (host/ps5mod/release.py, calls.py)
ANSWERS = Path.home() / ".ps5-mod-env" / "report-answers.json"
# Answers that are the caller's or the setup's fault, or the console being off
NOT_A_BUG = {"E_NET", "E_UNAUTHORIZED", "E_INVALID_ARG", "E_NO_ACTIVE_GAME", "E_GAME_RUNNING", "E_PATH_FORBIDDEN", "E_SYS_PROC_LOCKED", "E_FILE_NOT_FOUND",
             "E_NOT_FOUND", "E_PROC_NOT_FOUND", "E_LOADER_UNREACHABLE", "E_LOADER_NOT_READY", "E_NO_ANSWER", "E_DOWNLOAD", "E_ALREADY_RUNNING",
             "E_CHECK_PENDING", "E_CHECK_FAILED", "E_CHECK_UNREADABLE", "E_FIRMWARE_MISMATCH", "E_GAME_UNKNOWN", "E_BUSY", "E_BINARY",
             "E_NOT_EXECUTABLE", "E_TYPE_DEVICE", "E_TOO_LARGE", "E_UNSUPPORTED"}
OFF_FILE = Path.home() / ".ps5-mod-env" / "reports-off"   # exists = never offer a report
PRIVACY = ("The report holds no personal details: no IP address, PIN, name, account, file path, game title or raw log. "
           "It becomes a public issue opened from your own GitHub account, so your GitHub user name is visible there.")
QUESTION = "Do you want to publish this report for review? It is only for the development of ps5-mod-env and this skill."
PRIVATE = (
    ("an IP address", r"(?<![\d.])\d{1,3}(?:\.\d{1,3}){3}(?![\d.])"),
    ("an IPv6 or MAC address", r"(?i)\b(?:[0-9a-f]{1,4}:){4,}[0-9a-f]{1,4}\b|\b(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}\b"),
    ("an email address or @name", r"@\w"),
    ("a 6-digit number (PIN?)", r"(?<![\w.])\d{6}(?!\w)"),
    ("a path", r"(?i)\b[a-z]:[\\/]|\\\\\w|(?<!\w)~?/(?:home|users|data|user|mnt|system_data|savedata\w*)\b"),
    ("a game's title id", r"\b(?:CUSA|PPSA)\d{5}\b"),
    ("a link", r"(?i)https?://"),
    ("a key or password", r"(?i)\b(?:api[-_ ]?key|password|token|secret|account ?id|psn)\b"),
)


def private_parts(text):
    return [name for name, rx in PRIVATE if re.search(rx, text)]


def parse_check(text):
    """Only these fields leave the log; details, dates and the game are left out."""
    fw = re.search(r"^firmware\s*:\s*(\d{1,2}\.\d{2}|unknown) \(raw (0x[0-9a-f]{8})\)", text, re.M)
    daemon = re.search(r"^daemon\s*:\s*(\d+\.\d+\.\d+)\S* \((release|tester) build\)", text, re.M)
    if not fw or not daemon:
        return None
    kind = re.search(r"^game\s*:.*\((PS4|PS5) \((?:CUSA|PPSA)\)|^game\s*:.* (PS4|PS5) \((?:CUSA|PPSA)\)", text, re.M)
    checks = []
    for m in re.finditer(r"^\[(PASS|FAIL|SKIP)\s*\] ([^\n]*)$", text, re.M):
        name, _, detail = m.group(2).partition(" : ")
        codes = re.findall(r"\bE_[A-Z_]+\b|\b0x[0-9a-fA-F]{1,8}\b", detail) if m.group(1) == "FAIL" else []
        checks.append((m.group(1), re.sub(r"[^\w .,'()&-]", " ", name)[:80].strip(), codes[:4]))
    return {"fw": fw.group(1), "raw": fw.group(2), "version": daemon.group(1), "flavor": daemon.group(2),
            "game": next((g for g in kind.groups() if g), "") if kind else "", "checks": checks}


def key_of(fw, failed):
    return f"ps5-mod-env-report fw={fw} failed={','.join(sorted(re.sub(r'[^a-z0-9]+', '-', f.lower()).strip('-') for f in failed)) or 'none'}"


def not_ready(reason):
    return {"status": "not_ready", "reason": reason}


def firmware_report(firmware, verified=VERIFIED):
    """Only from the log that the bridge fetched from the console and stored, unchanged since then."""
    try:
        entry = json.loads((HOME / "checks.json").read_text(encoding="utf-8"))[firmware]
        text = (HOME / f"firmware-check-{firmware}.txt").read_bytes().decode("utf-8")
    except (OSError, ValueError, KeyError):
        return not_ready("no check from the console is stored for this firmware: ps5_install_daemon stores it")
    if hashlib.sha256(text.encode("utf-8")).hexdigest() != entry.get("sha256"):
        return not_ready("the stored log was changed after it came from the console")
    p = parse_check(text)
    if not p or not p["checks"] or p["fw"] != firmware:
        return not_ready("this is not a complete firmware check log of this firmware")
    failed = [n for s, n, _ in p["checks"] if s == "FAIL"]
    skipped = [n for s, n, _ in p["checks"] if s == "SKIP"]
    if p["fw"] in verified:
        return {"status": "nothing_new", "reason": "this firmware works on other consoles" + (", so the failure comes from this console's setup" if failed else "")}
    if not failed and (not p["game"] or skipped):
        return not_ready("the game part did not run completely: start a game, wait 30 seconds, call ps5_install_daemon again")
    if failed and entry.get("cause") != "release":
        return not_ready(f"the failure comes from this console ({entry.get('cause')}), not from the release")
    if failed and len(entry.get("runs", [])) < 2:
        return not_ready("failed only once: run the check again to confirm it")
    result = f"{len(failed)} checks failed" if failed else "all checks passed"
    lines = [f"- Firmware: {p['fw']} (raw {p['raw']})", f"- Daemon: {p['version']} ({p['flavor']} build)",
             f"- Game part: {'ran with a ' + p['game'] + ' game' if p['game'] else 'not run'}"]
    lines += [f"- The same checks failed in {len(entry['runs'])} separate runs"] if failed else []
    rows = [f"[{s}] {n}" + (f" ({' '.join(c)})" if c else "") for s, n, c in p["checks"]]
    body = "\n".join(lines) + "\n\nFrom the console's own log:\n\n```text\n" + "\n".join(rows) + "\n```\n"
    return {"status": "ask", "title": f"Firmware report: {p['fw']}, {result}", "body": body, "key": key_of(p["fw"], failed)}


def recorded():
    out = []
    try:
        for line in (HOME / "calls.jsonl").read_text(encoding="utf-8").splitlines():
            out.append(json.loads(line))
    except (OSError, ValueError):
        pass
    return out


def console_facts(calls):
    """Firmware and daemon version as the console itself gave them (GET /health, GET /perf or ps5_snapshot)."""
    fw = version = ""
    for c in calls:
        fields = c.get("fields", {})
        if c.get("ok") and c.get("call") == "ps5_api GET /health":
            version = str(fields.get("data.version", version))
        for k, v in fields.items():
            if c.get("ok") and k.endswith("fw_version") and re.fullmatch(r"0x[0-9a-fA-F]+", str(v)) and int(v, 16):
                n = int(v, 16)
                fw = f"{n >> 24 & 255:x}.{n >> 16 & 255:02x}"
    return fw, version


def bug_report(ids, fields, title, what, steps, expected, newest=""):
    calls = recorded()
    chosen = [c for c in calls if c["id"] in ids]
    if len(chosen) < 2 or len(chosen) != len(set(ids)):
        return not_ready("needs the ids of at least two recorded calls that show the problem: do it again, then see report.py calls")
    if len({(c["call"], c["code"], c["ok"]) for c in chosen}) != 1:
        return not_ready("the recorded calls are not the same call with the same result, so the problem is not confirmed")
    first = chosen[0]
    if first["code"] in NOT_A_BUG:
        return not_ready(f"{first['code']} is an answer about the setup or the arguments, not a bug")
    if first["ok"] and not fields:
        return not_ready("the daemon answered ok: name the --field whose recorded value shows the problem")
    if any(f not in c["fields"] for f in fields for c in chosen):
        return not_ready("that field is not in the recorded answers")
    firmware, daemon = console_facts(calls)
    if not firmware or not daemon:
        return not_ready("firmware or daemon version is not recorded: call ps5_api GET /health and GET /perf, then again")
    if newest and tuple(map(int, re.findall(r"\d+", daemon)[:3])) < tuple(map(int, re.findall(r"\d+", newest)[:3])):
        return not_ready(f"the daemon is {daemon}, the newest release is {newest}: update and see whether it still happens")
    rows = [f"{c['call']} -> ok={str(c['ok']).lower()} code={c['code'] or '-'}" + "".join(f" {f}={json.dumps(c['fields'][f])}" for f in fields) for c in chosen]
    found = private_parts("\n".join([title, what, steps, expected] + rows))
    if found:
        return {"status": "refused", "found": found, "reason": "describe it without these"}
    body = (f"- Firmware: {firmware}\n- Daemon: {daemon}\n\n### Recorded answers of the daemon\n```text\n" + "\n".join(rows) +
            f"\n```\n\n### What happens\n{what}\n\n### Steps\n{steps}\n\n### Expected\n{expected}\n")
    key = "ps5-mod-env-report bug=" + re.sub(r"[^a-z0-9]+", "-", f"{first['call']} {first['code']} {' '.join(sorted(fields))}".lower()).strip("-")
    return {"status": "ask", "title": title, "body": body, "key": key}


def fetch_issues():
    out = []
    for page in range(1, 6):
        url = f"https://api.github.com/repos/{REPO}/issues?state=all&per_page=100&page={page}"
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "ps5-mod-env-report"}), timeout=20) as r:
            part = json.load(r)
        out += [i for i in part if "pull_request" not in i]
        if len(part) < 100:
            break
    return out


def fetch_verified():
    with urllib.request.urlopen(urllib.request.Request(TABLE, headers={"User-Agent": "ps5-mod-env-report"}), timeout=20) as r:
        return set(json.load(r)["verified"])


def fetch_newest():
    url = f"https://api.github.com/repos/{REPO}/releases/latest"
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "ps5-mod-env-report"}), timeout=20) as r:
        return json.load(r)["tag_name"]


def answers():
    try:
        data = json.loads(ANSWERS.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def remember(key, answer):
    data = answers()
    data[key] = answer
    ANSWERS.parent.mkdir(parents=True, exist_ok=True)
    ANSWERS.write_text(json.dumps(data, indent=2), encoding="utf-8")
    return {"remembered": answer}


def words(text):
    return {w for w in re.findall(r"[a-z0-9_./]{4,}", text.lower()) if w not in ("when", "with", "after", "does", "from", "that")}


def setting(kind):
    if kind == "off":
        OFF_FILE.parent.mkdir(parents=True, exist_ok=True)
        OFF_FILE.write_text("ps5-mod-env: do not offer reports. Delete this file or run report.py on to allow them.\n", encoding="utf-8")
    elif kind == "on":
        OFF_FILE.unlink(missing_ok=True)
    return {"offers": "off" if OFF_FILE.exists() else "on"}


def signed_in():
    """The GitHub account gh would publish from, '' when there is none. Shown to the user, never put in the report."""
    try:
        p = subprocess.run(["gh", "api", "user", "--jq", ".login"], capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.SubprocessError):
        return ""
    name = p.stdout.strip()
    return name if p.returncode == 0 and re.fullmatch(r"[A-Za-z0-9_-]{1,64}", name) else ""


def finish(r, issues, out_dir, account=""):
    """Drop what is already reported, then add the exact files and commands for sending."""
    if r["status"] != "ask":
        return r
    if r["key"] in answers():
        return {"status": "known", "reason": f"the user already answered: {answers()[r['key']]}"}
    for i in issues:
        if f"<!-- {r['key']} -->" in (i.get("body") or ""):
            return {"status": "known", "reason": "already reported", "issue": i["html_url"]}
    if "bug=" in r["key"]:
        mine = words(r["title"])
        r["similar"] = [{"title": i["title"], "state": i["state"], "url": i["html_url"]}
                        for i in issues if len(mine & words(i["title"])) >= 2][:5]
    key = r.pop("key")
    r["body"] += ("\nPrepared by an AI agent with the ps5-mod-env skill and published after the user approved it. "
                  f"Holds no address, PIN, account or raw log.\n\n<!-- {key} -->\n")
    path = Path(out_dir) / "ps5-mod-env-report.md"
    path.write_text(r["body"], encoding="utf-8", newline="\n")
    r["tell_the_user"] = PRIVACY
    link = f"https://github.com/{REPO}/issues/new?" + urllib.parse.urlencode({"title": r["title"], "body": r["body"]})
    r["account"] = account
    r["remember"] = {a: [sys.executable, str(Path(__file__).resolve()), "answered", a, "--key", key] for a in ("yes", "no")}
    r["answers"] = ["Yes, publish it", "No", "No, and do not ask again"]
    if account:
        r["ask"] = f"This will be published publicly from the GitHub account @{account}. " + QUESTION
        r["after_yes"] = {"command": ["gh", "issue", "create", "--repo", REPO, "--title", r["title"], "--body-file", str(path)], "or_open": link}
    else:
        r["ask"] = "No GitHub account is connected here, so you would publish it yourself in the browser, from the account signed in there. " + QUESTION
        r["after_yes"] = {"or_open": link}
    return r


def main(argv=None):
    ap = argparse.ArgumentParser(description="Prepare (never send) an issue about ps5-mod-env")
    sub = ap.add_subparsers(dest="kind", required=True)
    f = sub.add_parser("firmware")
    f.add_argument("firmware")
    b = sub.add_parser("bug")
    b.add_argument("--calls", required=True, help="ids from report.py calls, separated by commas")
    b.add_argument("--field", action="append", default=[], help="recorded field that shows the problem")
    for name in ("title", "what", "steps", "expected"):
        b.add_argument("--" + name, required=True)
    for name, text in (("calls", "the last recorded answers"), ("off", "never offer a report"), ("on", "allow the offers"), ("setting", "show the setting")):
        sub.add_parser(name, help=text)
    d = sub.add_parser("answered", help="remember the answer, so the same report is not offered again")
    d.add_argument("answer", choices=("yes", "no"))
    d.add_argument("--key", required=True)
    a = ap.parse_args(argv)
    if a.kind == "calls":
        print(json.dumps(recorded()[-25:]))
        return 0
    if a.kind == "answered":
        print(json.dumps(remember(a.key, a.answer)))
        return 0
    if a.kind in ("off", "on", "setting"):
        print(json.dumps(setting(a.kind)))
        return 0
    if OFF_FILE.exists():
        print(json.dumps({"status": "off", "reason": "the user turned the report offers off"}))
        return 0
    if a.kind == "firmware":
        try:
            verified = fetch_verified()
        except Exception:
            verified = VERIFIED
        r = firmware_report(a.firmware, verified)
    else:
        try:
            newest = fetch_newest()
        except Exception:
            newest = ""   # the issue list below fails too without a network, and then nothing is offered
        r = bug_report([i for i in a.calls.split(",") if i], a.field, a.title, a.what, a.steps, a.expected, newest)
    if r["status"] == "ask":
        try:
            issues = fetch_issues()
        except Exception as e:
            r = {"status": "not_ready", "reason": f"could not check the existing issues ({type(e).__name__}); do not ask now"}
        else:
            r = finish(r, issues, tempfile.mkdtemp(prefix="ps5-report-"), signed_in())
    print(json.dumps(r, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
