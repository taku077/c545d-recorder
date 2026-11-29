"""Private CI fragment diagnosis. Capture all independent checks, not a release gate."""
import os
from pathlib import Path
import re
import subprocess
import shutil
import sys
import tempfile

TERMS={
    "h264":r"h\.?264|video/x-h264",
    "aac":r"aac|audio/mpeg",
    "width":r"width:\s*2560\b",
    "height":r"height:\s*720\b",
    "fps":r"(frame rate|framerate):\s*15/1\b",
    "rate":r"(sample rate|rate):\s*48000\b",
    "mono":r"channels:\s*1\b",
}

def execute(args,cwd):
    try:
        p=subprocess.run([str(x) for x in args],cwd=cwd,
                         capture_output=True,text=True,errors="replace",timeout=20)
        return (0 if p.returncode==0 else 1),p.stdout+"\n"+p.stderr
    except subprocess.TimeoutExpired:
        return 2,""

def inspect_boxes(media):
    """Bounded top-level ISO BMFF scan; presence alone is not validity."""
    total=media.stat().st_size
    counts={b"ftyp":0,b"moov":0,b"mdat":0,b"moof":0}
    pos=0
    valid=True
    with media.open("rb") as f:
        for _ in range(4096):
            if pos==total:
                break
            if total-pos<8:
                valid=False
                break
            f.seek(pos)
            header=f.read(8)
            size=int.from_bytes(header[:4],"big")
            kind=header[4:8]
            head=8
            if size==1:
                ext=f.read(8)
                if len(ext)!=8:
                    valid=False
                    break
                size=int.from_bytes(ext,"big")
                head=16
            elif size==0:
                size=total-pos
            if kind==b"uuid":
                head+=16
            if size<head or size>total-pos:
                valid=False
                break
            if kind in counts:
                counts[kind]+=1
            pos+=size
        else:
            valid=pos==total
    return int(valid and pos==total),counts

def diagnose(sdk,stage,media,role):
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):
        raise RuntimeError("Hosted Windows only")
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    stage=stage.resolve(strict=True)
    media=media.resolve(strict=True)
    if stage.parent!=root or not re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name):
        raise RuntimeError("Invalid stage")
    if (stage/".c545d-ci-owned").read_text().strip()!="CI_MIRROR_ONLY_NOT_FOR_EXECUTION":
        raise RuntimeError("Invalid stage owner")
    if media.parent!=stage/"private-output" or media.suffix.lower()!=".mp4" or role not in (1,2):
        raise RuntimeError("Invalid media path")
    if media.stat().st_size>128*1024*1024:
        raise RuntimeError("Invalid finite media size")
    box_ok,boxes=inspect_boxes(media)
    print(f"C545D_TCP_FRAGMENT_BOXES,role={role},layout_complete={box_ok},ftyp={boxes[b'ftyp']},moov={boxes[b'moov']},mdat={boxes[b'mdat']},moof={boxes[b'moof']}",flush=True)
    gst=(sdk/"gst-launch-1.0.exe").resolve(strict=True)
    discover=(sdk/"gst-discoverer-1.0.exe").resolve(strict=True)
    status,info=execute([discover,"-v",media.as_uri()],stage)
    flags={k:int(bool(re.search(v,info,re.I))) for k,v in TERMS.items()}
    print("C545D_TCP_FRAGMENT_CAPS,role="+str(role)+",discover_status="+str(status)+","+
          ",".join(f"{k}={v}" for k,v in flags.items()),flush=True)
    counts={}
    with tempfile.TemporaryDirectory(prefix="fragment-diagnostic-",dir=stage) as tmp:
        scratch=Path(tmp)
        # Use local ASCII relative names in gst-launch graph syntax.
        # Windows backslashes in property values may be interpreted as escapes.
        shutil.copyfile(media,scratch/"sample.mp4")
        for kind,chain,unit in (
            ("video",["h264parse","!","avdec_h264","!","videoconvert","!","videoscale","!",
                      "video/x-raw,format=RGB,width=16,height=4,pixel-aspect-ratio=1/1"],192),
            ("audio",["aacparse","!","avdec_aac","!","audioconvert","!","audioresample","!",
                      "audio/x-raw,format=S16LE,rate=48000,channels=1"],2)):
            dest=scratch/(kind+".raw")
            rc,_=execute([gst,"-q","filesrc","location=sample.mp4","!","qtdemux","name=d",
                          "d."+kind+"_0","!","queue","!",*chain,"!","filesink","location="+dest.name],scratch)
            size=dest.stat().st_size if dest.exists() else 0
            aligned=int(size%unit==0)
            count=size//unit
            counts[kind]=(rc,aligned,count)
            print(f"C545D_TCP_FRAGMENT_DECODE,role={role},track={kind},status={rc},aligned={aligned},units={count}",flush=True)
    return flags,counts

if __name__=="__main__":
    if len(sys.argv)!=5:
        sys.exit(2)
    try:
        diagnose(*(Path(x) for x in sys.argv[1:4]),int(sys.argv[4]))
        print("C545D_TCP_FRAGMENT_DIAGNOSTIC_COMPLETE,qualification_not_implied=1",flush=True)
    except Exception:
        print("C545D_TCP_FRAGMENT_DIAGNOSTIC_FAIL",flush=True)
        sys.exit(3)
