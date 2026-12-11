"""Hosted finite actual H264/AAC EOS comparator.
Stock or isolated upstream splitmux source only; no private AAC patch or product approval.
"""
import argparse
from fractions import Fraction
import json
import os
from pathlib import Path
import re
import subprocess
import sys

def run(args, cwd=None, timeout=60):
    p = subprocess.run(args, cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, timeout=timeout)
    if p.returncode:
        raise ValueError("process_failed:" + Path(args[0]).name)
    return p.stdout.decode("utf-8", errors="replace")

def probe(fp, path, selector):
    data = json.loads(run([fp, "-v", "error", "-ignore_editlist", "1",
                           "-select_streams", selector, "-show_streams",
                           "-show_packets", "-show_data_hash", "SHA256",
                           "-show_entries", "stream=time_base:packet=pts,dts,duration,flags,data_hash",
                           "-of", "json", str(path)]))
    rows = data.get("packets", [])
    streams = data.get("streams", [])
    if len(streams) != 1 or not 0 < len(rows) < 1000:
        raise ValueError("packet_inventory")
    if any(not re.fullmatch(r"SHA256:[0-9a-fA-F]{64}", r.get("data_hash", "")) for r in rows):
        raise ValueError("packet_hash_missing")
    return rows, Fraction(streams[0]["time_base"])

def hashes(rows):
    return [r["data_hash"] for r in rows]

def case(a, root, label, n, audio):
    stage = root / label
    stage.mkdir()
    pipeline = (
        "mp4mux name=one movie-timescale=48000 ! filesink location=single.mp4 "
        "splitmuxsink name=s location=part-%02d.mp4 max-size-time=4000000000 "
        "max-size-bytes=0 async-finalize=false send-keyframe-requests=false "
        f"videotestsrc num-buffers={n} pattern=ball ! "
        "video/x-raw,format=I420,width=160,height=90,framerate=15/1 ! "
        "x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium "
        "key-int-max=30 bframes=3 rc-lookahead=10 option-string=scenecut=0 ! "
        "h264parse ! tee name=v "
        "v. ! queue max-size-buffers=100 max-size-bytes=0 max-size-time=0 ! one.video_0 "
        "v. ! queue max-size-buffers=100 max-size-bytes=0 max-size-time=0 ! s.video "
    )
    if audio:
        pipeline += (
            "audiotestsrc num-buffers=105 samplesperbuffer=320 wave=sine ! "
            "audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! "
            "audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! "
            "audioconvert ! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! tee name=a "
            "a. ! queue max-size-buffers=300 max-size-bytes=0 max-size-time=0 ! one.audio_0 "
            "a. ! queue max-size-buffers=300 max-size-bytes=0 max-size-time=0 ! s.audio_0"
        )
    out = run([a.launch, "-m", "--no-position", *pipeline.split()], stage)
    closed = [l for l in out.splitlines() if "splitmuxsink-fragment-closed," in l]
    ref = stage / "single.mp4"
    parts = sorted(stage.glob("part-*.mp4"))
    if not 1 <= len(parts) <= 3 or not ref.is_file():
        raise ValueError("file_inventory")
    files = [ref, *parts]
    if any(not 1000 < f.stat().st_size < 32_000_000 for f in files):
        raise ValueError("file_size")
    v, scale = probe(a.fp, ref, "v:0")
    start = min(int(r["pts"]) for r in v)
    key_pts = [(int(r["pts"]) - start) * scale for r in v if "K" in r["flags"]]
    covered = len(v) == n and Fraction(4) in key_pts
    if not covered:
        raise ValueError("reference_keyframe_coverage")
    vv = [probe(a.fp, f, "v:0")[0] for f in parts]
    counts = [len(r) for r in vv]
    same_v = hashes(v) == [h for rows in vv for h in hashes(rows)]
    acounts = []
    same_a = None
    if audio:
        ref_a, _ = probe(a.fp, ref, "a:0")
        aa = [probe(a.fp, f, "a:0")[0] for f in parts]
        acounts = [len(r) for r in aa]
        same_a = hashes(ref_a) == [h for rows in aa for h in hashes(rows)]
    for f in files:
        run([a.ff, "-nostdin", "-v", "error", "-xerror", "-i", str(f),
             "-map", "0:v:0", "-map", "0:a:0?" ,
             "-f", "null", "-"])
    # Stock 1.28.9 lacks reference-duration; report rather than invent it.
    refs = []
    for l in closed:
        m = re.search(r"reference-duration=\(guint64\)(\d+)", l)
        refs.append(int(m[1]) if m else None)
    expected = counts == [60, n - 60] and len(closed) == 2
    reference_pass = None
    if a.split_plugin:
        durations = []
        for l in closed:
            m = re.search(r"(?:^|, )fragment-duration=\(guint64\)(\d+)", l)
            durations.append(int(m[1]) if m else None)
        wants = [Fraction(4_000_000_000), Fraction((n-60)*1_000_000_000,15)]
        reference_pass = (len(refs) == 2 and
                          all(v is not None and d is not None and abs(v-want)<=1 and d>=v
                              for v,d,want in zip(refs,durations,wants)))
    print("C545D_STOCK_EOS_GOP," + json.dumps(dict(
        version=a.version, split_source="1.28.10" if a.split_plugin else a.version,
        case=label, expected_video=[60,n-60],
        actual_video=counts, audio_packets=acounts,
        video_identity=int(same_v), audio_identity=same_a,
        independent_decode=1, final_keyframe_coverage=1, closed=len(closed),
        reference_duration_ns=refs, reference_duration_pass=reference_pass, split_pass=int(expected),
        normal_av_pass=0, publication=0)), flush=True)
    return expected and same_v and same_a is not False and reference_pass is not False

