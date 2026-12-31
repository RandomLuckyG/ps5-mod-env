#!/usr/bin/env python3
"""Prepare a GitHub issue about ps5-mod-env itself. This script never sends anything (stdlib only).

    python report.py firmware <firmware_check.txt> [--kstuff NAME] [--model CFI-1215A]
    python report.py bug --firmware 13.60 --daemon 1.3.1 --title "..." --what "..." --steps "..." --expected "..."
    python report.py off | on | setting        (stop or allow the offers on this PC, for every agent)

A firmware report is rebuilt from a fixed list of fields, so nothing else of the log can get in. Free text is refused
when it looks like it holds an address, a PIN, an account or a path. Prints JSON: status "ask" (show title and body to
the user and ask), "off" / "known" / "nothing_new" / "not_ready" (do not ask), or "refused" (rewrite the text).
"""

import argparse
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
ANSWERS = Path.home() / ".ps5-mod-env" / "report-answers.json"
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


def firmware_report(text, kstuff="", model="", verified=VERIFIED):
    p = parse_check(text)
    if not p or not p["checks"]:
        return {"status": "not_ready", "reason": "this is not a firmware check log"}
    failed = [n for s, n, _ in p["checks"] if s == "FAIL"]
    skipped = [n for s, n, _ in p["checks"] if s == "SKIP"]
    if not failed and (not p["game"] or skipped):
        return {"status": "not_ready", "reason": "the game part did not run completely: start a game, wait 30 seconds, read the log again"}
    if not failed and p["fw"] in verified:
        return {"status": "nothing_new", "reason": "this firmware is already verified and nothing failed"}
    for extra in (kstuff, model):
        if private_parts(extra):
            return {"status": "refused", "found": private_parts(extra)}
    result = f"{len(failed)} checks failed" if failed else "all checks passed"
    lines = [f"- Firmware: {p['fw']} (raw {p['raw']})", f"- Daemon: {p['version']} ({p['flavor']} build)",
             f"- Game part: {'ran with a ' + p['game'] + ' game' if p['game'] else 'not run'}"]
    lines += [f"- kstuff: {kstuff}"] if kstuff else []
    lines += [f"- Console model: {model}"] if model else []
    rows = [f"[{s}] {n}" + (f" ({' '.join(c)})" if c else "") for s, n, c in p["checks"]]
    key = key_of(p["fw"], failed)
    body = "\n".join(lines) + "\n\n```text\n" + "\n".join(rows) + "\n```\n"
    return {"status": "ask", "title": f"Firmware report: {p['fw']}, {result}", "body": body, "key": key}


def bug_report(firmware, daemon, title, what, steps, expected):
    found = private_parts("\n".join((firmware, daemon, title, what, steps, expected)))
    if found:
        return {"status": "refused", "found": found, "reason": "describe it without these"}
    body = (f"- Firmware: {firmware}\n- Daemon: {daemon}\n\n### What happens\n{what}\n\n### Steps\n{steps}\n\n### Expected\n{expected}\n")
    key = "ps5-mod-env-report bug=" + re.sub(r"[^a-z0-9]+", "-", title.lower()).strip("-")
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
    f.add_argument("log", type=Path)
    f.add_argument("--kstuff", default="")
    f.add_argument("--model", default="")
    b = sub.add_parser("bug")
    for name in ("firmware", "daemon", "title", "what", "steps", "expected"):
        b.add_argument("--" + name, required=True)
    for name, text in (("off", "never offer a report"), ("on", "allow the offers"), ("setting", "show the setting")):
        sub.add_parser(name, help=text)
    d = sub.add_parser("answered", help="remember the answer, so the same report is not offered again")
    d.add_argument("answer", choices=("yes", "no"))
    d.add_argument("--key", required=True)
    a = ap.parse_args(argv)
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
        r = firmware_report(a.log.read_text(encoding="utf-8", errors="replace"), a.kstuff, a.model, verified)
    else:
        r = bug_report(a.firmware, a.daemon, a.title, a.what, a.steps, a.expected)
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
