#!/usr/bin/env python3
"""Download the XML schemas used for validation into schemas/ (not committed).

SMPTE schemas are published by SMPTE; they are not redistributed in this
repository. Each file is pinned to a fixed commit of a mirror and checked
against a SHA-256, so a changed or tampered file is refused.

  DCDMSubtitle-2010.xsd  ST 428-7 namespace .../428-7/2010/DCST, the version
                         corrected for publication with ST 428-7:2014
                         (comment inside the file). Mirror: ClairMeta (BSD-3).

Usage: python3 -I tools/fetch_schemas.py [output-dir]   (default: schemas/)
"""
import hashlib
import os
import shutil
import subprocess
import sys
import urllib.error
import urllib.request

CLAIRMETA = "https://raw.githubusercontent.com/Ymagis/ClairMeta/b3b66a024174976ffbde4b6dfff2b599e84e4757/clairmeta/xsd/"

SCHEMAS = {
    "DCDMSubtitle-2010.xsd": (CLAIRMETA + "DCDMSubtitle-2010.xsd",
                              "780ce77d291b752b1109a3e9c5b04413879ac54bfdfbbc49f102c4757064af9d"),
}


def download(url):
    try:
        with urllib.request.urlopen(url, timeout=60) as r:
            return r.read()
    except urllib.error.URLError as e:
        # python.org builds on macOS ship without CA certificates; curl uses
        # the system store. The SHA-256 check below still applies.
        curl = shutil.which("curl")
        if not curl:
            raise
        print(f"urllib failed ({e.reason}); retrying with curl", file=sys.stderr)
        return subprocess.run([curl, "-sfL", "--max-time", "60", url], check=True, capture_output=True).stdout


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "schemas")
    os.makedirs(out, exist_ok=True)
    for name, (url, sha) in SCHEMAS.items():
        path = os.path.join(out, name)
        if os.path.exists(path) and hashlib.sha256(open(path, "rb").read()).hexdigest() == sha:
            print("ok      ", name)
            continue
        data = download(url)
        got = hashlib.sha256(data).hexdigest()
        if got != sha:
            sys.exit(f"fetch_schemas: {name}: SHA-256 {got} does not match the pinned {sha}")
        with open(path, "wb") as f:
            f.write(data)
        print("fetched ", name)


if __name__ == "__main__":
    main()