def main():
    p = argparse.ArgumentParser()
    for k in ("launch","inspect","ff","fp","sdk","version","root"):
        p.add_argument("--"+k, required=True)
    p.add_argument("--split-plugin", help="CI-only rebuilt upstream splitmux plugin")
    a = p.parse_args()
    if os.environ.get("GITHUB_ACTIONS") != "true" or os.environ.get("RUNNER_ENVIRONMENT") != "github-hosted" or os.environ.get("RUNNER_OS") != "Windows":
        return 2
    root = Path(a.root).resolve()
    if root.parent != Path(os.environ["RUNNER_TEMP"]).resolve() or root.exists():
        return 2
    root.mkdir()
    for name, dll in (("splitmuxsink","gstmultifile.dll"),("mp4mux","gstisomp4.dll")):
        out = run([a.inspect, name])
        filename = re.search(r"^\s*Filename\s+(.+)$", out, re.M)
        version = re.search(r"^\s*Version\s+(\S+)", out, re.M)
        candidate = name == "splitmuxsink" and a.split_plugin
        expected_path = Path(a.split_plugin) if candidate else Path(a.sdk)/"lib/gstreamer-1.0"/dll
        expected_version = "1.28.10" if candidate else a.version
        if candidate and (expected_path.resolve().parent.parent != Path(os.environ["RUNNER_TEMP"]).resolve() or expected_path.name != dll):
            raise ValueError("candidate_path")
        if not filename or not version or version[1] != expected_version or Path(filename[1].strip()).resolve() != expected_path.resolve():
            raise ValueError("selected_plugin_identity")
    print("C545D_STOCK_EOS_IDENTITY,version="+a.version+
          ",split_source="+("1.28.10" if a.split_plugin else a.version)+
          ",stock="+str(int(not a.split_plugin))+",publication=0", flush=True)
    ok = True
    for label, n, audio in (("single-final-gop",61,False),("av-final-gop",63,True)):
        try:
            ok = case(a,root,label,n,audio) and ok
        except Exception as e:
            # Only controlled reasons or exception type, never raw host paths.
            print("C545D_STOCK_EOS_CASE_ERROR,case="+label+",reason="+
                  (str(e) if type(e) is ValueError and re.fullmatch(r"[a-zA-Z0-9_.:-]+",str(e)) else type(e).__name__),flush=True)
            ok = False
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
