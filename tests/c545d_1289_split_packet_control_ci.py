"""Isolated normal-stream split control. Never modifies or publishes recordings."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
from fractions import Fraction
from check_c545d_aac_mp4_edits_ci import inspect

def require(ok, message):
    if not ok:
        raise ValueError(message)

def probe(path, kind, raw):
    cmd = ["ffprobe", "-v", "error"]
    if raw:
        cmd += ["-ignore_editlist", "1"]
    cmd += ["-select_streams", kind+":0", "-show_streams", "-show_packets",
            "-show_data_hash", "sha256", "-of", "json", str(path)]
    data = json.loads(subprocess.check_output(cmd, timeout=30))
    streams = data["streams"]
    require(len(streams)==1, "track census")
    s = streams[0]
    require(s["codec_name"]==("h264" if kind=="v" else "aac"), "codec")
    require(kind=="v" or (s["sample_rate"]=="48000" and s["channels"]==1), "audio caps")
    tb = Fraction(s["time_base"])
    require(0<tb<=1, "time base")
    p = data.get("packets", [])
    require(0<len(p)<=1500, "packet census")
    for row in p:
        require(row["data_hash"].startswith("SHA256:") and len(row["data_hash"])==71, "packet digest")
        require(int(row["duration"])>0, "packet duration")
        int(row["pts"]); int(row["dts"])
    return tb,p

def compare(single, parts):
    """Use video packet correspondence for one common offset per fragment.
    Hash order and counts are compared, not assumed unique packet identities.
    DTS and PTS are not changed. Quantization error remains reported."""
    for kind in ("v","a"):
        ref = [x["data_hash"] for x in single[kind][1]]
        actual = [x["data_hash"] for part in parts for x in part[kind][1]]
        require(ref==actual, "encoded packet sequence mismatch "+kind)
    pos = {"v":0,"a":0}
    result = []
    for part in parts:
        vtb,v = part["v"]; rtb,rv = single["v"]
        offset = int(rv[pos["v"]]["pts"])*rtb-int(v[0]["pts"])*vtb
        report = {"video_offset_ns":round(offset*10**9)}
        for kind in ("v","a"):
            tb,p = part[kind]; rb,r = single[kind]
            peers = r[pos[kind]:pos[kind]+len(p)]
            report[kind+"_packets"]=len(p)
            for key in ("pts","dts","duration"):
                errors = [abs(int(a[key])*tb+(offset if key!="duration" else 0)-int(b[key])*rb)
                          for a,b in zip(p,peers)]
                report[kind+"_"+key+"_max_error_ns"] = round(max(errors)*10**9)
            report[kind+"_side_data"] = [x["side_data_list"] for x in p if x.get("side_data_list")]
            pos[kind]+=len(p)
        result.append(report)
    require(all(pos[k]==len(single[k][1]) for k in pos), "final census")
    return result

def decode_pcm(path):
    data = subprocess.check_output(["ffmpeg","-nostdin","-v","error","-xerror","-i",str(path),
        "-map","0:a:0","-c:a","pcm_s16le","-f","s16le","-"], timeout=30)
    require(0<len(data)<=2_000_000 and len(data)%2==0,"PCM bound")
    subprocess.run(["ffmpeg","-nostdin","-v","error","-xerror","-i",str(path),
                    "-map","0:v:0","-f","null","-"],timeout=30,check=True)
    return data

def selftest():
    def packet(name, pts):
        return dict(data_hash=name,pts=pts,dts=pts,duration=1)
    q=Fraction(1,10)
    single={"v":(q,[packet("v1",0),packet("v2",10)]),
            "a":(q,[packet("a1",1),packet("a2",11)])}
    parts=[{"v":(q,[packet("v1",0)]),"a":(q,[packet("a1",1)])},
           {"v":(q,[packet("v2",0)]),"a":(q,[packet("a2",1)])}]
    r=compare(single,parts)
    require(r[1]["video_offset_ns"]==1_000_000_000 and r[1]["a_pts_max_error_ns"]==0,"positive")
    parts[1]["a"][1][0]["pts"]=2
    require(compare(single,parts)[1]["a_pts_max_error_ns"]==100_000_000,"stagger negative")
    parts[1]["a"][1][0]["data_hash"]="missing"
    try:
        compare(single,parts)
    except ValueError:
        pass
    else:
        raise AssertionError("changed packet accepted")
    print("C545D_SPLIT_PACKET_SELFTEST_PASS,publication=0")

def main(root):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted"
            and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=root.resolve(strict=True)
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-split-packet-"),"private fixture path")
    single=root/"single.mp4"
    parts=sorted(root.glob("part-*.mp4"))
    require(len(parts)==3 and all(p.name==f"part-{i:02d}.mp4" for i,p in enumerate(parts)),"split count")
    for p in [single]+parts:
        require(1000<=p.stat().st_size<=16*1024*1024,"MP4 bound")
        print("C545D_SPLIT_EDIT_FILE,"+p.name,flush=True)
        inspect(p.read_bytes(),1)
    results={}
    for raw in (True,False):
        label="ignore_editlist" if raw else "default"
        try:
            read=lambda p:{k:probe(p,k,raw) for k in ("v","a")}
            a=read(single); b=[read(p) for p in parts]
            report=compare(a,b)
            results[label]=True
            print("C545D_SPLIT_PACKET_COMPARE,"+json.dumps(dict(mode=label,parts=report,
                  single_side_data={k:[x["side_data_list"] for x in a[k][1] if x.get("side_data_list")] for k in a},
                  publication=0)),flush=True)
        except ValueError as exc:
            results[label]=False
            print("C545D_SPLIT_PACKET_MISMATCH,"+json.dumps(dict(mode=label,reason=str(exc),publication=0)),flush=True)
    one=decode_pcm(single)
    chunks=[decode_pcm(p) for p in parts]
    joined=b"".join(chunks)
    equal=one==joined
    print("C545D_SPLIT_PCM_COMPARE,"+json.dumps(dict(single_samples=len(one)//2,
          split_samples=[len(x)//2 for x in chunks],delta_samples=(len(joined)-len(one))//2,
          equal=int(equal),single_sha256=hashlib.sha256(one).hexdigest(),split_sha256=hashlib.sha256(joined).hexdigest(),
          physical_sync_proven=0,publication=0)),flush=True)
    require(all(results.values()) and equal,"strict encoded/PCM control differs")
    print("C545D_SPLIT_PACKET_CONTROL_PASS,physical_sync_proven=0,publication=0")

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("root",nargs="?",type=Path)
    a=p.parse_args()
    if a.selftest:selftest()
    else:main(a.root)
