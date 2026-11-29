"""Calibrate CI-only video stage tracer against known raw marker times."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

def main():
    if (os.environ.get("GITHUB_ACTIONS"), os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT")) != ("true","Windows","github-hosted"):
        raise RuntimeError("Hosted Windows only")
    gst, plugin = (Path(x).resolve(strict=True) for x in sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="sync-trace-",dir=os.environ["RUNNER_TEMP"]) as tmp:
        root=Path(tmp)
        for name,starts in (("left",(15,45,75)),("right",(18,48,78))):
            with (root/(name+".raw")).open("wb") as f:
                for i in range(90):
                    y=235 if any(n<=i<n+3 for n in starts) else 16
                    f.write(bytes([y])*(160*48)+bytes([128])*(160*48//2))
        env=os.environ.copy()
        env.pop("GST_TRACERS",None)
        env["GST_PLUGIN_PATH_1_0"]=str(plugin)
        env["GST_REGISTRY"]=str(root/"registry.bin")
        def run(traced):
            e=env.copy()
            if traced:
                e["GST_TRACERS"]="c545dsynctrace"
            args=[str(gst),"-q","compositor","name=mix","background=black",
                  "sink_0::xpos=0","sink_1::xpos=160","!",
                  "video/x-raw,format=I420,width=320,height=48,framerate=15/1",
                  "!","filesink","location="+("traced.raw" if traced else "plain.raw")]
            for i,name in enumerate(("left","right")):
                args+=["filesrc","location="+name+".raw","!","rawvideoparse",
                       "format=i420","width=160","height=48","framerate=15/1",
                       "!","videorate","name=rate"+name,"!",
                       "video/x-raw,format=I420,framerate=15/1","!","queue","!","mix.sink_"+str(i)]
            result=subprocess.run(args,cwd=root,env=e,capture_output=True,text=True,timeout=60)
            if result.returncode:
                raise RuntimeError("Fixture pipeline failed")
            return result.stdout
        if "C545D_SYNC_TRACE," in run(False):
            raise RuntimeError("Unexpected tracer activation")
        trace=run(True)
        plain=(root/"plain.raw").read_bytes()
        traced=(root/"traced.raw").read_bytes()
        if not plain or hashlib.sha256(plain).digest()!=hashlib.sha256(traced).digest():
            raise RuntimeError("Trace changed output bytes")
        records={}
        for line in trace.splitlines():
            match=re.fullmatch(r"C545D_SYNC_TRACE,stage=(rate_in|rate_out|mix_in|mix_out),element=([A-Za-z0-9_-]+),pad=([A-Za-z0-9_-]+),pts_ns=(\d+),running_ns=(\d+),left=([012]),right=([012])",line)
            if not match:
                raise RuntimeError("Unexpected trace line")
            stage,element,pad,pts,t,l,r=match.groups()
            records.setdefault((stage,element,pad),[]).append((int(t),int(l),int(r)))
        expected={}
        for i,name in enumerate(("left","right")):
            for stage,pad in (("rate_in","sink"),("rate_out","src")):
                expected[(stage,"rate"+name,pad)]=i
            expected[("mix_in","mix","sink_"+str(i))]=i
        expected[("mix_out","mix","src")]=2
        if set(records)!=set(expected):
            raise RuntimeError("Trace stage coverage")
        max_error=0
        failures=0
        for key,side in expected.items():
            rows=records[key]
            if len(rows)<90 or len(rows)>91 or any(a[0]>b[0] for a,b in zip(rows,rows[1:])):
                raise RuntimeError("Trace frame coverage")
            for channel in ([0,1] if side==2 else [0]):
                onsets=[];active=False
                for t,l,r in rows:
                    v=(l,r)[channel]
                    if v not in (0,1):
                        raise RuntimeError("Invalid luma sample")
                    if v and not active:
                        onsets.append(t)
                    active=bool(v)
                track=channel if side==2 else side
                # Pinned rawvideoparse accumulates the integer duration
                # 66666666ns; videorate and compositor use the rational grid.
                # This models the observed source clock, not a wider tolerance.
                frames=(15,45,75) if track==0 else (18,48,78)
                want=[n*(1_000_000_000//15) if key[0]=="rate_in"
                      else n*1_000_000_000//15 for n in frames]
                if len(onsets)!=3:
                    raise RuntimeError("Marker coverage")
                err=max(abs(a-b) for a,b in zip(onsets,want))
                max_error=max(max_error,err)
                for i,(actual,reference) in enumerate(zip(onsets,want)):
                    print(f"C545D_SYNC_TRACE_CAL_DETAIL,stage={key[0]},track={track},index={i},actual_ns={actual},expected_ns={reference},delta_ns={actual-reference}",flush=True)
                failures+=int(err>1)
                print(f"C545D_SYNC_TRACE_FIXTURE,stage={key[0]},track={track},markers=3,max_error_ns={err},qualified={int(err<=1)}",flush=True)
        # Compare compositor trace against the actual output raw frames as a
        # separate reference; expected source timestamps remain unchanged.
        stride=320*48*3//2
        if len(plain)%stride:
            raise RuntimeError("Output raw layout")
        for track in (0,1):
            frames=[];active=False
            for idx in range(len(plain)//stride):
                val=all(plain[idx*stride+320*y+track*160+x]>=180
                        for y in (12,24,36) for x in (40,80,120))
                if val and not active:
                    frames.append(idx)
                active=val
            traced_onsets=[];active=False
            for t,l,r in records[("mix_out","mix","src")]:
                val=(l,r)[track]
                if val and not active:
                    traced_onsets.append(t)
                active=bool(val)
            ref=[i*1_000_000_000//15 for i in frames]
            agree=len(ref)==len(traced_onsets)==3 and all(abs(x-y)<=1 for x,y in zip(ref,traced_onsets))
            for i,(raw_t,trace_t) in enumerate(zip(ref,traced_onsets)):
                print(f"C545D_SYNC_TRACE_RAW_COMPARE,track={track},index={i},raw_ns={raw_t},trace_ns={trace_t}",flush=True)
            print(f"C545D_SYNC_TRACE_RAW_REFERENCE,track={track},markers={len(ref)},agreement={int(agree)}",flush=True)
            failures+=int(not agree)
        if failures:
            raise RuntimeError("Marker time calibration mismatch")
        print(f"C545D_SYNC_TRACE_FIXTURE_PASS,stages=7,marker_tracks=8,max_error_ns={max_error},byte_identical=1,rtsp=0,release_HOLD=1",flush=True)
if __name__=="__main__":
    main()
