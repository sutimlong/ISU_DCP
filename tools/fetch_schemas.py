#!/usr/bin/env python3
"""Download the XML schemas used for validation into schemas/ (not committed).

SMPTE schemas are published by SMPTE; they are not redistributed in this
repository. Each file is pinned to a fixed commit of a mirror and checked
against a SHA-256, so a changed or tampered file is refused.

  DCDMSubtitle-2010.xsd  ST 428-7 namespace .../428-7/2010/DCST, the version
                         corrected for publication with ST 428-7:2014
                         (comment inside the file). Mirror: ClairMeta (BSD-3).
  SMPTE-429-7-2006-CPL.xsd, SMPTE-429-8-2006-PKL.xsd, SMPTE-429-9-2007-AM.xsd
                         CPL, PKL and ASSETMAP. Mirror: ClairMeta.
  xmldsig-core-schema.xsd, xml.xsd
                         W3C schemas the CPL/PKL schemas import (by http URL;
                         the validator maps those URLs to these local copies
                         and never goes to the network). Mirror: ClairMeta.
  st0429-16a-2014.xsd    ST 429-16:2014 CPL-Metadata, from SMPTE's own
                         publication zip (schemas BSD-3 per its readme).
  cpl-validation.xsd     Written here, not downloaded: imports the CPL and
                         ST 429-16 schemas into one set, so a CPL's
                         CompositionMetadataAsset is validated instead of
                         being skipped by the CPL's lax wildcard.

Usage: python3 -I tools/fetch_schemas.py [output-dir]   (default: schemas/)
"""
import hashlib
import io
import os
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
import zipfile

CLAIRMETA = "https://raw.githubusercontent.com/Ymagis/ClairMeta/b3b66a024174976ffbde4b6dfff2b599e84e4757/clairmeta/xsd/"

SCHEMAS = {
    "DCDMSubtitle-2010.xsd": (CLAIRMETA + "DCDMSubtitle-2010.xsd",
                              "780ce77d291b752b1109a3e9c5b04413879ac54bfdfbbc49f102c4757064af9d"),
    "SMPTE-429-7-2006-CPL.xsd": (CLAIRMETA + "SMPTE-429-7-2006-CPL.xsd",
                                 "4745b41c71fdfe2f1545874b99dcde0c4def48620adaa3c9aa4681f4d7009f1b"),
    "SMPTE-429-8-2006-PKL.xsd": (CLAIRMETA + "SMPTE-429-8-2006-PKL.xsd",
                                 "6c57a8b858fd110b040899e92b0448bfc1bd0c8808040cc5a9aecafc4e0afc82"),
    "SMPTE-429-9-2007-AM.xsd": (CLAIRMETA + "SMPTE-429-9-2007-AM.xsd",
                                "f5993e09099f13c02779a6e68c5748a54157c6b01bc3500b605ce9517e17321e"),
    "xmldsig-core-schema.xsd": (CLAIRMETA + "xmldsig-core-schema.xsd",
                                "ce851b2d0bf4a7c4dfdb4c97aa61b2fad18668b108fc1378415c9d5d74d9787f"),
    "xml.xsd": (CLAIRMETA + "xml.xsd",
                "0ed94db44402526e7a683424d0bd4b65e5bc50e65d9b9a762b11b30bae06d0c8"),
}

# ST 429-16:2014: publication zip -> inner zip -> XSD, each level pinned.
SMPTE_429_16 = {
    "url": "https://pub.smpte.org/doc/st429-16/20140815-pub/st429-16-20140815-pub.zip",
    "sha256": "dc68b7e7aeaee3c6d2bed744ccdd01cf43d8c917e6713843087320d3b4876730",
    "inner": "st0429-16-2014.zip",
    "inner_sha256": "043a9e963636be6d1c59ccd54aab2a9344c9be00ac7d2fefd79c8b1dc8479d80",
    "xsd": "st0429-16a-2014.xsd",
    "xsd_sha256": "dfa9dd4a2cbc847abccb4d651303a7627d5653ce2010c9cd6e2e41940983d010",
}

CPL_DRIVER = """<?xml version="1.0" encoding="UTF-8"?>
<!-- Written by tools/fetch_schemas.py. Loads ST 429-7 (CPL) and ST 429-16:2014
     (CPL-Metadata) into one schema set so that a CompositionMetadataAsset in a
     CPL AssetList is validated, not skipped by processContents="lax". -->
<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
  <xs:import namespace="http://www.smpte-ra.org/schemas/429-7/2006/CPL" schemaLocation="SMPTE-429-7-2006-CPL.xsd"/>
  <xs:import namespace="http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata" schemaLocation="st0429-16a-2014.xsd"/>
</xs:schema>
"""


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


def checked(name, data, sha):
    got = hashlib.sha256(data).hexdigest()
    if got != sha:
        sys.exit(f"fetch_schemas: {name}: SHA-256 {got} does not match the pinned {sha}")
    return data


def fetch_429_16(out):
    s = SMPTE_429_16
    path = os.path.join(out, s["xsd"])
    if os.path.exists(path) and hashlib.sha256(open(path, "rb").read()).hexdigest() == s["xsd_sha256"]:
        print("ok      ", s["xsd"])
        return
    outer = checked("ST 429-16 publication zip", download(s["url"]), s["sha256"])
    with zipfile.ZipFile(io.BytesIO(outer)) as z:
        inner = checked(s["inner"], z.read(s["inner"]), s["inner_sha256"])
    with zipfile.ZipFile(io.BytesIO(inner)) as z:
        xsd = checked(s["xsd"], z.read(s["xsd"]), s["xsd_sha256"])
    with open(path, "wb") as f:
        f.write(xsd)
    print("fetched ", s["xsd"])


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "schemas")
    os.makedirs(out, exist_ok=True)
    for name, (url, sha) in SCHEMAS.items():
        path = os.path.join(out, name)
        if os.path.exists(path) and hashlib.sha256(open(path, "rb").read()).hexdigest() == sha:
            print("ok      ", name)
            continue
        data = checked(name, download(url), sha)
        with open(path, "wb") as f:
            f.write(data)
        print("fetched ", name)
    fetch_429_16(out)
    with open(os.path.join(out, "cpl-validation.xsd"), "w", encoding="utf-8") as f:
        f.write(CPL_DRIVER)
    print("wrote   ", "cpl-validation.xsd")


if __name__ == "__main__":
    main()
