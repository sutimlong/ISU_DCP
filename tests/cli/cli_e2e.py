#!/usr/bin/env python3
"""End-to-end test of the dcpmaker command line.

Makes 10 s of synthetic 1920x1080 24 fps video with 5.1 sound (ffmpeg lavfi),
a Traditional Chinese SRT, then runs

  dcpmaker new / add / encode / package / verify / cert show|backup|restore

and checks that the built-in verifier reports no error and no warning. The
DCP is left in <out>/dcp for ClairMeta and DCP-o-matic.

Usage: python3 -I tests/cli/cli_e2e.py <dcpmaker> <out-dir> <font-dir>
"""
import json
import os
import shutil
import subprocess
import sys

SECONDS = 10

# Reel 1 (5 s) has no cue, so it gets the RP 428-22 empty document at 4 s.
# zh-Hant: ClairMeta 1.6.3 cannot look up tags with subtags (internal error).
SRT = """1
00:00:06,000 --> 00:00:06,900
你好世界

2
00:00:08,000 --> 00:00:09,500
字幕測試，中文。
"""


def run(*args, env=None, expect=0):
    print("$", " ".join(str(a) for a in args), flush=True)
    p = subprocess.run([str(a) for a in args], env=env, capture_output=True, text=True)
    sys.stdout.write(p.stdout)
    sys.stderr.write(p.stderr)
    if p.returncode != expect:
        sys.exit(f"exit status {p.returncode}, expected {expect}")
    return p


