#!/usr/bin/env python3
"""Check a DCP with ClairMeta (BSD-3; run it from a venv: pip install clairmeta==1.6.3).

Uses ClairMeta's own default profile, with only these checks bypassed:

  check_subtitle_cpl_st_timing, check_subtitle_cpl_position
      ClairMeta 1.6.3 reads the Subtitle SpotNumber attribute unconditionally
      and fails with an internal error (KeyError) on an RP 428-22 empty
      document, where TimeIn and TimeOut must be the only attributes of
      <Subtitle> (RP 428-22:2025 section 5.5). Our own validator covers what
      these two checks would (subtitle timing and position).

asdcp-info must be on PATH (build/<preset>/_deps/asdcplib-install/bin).
Exit status 0 when ClairMeta reports no error.

Usage: python -I tools/clairmeta_check.py <dcp-folder>
"""
import sys

from clairmeta import DCP
from clairmeta.profile import get_default_profile

BYPASS = ["check_subtitle_cpl_st_timing", "check_subtitle_cpl_position"]


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    profile = get_default_profile()
    profile["bypass"] = BYPASS
    status, _ = DCP(sys.argv[1]).check(profile=profile)  # ClairMeta logs the report itself
    sys.exit(0 if status else 1)


if __name__ == "__main__":
    main()
