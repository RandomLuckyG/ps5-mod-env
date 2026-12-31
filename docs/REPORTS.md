# Reports: nothing is sent without your yes

When the skill finds a **new bug in this project** or a **new firmware result**, on any firmware, it can prepare a GitHub issue. It first checks that nobody reported it, shows you the exact text and asks: *"Do you want to publish this report for review?"* Without a yes no report is sent.

- **Only from evidence:** firmware, version and result are taken from the console's own log and from answers the daemon really gave, not from what somebody says. A failure has to happen twice. A missing kstuff, a used port, a wrong PIN, an old daemon or a failure on a firmware that works for others is not reported.
- **In the report:** firmware, daemon version, the checks and their error codes, or the recorded answers and a description of the bug.
- **Not in the report:** IP address, PIN, names, accounts, file paths, game titles, raw logs.
- **Passed on a firmware that is not in the table yet?** Your console gets the normal build whether you publish the result or not. If you do, the firmware can be added to the table and nobody else has to check it.
- An issue is public and opened from your own GitHub account, so your GitHub user name is visible there. The question names the connected account; with none connected you get a link and publish it yourself.
- **Turn the offers off:** answer "No, and do not ask again", tell the agent, or run `python .claude/skills/ps5-mod-env/scripts/report.py off` (`on` brings them back). It counts for every agent on that PC.

It is only for the development of this project and its skill. The code is one short file: [`report.py`](../.claude/skills/ps5-mod-env/scripts/report.py).

What is stored and where: [PRIVACY.md](../PRIVACY.md).