def check_against_schema(project):
    """The project file uses only keys and values that docs/project.schema.json allows
    (a small structural check: no jsonschema module is needed)."""
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "..", "..", "docs", "project.schema.json"), encoding="utf-8") as f:
        schema = json.load(f)
    with open(project, encoding="utf-8") as f:
        p = json.load(f)
    props = schema["properties"]
    for key in schema["required"]:
        assert key in p, f"project file lacks {key}"
    for key, value in p.items():
        assert key in props, f"project key {key} is not in the schema"
        spec = props[key]
        if "enum" in spec:
            assert value in spec["enum"], f"{key}: {value!r} not in {spec['enum']}"
        if "const" in spec:
            assert value == spec["const"], f"{key}: {value!r} != {spec['const']!r}"
    for key in p.get("isdcf", {}):
        assert key in props["isdcf"]["properties"], f"isdcf.{key} is not in the schema"
    for item, name in ((x, "audio") for x in p.get("audio", [])):
        assert set(item) <= set(props[name]["items"]["properties"]), item
    for item in p.get("subtitles", []):
        assert set(item) <= set(props["subtitles"]["items"]["properties"]), item
    for label in p.get("markers", {}):
        assert label in props["markers"]["propertyNames"]["enum"], label


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    dcpmaker, out, fonts = (os.path.abspath(a) for a in sys.argv[1:])
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        sys.exit("ffmpeg not found on PATH")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    media = os.path.join(out, "media.mkv")
    run(ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
        "-f", "lavfi", "-i", f"testsrc2=size=1920x1080:rate=24:duration={SECONDS}",
        "-f", "lavfi", "-i",
        "aevalsrc=0.1*sin(2*PI*440*t)|0.1*sin(2*PI*550*t)|0.1*sin(2*PI*660*t)|"
        f"0.1*sin(2*PI*60*t)|0.05*sin(2*PI*880*t)|0.05*sin(2*PI*990*t):c=5.1:s=48000:d={SECONDS}",
        "-c:v", "ffv1", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s24le", media)
    with open(os.path.join(out, "zh.srt"), "w", encoding="utf-8") as f:
        f.write(SRT)

    env = dict(os.environ)
    env["DCPMAKER_KEYSTORE"] = os.path.join(out, "keystore")
    env["DCPMAKER_KEY_PASSPHRASE"] = "cli test passphrase"
    project = os.path.join(out, "film.json")
    run(dcpmaker, "new", project, "--title", "CLI Test Film", "--isdcf-title", "CLITEST", "--container", "2k-flat",
        "--sound-language", "en", "--studio", "ISU", "--facility", "ISU", "--territory", "TW", "--reel-seconds", "5",
        env=env)
    run(dcpmaker, "new", project, "--title", "x", env=env, expect=1)  # never overwrites without --force
    run(dcpmaker, "add", project, "video", media, env=env)
    run(dcpmaker, "add", project, "audio", media, env=env)
    run(dcpmaker, "add", project, "subtitle", os.path.join(out, "zh.srt"), "--language", "zh-Hant",
        "--font", os.path.join(fonts, "dcp_test_cjk.ttf"), env=env)
    run(dcpmaker, "add", project, "marker", "FFEC", "200", env=env)
    run(dcpmaker, "add", project, "marker", "FFMC", "220", env=env)
    run(dcpmaker, "add", project, "bogus", "x", env=env, expect=2)
    run(dcpmaker, "add", project, "marker", "FFXX", "10", env=env, expect=2)  # not in ST 429-7 Table 4
    check_against_schema(project)

    with open(project, encoding="utf-8") as f:
        p = json.load(f)
    p["output"] = "dcp"
    with open(project, "w", encoding="utf-8") as f:
        json.dump(p, f, indent=2)

    m = json.loads(run(dcpmaker, "probe", media, env=env).stdout)
    assert m["kind"] == "media" and m["video"]["width"] == 1920 and m["video"]["frame_rate"] == [24, 1], m
    assert m["video"]["frame_count"] == SECONDS * 24 and m["audio"]["channels"] == 6, m
    s = json.loads(run(dcpmaker, "probe", os.path.join(out, "zh.srt"), "--font",
                       os.path.join(fonts, "dcp_test_cjk.ttf"), env=env).stdout)["subtitle"]
    assert s["cues"] == 2 and s["first_ms"] == 6000 and s["last_ms"] == 9500 and s["font"]["missing_count"] == 0, s
    f = json.loads(run(dcpmaker, "probe", os.path.join(fonts, "dcp_test_cjk.ttf"), env=env).stdout)
    assert f["kind"] == "font" and f["font"]["glyphs"] > 0, f
    run(dcpmaker, "probe", os.path.join(out, "nothing.mov"), env=env, expect=1)

    enc = run(dcpmaker, "encode", project, "--progress", env=env).stdout.splitlines()
    steps = [l.split() for l in enc if l.startswith("progress ")]
    assert ["progress", "picture", "0", str(SECONDS * 24)] in steps, steps[:3]
    assert ["progress", "picture", str(SECONDS * 24), str(SECONDS * 24)] in steps, steps[-4:]
    assert ["progress", "sound", "1", "1"] in steps and ["progress", "subtitles", "1", "1"] in steps, steps
    run(dcpmaker, "encode", project, env=env, expect=1)  # output folder not empty
    run(dcpmaker, "package", project, env=env)
    run(dcpmaker, "package", project, env=env)  # packaging again replaces the documents
    dcp = os.path.join(out, "dcp")
    cpls = [n for n in os.listdir(dcp) if n.startswith("CPL_")]
    if len(cpls) != 1:
        sys.exit(f"expected one CPL after packaging twice, found {cpls}")

    report = os.path.join(out, "report.json")
    run(dcpmaker, "verify", dcp, "--json", report, "--html", os.path.join(out, "report.html"), "--quiet", env=env)
    with open(report, encoding="utf-8") as f:
        r = json.load(f)
    bad = [x for x in r["findings"] if x["level"] != "info"]
    if r["summary"]["errors"] or bad:
        sys.exit("verifier findings:\n" + "\n".join(f"  {x['level']} {x['rule']}: {x['message']} [{x['location']}]" for x in bad))
    cpl = r["cpls"][0]
    assert cpl["reels"] == 2 and cpl["duration"] == SECONDS * 24, cpl
    assert cpl["signed"] and cpl["width"] == 1998 and cpl["height"] == 1080, cpl
    assert cpl["content_title"].startswith("CLITEST_FTR-1_F_EN-ZH_TW_51_2K_"), cpl["content_title"]

    run(dcpmaker, "cert", "show", env=env)
    backup = os.path.join(out, "keystore-backup")
    run(dcpmaker, "cert", "backup", backup, env=env)
    wrong = dict(env, DCPMAKER_KEY_PASSPHRASE="wrong")
    run(dcpmaker, "cert", "restore", backup, "--keystore", os.path.join(out, "ks-bad"), env=wrong, expect=1)
    run(dcpmaker, "cert", "restore", backup, "--keystore", os.path.join(out, "ks-restored"), env=env)
    run(dcpmaker, "verify", os.path.join(out, "missing"), env=env, expect=1)
    print("cli e2e: OK")


if __name__ == "__main__":
    main()
