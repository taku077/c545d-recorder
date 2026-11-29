"""Capture interrupted MP4 active sample tables and actual mux arrivals.
Private synthetic media only; capture completion is not release qualification."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import uuid
from check_c545d_tcp_fragment_diagnostic_ci import diagnose,inspect_boxes

def boxes(f,start,end):
    pos=start
    for _ in range(4096):
        if pos==end:
            return
        if end-pos<8:
            raise ValueError("Truncated box")
        f.seek(pos)
        h=f.read(8)
        n=int.from_bytes(h[:4],"big")
        kind=h[4:8]
        header=8
        if n==1:
            n=int.from_bytes(f.read(8),"big")
            header=16
        elif n==0:
            n=end-pos
        if kind==b"uuid":
            header+=16
        if n<header or n>end-pos:
            raise ValueError("Invalid box size")
        yield kind,pos+header,pos+n
        pos+=n
    raise ValueError("Box count")

def sample_tables(media):
    found=[]
    with media.open("rb") as f:
        for kind,start,end in boxes(f,0,media.stat().st_size):
            if kind!=b"moov":
                continue
            for k,a,b in boxes(f,start,end):
                if k!=b"trak":
                    continue
                handler=None
                count=None
                for k2,c,d in boxes(f,a,b):
                    if k2!=b"mdia":
                        continue
                    for k3,e,g in boxes(f,c,d):
                        if k3==b"hdlr" and g-e>=12:
                            f.seek(e+8)
                            handler=f.read(4)
                        if k3!=b"minf":
                            continue
                        for k4,j,l in boxes(f,e,g):
                            if k4!=b"stbl":
                                continue
                            for k5,x,y in boxes(f,j,l):
                                if k5 not in (b"stsz",b"stz2"):
                                    continue
                                if y-x<12 or count is not None:
                                    raise ValueError("Invalid sample table")
                                f.seek(x+8)
                                count=int.from_bytes(f.read(4),"big")
                found.append((handler,count))
    return found

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):
        raise RuntimeError("Hosted only")
    sdk,exe=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    for mode,seconds in (("split",8),("split",20)):
        stage=root/("c545d-ci-production-mirror-"+uuid.uuid4().hex)
        stage.mkdir()
        try:
            (stage/".c545d-ci-owned").write_text("CI_MIRROR_ONLY_NOT_FOR_EXECUTION")
            out=stage/"private-output"
            out.mkdir()
            p=subprocess.run([str(exe),mode,str(seconds)],cwd=out,capture_output=True,text=True,timeout=45)
            print(f"C545D_MUX_INDEX_ARM,mode={mode},seconds={seconds},rc={p.returncode}",flush=True)
            points=[];stop=[];active=[]
            for row in p.stdout.splitlines():
                if row=="C545D_MUX_INDEX_ACTIVE,actual_child=1,update_ns=1000000000,reserve_ns=3600000000000":
                    active.append(row);print(row,flush=True)
                elif re.fullmatch(r"C545D_MUX_INDEX_POINT,index=\d+,video_pads=\d+,audio_pads=\d+,video_buffers=\d+,audio_buffers=\d+,reserve_remaining_ns=\d+",row):
                    points.append(row);print(row,flush=True)
                elif re.fullmatch(r"C545D_MUX_INDEX_STOP,injected=[01],mux_identity=[01],video_buffers=\d+,audio_buffers=\d+",row):
                    stop.append(row);print(row,flush=True)
            if p.returncode or len(active)!=1 or len(stop)!=1 or not points or not re.fullmatch(r"C545D_MUX_INDEX_STOP,injected=1,mux_identity=1,video_buffers=[1-9]\d*,audio_buffers=[1-9]\d*",stop[0]):
                raise RuntimeError("Fault observation incomplete")
            files=list(out.glob("record-*.mp4"))
            if len(files)!=1:
                raise RuntimeError("File coverage")
            media=files[0]
            layout,b=inspect_boxes(media)
            if layout!=1:
                print("C545D_MUX_INDEX_TABLES,layout=0,qualified=0",flush=True)
            else:
                t=sample_tables(media)
                print(f"C545D_MUX_INDEX_TABLES,layout=1,moov={b[b'moov']},tracks={len(t)}",flush=True)
                for handler,count in t:
                    name={b"vide":"video",b"soun":"audio"}.get(handler,"other")
                    print(f"C545D_MUX_INDEX_TRACK,kind={name},sample_table={int(count is not None)},samples={count if count is not None else 0}",flush=True)
            flags,counts=diagnose(sdk,stage,media,1)
            print(f"C545D_MUX_INDEX_OUTCOME,mode={mode},seconds={seconds},video_frames={counts['video'][2]},audio_samples={counts['audio'][2]},bytes={media.stat().st_size}",flush=True)
        finally:
            shutil.rmtree(stage)
    print("C545D_MUX_INDEX_CAPTURE_PASS,arms=2,actual_mux_verified=1,qualification_not_implied=1,release_HOLD=1",flush=True)

if __name__=="__main__":
    main()
