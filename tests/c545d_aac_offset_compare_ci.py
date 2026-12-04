"""Bounded hosted-only comparison of one AAC packet sequence with two muxers/decoders."""
import argparse
import hashlib
import json
import os
from pathlib import Path
from fractions import Fraction
import subprocess

def require(ok, label):
    if not ok:
        raise ValueError(label)

def command(*args):
    return subprocess.check_output([str(a) for a in args], timeout=45)

def adts(data):
    frames, payloads = [], []
    pos = 0
    while pos < len(data):
        h = data[pos:pos+7]
        require(len(h) == 7 and h[0] == 255 and (h[1] & 0xf6) == 0xf0, "ADTS sync")
        require((h[2] >> 6) == 1 and ((h[2] >> 2) & 15) == 3, "AAC-LC 48k")
        require((((h[2] & 1) << 2) | (h[3] >> 6)) == 1 and (h[6] & 3) == 0, "mono single block")
        n = ((h[3] & 3) << 11) | (h[4] << 3) | (h[5] >> 5)
        head = 7 if h[1] & 1 else 9
        require(head < n <= len(data)-pos and len(frames) < 400, "ADTS size")
        frames.append(data[pos:pos+n])
        payloads.append(data[pos+head:pos+n])
        pos += n
    return frames, payloads

def pcm(ff, path, raw_aac=False):
    args = [ff, "-nostdin", "-v", "error", "-xerror"]
    if raw_aac:
        args += ["-f", "aac"]
    b = command(*args, "-i", path, "-map", "0:a:0", "-c:a", "pcm_s16le", "-f", "s16le", "-")
    require(0 < len(b) <= 1_000_000 and len(b) % 2 == 0, "PCM bounds")
    return b

def sha(b):
    return hashlib.sha256(b).hexdigest()

def probe(fp, path, ignore=False):
    args = [fp, "-v", "error"]
    if ignore:
        args += ["-ignore_editlist", "1"]
    d = json.loads(command(*args, "-show_streams", "-show_packets",
                           "-show_data_hash", "sha256", "-of", "json", path))
    a = [s for s in d["streams"] if s["codec_type"] == "audio"]
    v = [s for s in d["streams"] if s["codec_type"] == "video"]
    require(len(a) == len(v) == 1, "track inventory")
    a, v = a[0], v[0]
    require(a["codec_name"] == "aac" and a["sample_rate"] == "48000" and
            a["channels"] == 1 and v["codec_name"] == "h264", "track caps")
    ap = [p for p in d["packets"] if p["stream_index"] == a["index"]]
    vp = [p for p in d["packets"] if p["stream_index"] == v["index"]]
    require(0 < len(ap) <= 190 and len(vp) == 60, "packet inventory")
    start = (int(a["start_pts"])*Fraction(a["time_base"]) -
             int(v["start_pts"])*Fraction(v["time_base"]))*48000
    return dict(start=str(start), packets=len(ap),
                hashes=[p["data_hash"].removeprefix("SHA256:").lower() for p in ap],
                side_data=[p["side_data_list"] for p in ap if p.get("side_data_list")],
                audio_duration=str(int(a["duration_ts"])*Fraction(a["time_base"])*48000))

def main(a):
    require(os.environ.get("GITHUB_ACTIONS") == "true" and
            os.environ.get("RUNNER_ENVIRONMENT") == "github-hosted" and
            os.environ.get("RUNNER_OS") == "Windows", "hosted only")
    root = Path.cwd().resolve()
    require(root.parent == Path(os.environ["RUNNER_TEMP"]).resolve() and
            root.name.startswith("c545d-aac-offset-"), "private fixture path")
    ff7, ff9, fp7, fp9 = a.ff7, a.ff9, a.fp7, a.fp9
    for exe, version in [(ff7,"7.1.1"),(fp7,"7.1.1"),(ff9,"9.1"),(fp9,"9.1")]:
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(version), "decoder version")
    command(ff7, "-nostdin", "-v", "error", "-f", "lavfi", "-i",
            "anoisesrc=sample_rate=48000:amplitude=0.3:seed=42", "-t", "5",
            "-ac", "1", "-c:a", "aac", "-b:a", "192k", "-f", "adts", "input.aac")
    frames, payloads = adts(Path("input.aac").read_bytes())
    require(len(frames) >= 197, "source census")
    intended = payloads[10:197]
    preceding = payloads[9:197]
    for i in range(9, 197):
        with open(f"packet-{i:03d}.bin", "xb") as f:
            f.write(payloads[i])
    Path("plain.aac").write_bytes(b"".join(frames[10:197]))
    Path("clipmeta.aac").write_bytes(b"".join(frames[9:197]))
    # Stock GStreamer: same encoded access units, intended audio +512 samples
    # relative to video, with and without explicit preceding decode-only metadata.
    for mode in ("plain", "clipmeta"):
        print(command(a.mux, mode, mode+".mp4").decode(errors="replace"), flush=True)
    # FFmpeg muxer controls on exactly the same access units, 4s video.
    # The preroll packet begins at -512 samples relative to video.
    for mode, offset in (("plain", "0.0106666666667"), ("clipmeta", "-0.0106666666667")):
        command(ff7, "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                "testsrc2=size=160x90:rate=15:duration=4", "-itsoffset", offset,
                "-f", "aac", "-i", mode+".aac", "-map", "0:v", "-map", "1:a",
                "-c:v", "libx264", "-tune", "zerolatency", "-c:a", "copy",
                "-use_editlist", "1", "-avoid_negative_ts", "disabled",
                "-movie_timescale", "3000", "ff-"+mode+".mp4")
    cases = []
    for ff,fp,version in ((ff7,fp7,"7.1.1"),(ff9,fp9,"9.1")):
        continuous = pcm(ff, "input.aac", True)
        expected = continuous[10*1024*2:197*1024*2]
        require(len(expected) == 187*1024*2, "reference census")
        for name in ("plain.mp4","clipmeta.mp4","ff-plain.mp4","ff-clipmeta.mp4"):
            p = probe(fp,name)
            raw = probe(fp,name,True)
            source = preceding if "clipmeta" in name else intended
            require(raw["hashes"] == [sha(x) for x in source], "encoded payload order")
            b = pcm(ff,name)
            command(ff,"-nostdin","-v","error","-xerror","-i",name,
                    "-map","0:v:0","-f","null","-")
            expected_start = p["start"] == "512"
            exact = b == expected
            row = dict(decoder=version, file=name, presented_start_samples=p["start"],
                       raw_start_samples=raw["start"], samples=len(b)//2,
                       delta_samples=(len(b)-len(expected))//2,
                       expected_samples=len(expected)//2, exact_pcm=int(exact),
                       raw_packets=raw["packets"], default_packets=p["packets"],
                       default_side_data=p["side_data"], audio_duration=p["audio_duration"],
                       encoded_identity=1, video_decode=1, presented_start_pass=int(expected_start),
                       strict_case_pass=int(expected_start and exact), publication=0)
            print("C545D_AAC_OFFSET_RESULT,"+json.dumps(row), flush=True)
            cases.append(row)
    # Diagnostic completion is not ordinary playback PASS. Record all eight
    # results even where the muxer fails the presentation or PCM criterion.
    require(len(cases)==8, "complete comparison")
    print("C545D_AAC_OFFSET_DISCRIMINATOR_COMPLETE,"+json.dumps({
        "cases":8,"strict_case_passes":sum(r["strict_case_pass"] for r in cases),
        "normal_av_pass":0,"publication":0,"release_HOLD":1}),flush=True)

if __name__ == "__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","ff9","fp7","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
