#!/usr/bin/env python3
"""Console test for atomic FTP uploads. Run on a console on 2026-12-22 (ALL PASS) after the FTP thread-stack fix; needs the console and the owner's OK.

Writes only under /data/ps5_mod_env/_ftp_test/ . Uses ALLO and keeps the control connection open to read
the final reply, as a real client does.

    python host/tests/ftp_integrity_live.py --host <PS5_IP> --pin <PIN> --yes
"""
import argparse
import ftplib
import io
import socket
import struct
import sys

DIR = "/data/ps5_mod_env/_ftp_test"


def connect(host, pin):
    ftp = ftplib.FTP()
    ftp.connect(host, 1337, timeout=20)
    ftp.login("user", pin)
    return ftp


def upload(ftp, name, data, allo=True, drop_after=None, reset=False):
    """Returns the final reply line. drop_after = bytes to send before closing the data connection."""
    if allo:
        ftp.voidcmd(f"ALLO {len(data)}")
    conn = ftp.transfercmd(f"STOR {name}")
    payload = data if drop_after is None else data[:drop_after]
    conn.sendall(payload)
    if reset:
        conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    conn.close()
    try:
        return ftp.getresp()
    except ftplib.error_perm as e:
        return str(e)
    except ftplib.error_temp as e:
        return str(e)


def download(ftp, name):
    buf = io.BytesIO()
    ftp.retrbinary(f"RETR {name}", buf.write)
    return buf.getvalue()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--pin", required=True)
    ap.add_argument("--size-mb", type=float, default=8.0)
    ap.add_argument("--yes", action="store_true", help="confirm that the console may be touched")
    a = ap.parse_args()
    if not a.yes:
        print("refusing to run without --yes")
        return 2
    n = int(a.size_mb * 1024 * 1024)
    new = bytes((i * 7) & 0xFF for i in range(n))
    old = b"OLD-CONTENT"
    results = []

    def check(name, cond, detail=""):
        results.append(cond)
        print(("PASS " if cond else "FAIL ") + name + (f"  [{detail}]" if detail else ""))

    ftp = connect(a.host, a.pin)
    try:
        ftp.mkd(DIR)
    except ftplib.error_perm:
        pass
    ftp.cwd(DIR)

    ftp.storbinary("STOR good.bin", io.BytesIO(old))
    r = upload(ftp, "good.bin", new)
    check("complete upload with ALLO -> 226 and full content", r.startswith("226") and download(ftp, "good.bin") == new, r)

    for label, kw in (("reset mid-upload (ALLO)", dict(drop_after=n // 2, reset=True)),
                      ("early clean close (ALLO)", dict(drop_after=n // 2))):
        ftp.storbinary("STOR keep.bin", io.BytesIO(old))
        r = upload(ftp, "keep.bin", new, **kw)
        try:
            ftp.voidcmd("NOOP")
        except Exception:
            ftp = connect(a.host, a.pin)
            ftp.cwd(DIR)
        check(f"{label}: reply is not 2xx", not r.startswith("2"), r)
        check(f"{label}: old file intact", download(ftp, "keep.bin") == old)

    names = ftp.nlst()
    check("no .part files left", not any(".part." in x for x in names), ",".join(names))

    # Documented limit: without ALLO a clean early close looks like a finished upload.
    ftp.storbinary("STOR limit.bin", io.BytesIO(old))
    r = upload(ftp, "limit.bin", new, allo=False, drop_after=n // 2)
    print("INFO without ALLO + clean early close ->", r, "(expected 226: documented limit)")

    for x in ftp.nlst():
        try:
            ftp.delete(x)
        except ftplib.all_errors:
            pass
    ftp.quit()
    print("ALL PASS" if all(results) else "SOME FAILED")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
