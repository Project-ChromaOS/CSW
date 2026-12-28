#!/usr/bin/env python3
"""Asks the makers' servers whether they still have the programs the app offers ("Get programs"), and compares their SHA-256.

They are read from Programs.java and SevenZip.java, so there is one list only. What has no SHA-256 there, because it is always the
newest, only has to be there, in about the size the app names.
"""
import hashlib
import pathlib
import re
import sys
import time
import urllib.request

APP = pathlib.Path(__file__).resolve().parent.parent / "app/src/com/pocketnt/app"


def programs():
    seven = dict(re.findall(r'String (\w+) = "([^"]+)"', (APP / "SevenZip.java").read_text(encoding="utf-8")))
    text = (APP / "Programs.java").read_text(encoding="utf-8")
    found = re.findall(r'new Program\("\w+", "([^"]+)",[^;]*?(\d+), \d+, (null|"\w+"|SevenZip\.SHA256), ("[^"]+"|SevenZip\.ADDRESS)\)', text)
    if not found or len(found) != text.count("new Program("):
        sys.exit("Programs.java is not as this script expects it")
    value = {"null": None, "SevenZip.SHA256": seven["SHA256"], "SevenZip.ADDRESS": seven["ADDRESS"]}
    return [(name, int(mb), value.get(sha, sha.strip('"')), value.get(url, url.strip('"'))) for name, mb, sha, url in found]


def wrong(mb, sha256, url):
    """What is wrong with it, None if nothing is."""
    request = urllib.request.Request(url, method="GET" if sha256 else "HEAD", headers={"User-Agent": "PocketNT"})
    for turn in range(3):
        time.sleep(turn * 5)
        try:
            with urllib.request.urlopen(request, timeout=60) as answer:
                if not sha256:
                    got = int(answer.headers.get("Content-Length", 0)) >> 20
                    return None if mb / 2 < got < mb * 2 else f"{got} MB instead of about {mb}"
                got = hashlib.file_digest(answer, "sha256").hexdigest()
                return None if got == sha256 else f"SHA-256 is {got}"
        except OSError as e:  # HTTPError is one
            problem = str(e)
    return problem


bad = 0
for name, mb, sha256, url in programs():
    problem = wrong(mb, sha256, url)
    print(f"{name}: {problem or 'ok'}  {url}")
    bad += problem is not None
sys.exit(1 if bad else 0)
