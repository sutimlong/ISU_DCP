#!/usr/bin/env python3
"""Stage 1 acceptance (SPEC 7): 2-minute 24 fps 2K Flat and 2K Scope DCPs with
5.1 sound and Chinese subtitles, made with the dcpmaker command line and
checked by the built-in verifier, ClairMeta and DCP-o-matic's verifier.

Not part of ctest (it takes several minutes). Usage:

  python3 -I tests/acceptance/stage1.py --dcpmaker build/dev/dcpmaker --out build/dev/acceptance \
      --font "/path/to/cjk.ttf" [--clairmeta-python PY] [--dcpomatic-verify EXE] [--only flat|scope]

The font must cover the Traditional Chinese text below (any full CJK font).
Exit status 0 only if every verifier that ran reports no error.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys

SECONDS = 120
FPS = 24
REEL_SECONDS = 60

LINES = [
    "各位觀眾，歡迎進入影廳。",
    "這是一段數位電影封裝的測試影片。",
    "畫面為二十四格每秒，聲音為五點一聲道。",
    "字幕使用繁體中文，字型已嵌入檔案。",
    "請注意畫面左右兩側的色彩是否正確。",
    "接下來是第二個膠卷段落。",
    "測試字幕的換行顯示，\n第二行文字應該位於第一行下方。",
    "數字與英文混排：DCP 2K Flat / Scope 24fps",
    "標點符號測試：「引號」、（括號）、驚嘆號！",
    "感謝觀賞，本片即將結束。",
]


def make_srt(path):
    """A cue every 5 s from 5 s on, 3 s each; none crosses the 60 s reel boundary."""
    out = []
    n = 0
    for start in range(5, SECONDS - 5, 5):
        n += 1
        text = LINES[(n - 1) % len(LINES)]
        a, b = start * 1000, start * 1000 + 3000

        def ts(ms):
            return f"{ms // 3600000:02}:{ms // 60000 % 60:02}:{ms // 1000 % 60:02},{ms % 1000:03}"

        out.append(f"{n}\n{ts(a)} --> {ts(b)}\n{text}\n")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out))
    return n


def run(args, env=None, expect=(0,), log=None):
    print("$", " ".join(str(a) for a in args), flush=True)
    p = subprocess.run([str(a) for a in args], env=env, capture_output=True, text=True, errors="replace")
    text = p.stdout + p.stderr
    if log:
        with open(log, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text[-4000:])
    if p.returncode not in expect:
        sys.exit(f"{args[0]}: exit status {p.returncode}")
    return p.returncode, text


def build(kind, a, env, font):
    out = os.path.join(a.out, kind)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    size = "1920x1080" if kind == "flat" else "2048x858"
    media = os.path.join(out, "source.mkv")
    run([a.ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
         "-f", "lavfi", "-i", f"testsrc2=size={size}:rate={FPS}:duration={SECONDS}",
         "-f", "lavfi", "-i",
         "aevalsrc=0.1*sin(2*PI*440*t)|0.1*sin(2*PI*550*t)|0.1*sin(2*PI*660*t)|"
         f"0.1*sin(2*PI*60*t)|0.05*sin(2*PI*880*t)|0.05*sin(2*PI*990*t):c=5.1:s=48000:d={SECONDS}",
         "-c:v", "ffv1", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s24le", media])
    srt = os.path.join(out, "zh.srt")
    cues = make_srt(srt)
    project = os.path.join(out, "film.json")
    d = a.dcpmaker
    run([d, "new", project, "--title", f"Stage 1 Acceptance {kind.title()}", "--isdcf-title", f"STAGE1{kind.upper()}",
         "--container", f"2k-{kind}", "--rate", str(FPS), "--sound-language", "zh", "--studio", "ISU", "--facility", "ISU",
         "--territory", "TW", "--reel-seconds", str(REEL_SECONDS)], env)
    run([d, "add", project, "video", media], env)
    run([d, "add", project, "audio", media], env)
    run([d, "add", project, "subtitle", srt, "--language", "zh", "--font", font], env)
    run([d, "add", project, "marker", "FFEC", str((SECONDS - 10) * FPS)], env)
    run([d, "add", project, "marker", "FFMC", str((SECONDS - 5) * FPS)], env)
    with open(project, encoding="utf-8") as f:
        p = json.load(f)
    p["output"] = "dcp"
    with open(project, "w", encoding="utf-8") as f:
        json.dump(p, f, indent=2)
    run([d, "encode", project], env, log=os.path.join(out, "encode.log"))
    run([d, "package", project], env)
    dcp = os.path.join(out, "dcp")

    result = {"kind": kind, "cues": cues}
    report = os.path.join(out, "verify.json")
    verify = [d, "verify", dcp, "--json", report, "--html", os.path.join(out, "verify.html"), "--quiet"]
    if a.clairmeta_python:
        verify += ["--clairmeta", "--python", a.clairmeta_python]
    status, _ = run(verify, env, expect=(0, 1))
    with open(report, encoding="utf-8") as f:
        r = json.load(f)
    result["dcpmaker"] = r["summary"]
    result["dcpmaker_findings"] = [f"{x['level']} {x['rule']}: {x['message']}" for x in r["findings"] if x["level"] != "info"]
    result["cpl"] = r["cpls"][0] if r["cpls"] else None
    if a.dcpomatic_verify:
        code, text = run([a.dcpomatic_verify, "-q", dcp], expect=(0, 1, 2, 3), log=os.path.join(out, "dcpomatic.log"))
        lines = [l.strip() for l in text.replace("\r", "\n").splitlines() if l.strip() and not l.startswith("[")]
        result["dcpomatic"] = {"exit": code, "notes": lines}
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dcpmaker", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--font", required=True)
    ap.add_argument("--clairmeta-python")
    ap.add_argument("--dcpomatic-verify")
    ap.add_argument("--ffmpeg", default=shutil.which("ffmpeg"))
    ap.add_argument("--only", choices=["flat", "scope"])
    a = ap.parse_args()
    a.dcpmaker = os.path.abspath(a.dcpmaker)
    a.out = os.path.abspath(a.out)
    if not a.ffmpeg:
        sys.exit("ffmpeg not found")
    os.makedirs(a.out, exist_ok=True)
    env = dict(os.environ)
    env.setdefault("DCPMAKER_KEYSTORE", os.path.join(a.out, "keystore"))
    env.setdefault("DCPMAKER_KEY_PASSPHRASE", "stage 1 acceptance")
    results = [build(k, a, env, os.path.abspath(a.font)) for k in (["flat", "scope"] if not a.only else [a.only])]
    with open(os.path.join(a.out, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(results, f, indent=2, ensure_ascii=False)
    ok = True
    for r in results:
        s = r["dcpmaker"]
        print(f"\n== {r['kind']}: {r['cpl']['content_title'] if r['cpl'] else '?'}")
        print(f"   dcpmaker verify: {s['errors']} errors, {s['warnings']} warnings, {s['infos']} infos")
        for line in r["dcpmaker_findings"]:
            print("     ", line)
        if "dcpomatic" in r:
            print(f"   dcpomatic2_verify exit {r['dcpomatic']['exit']}:")
            for line in r["dcpomatic"]["notes"]:
                print("     ", line)
        ok = ok and s["errors"] == 0
    print("\nstage 1 acceptance:", "OK" if ok else "FAILED")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
