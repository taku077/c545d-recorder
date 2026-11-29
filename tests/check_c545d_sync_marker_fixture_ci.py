"""Offline synthetic timing detector qualification; not RTSP sync proof."""
import array
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

def run(args, cwd):
    return subprocess.run([str(x) for x in args],cwd=cwd,
                          stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                          text=True,timeout=60)

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT")) != ("true","Windows","github-hosted"):
        raise RuntimeError("Hosted CI only")
    gst,verify=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    base=(15,45,90)
    cases=[
        ("aligned",(0,0,0),(0,0,0),1),
        ("tele_late",(6,6,6),(0,0,0),0),
        ("audio_late",(0,0,0),(6,6,6),0),
        ("audio_early",(0,0,0),(-6,-6,-6),0),
        ("tele_drift",(0,3,6),(0,0,0),0),
        ("missing",(0,0,0),(0,0,0),-1),
    ]
    with tempfile.TemporaryDirectory(prefix="sync-fixture-",dir=os.environ["RUNNER_TEMP"]) as tmp:
        root=Path(tmp)
        for name,tele_shift,audio_shift,expected in cases:
            right=tuple(x+y for x,y in zip(base,tele_shift))
            audio=tuple(x+y for x,y in zip(base,audio_shift))
            if name=="missing":
                right=right[:2]
            with (root/"video.rgb").open("wb") as out:
                for frame in range(120):
                    l=255 if any(x<=frame<x+3 for x in base) else 0
                    r=255 if any(x<=frame<x+3 for x in right) else 0
                    out.write((bytes([l])*240+bytes([r])*240)*48)
            pcm=array.array("h",[0])*(8*48000)
            for f in audio:
                start=f*3200
                for i in range(9600):
                    pcm[start+i]=int(16000*math.sin(2*math.pi*440*i/48000))
            if sys.byteorder!="little":
                pcm.byteswap()
            (root/"audio.pcm").write_bytes(pcm.tobytes())
            p=run([gst,"-q","mp4mux","name=m","!","filesink","location=test.mp4",
                "filesrc","location=video.rgb","!","rawvideoparse","format=rgb",
                "width=160","height=48","framerate=15/1","!","videoconvert","!",
                "x264enc","speed-preset=ultrafast","tune=zerolatency","!",
                "h264parse","!","queue","!","m.",
                "filesrc","location=audio.pcm","!","rawaudioparse","format=pcm",
                "pcm-format=s16le","sample-rate=48000","num-channels=1","!",
                "audioconvert","!","avenc_aac","!","aacparse","!","queue","!","m."],root)
            if p.returncode:
                raise RuntimeError("Synthetic mux failed")
            p=run([verify,root/"test.mp4"],root)
            if expected==-1:
                if p.returncode!=3 or p.stdout.strip()!="C545D_SYNC_EXTRACT_FAIL":
                    raise RuntimeError("Missing marker not rejected")
                print("C545D_SYNC_FIXTURE,mode=missing,qualified=0,coverage_rejected=1",flush=True)
                continue
            if p.returncode:
                raise RuntimeError("Marker extraction failed")
            rows=[]
            for line in p.stdout.splitlines():
                m=re.fullmatch(r"C545D_SYNC_MARKER,index=(\d+),left_ns=(\d+),right_ns=(\d+),audio_ns=(\d+)",line)
                if not m:
                    raise RuntimeError("Unexpected marker result")
                rows.append(tuple(map(int,m.groups())))
            if len(rows)!=3 or [row[0] for row in rows]!=[0,1,2]:
                raise RuntimeError("Marker coverage")
            max_error=0
            max_skew=0
            for i,l,r,a in rows:
                want=[x*1_000_000_000/15 for x in (base[i],right[i],audio[i])]
                max_error=max(max_error,*(abs(x-y) for x,y in zip((l,r,a),want)))
                max_skew=max(max_skew,max(l,r,a)-min(l,r,a))
            # Preliminary detector fixture only: 100ms is a test threshold,
            # NOT a newly approved production A/V sync specification.
            if max_error>100_000_000 or int(max_skew<=100_000_000)!=expected:
                raise RuntimeError("Marker offset classification mismatch")
            print(f"C545D_SYNC_FIXTURE,mode={name},qualified={expected},max_error_ns={int(max_error)},max_skew_ns={max_skew}",flush=True)
        print("C545D_SYNC_FIXTURE_PASS,positive=1,negative=5,mp4_decoded=1,rtsp_sync_proven=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    main()
