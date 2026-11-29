"""Hosted private MP4 structural evidence; numeric edit-list and timescale only."""
import os
from pathlib import Path
import struct
import sys

def req(ok):
    if not ok:raise ValueError("MP4 calibration structure")
def boxes(data,lo,hi):
    while lo<hi:
        req(hi-lo>=8)
        size,tag=struct.unpack_from(">I4s",data,lo);header=8
        if size==1:
            req(hi-lo>=16);size=struct.unpack_from(">Q",data,lo+8)[0];header=16
        if size==0:size=hi-lo
        req(header<=size<=hi-lo)
        yield tag,lo+header,lo+size
        lo+=size
def child(data,parent,tag,optional=False):
    matches=[b for b in boxes(data,parent[1],parent[2]) if b[0]==tag]
    req(len(matches)==1 or optional and len(matches)==0)
    return matches[0] if matches else None
def timescale(data,b):
    p,e=b[1:];req(e-p>=20)
    version=data[p];req(version in (0,1))
    offset=p+(20 if version else 12);req(offset+4<=e)
    scale=struct.unpack_from(">I",data,offset)[0];req(scale>0)
    return scale
def inspect(data,video):
    top=(b"root",0,len(data))
    moov=child(data,top,b"moov")
    req(child(data,top,b"mdat") is not None)
    movie=timescale(data,child(data,moov,b"mvhd"))
    tracks=[b for b in boxes(data,moov[1],moov[2]) if b[0]==b"trak"]
    req(len(tracks)==1+video)
    seen=set()
    for tr in tracks:
        md=child(data,tr,b"mdia");hd=child(data,md,b"hdlr");p,e=hd[1:]
        req(e-p>=12);typ=data[p+8:p+12];req(typ in (b"soun",b"vide") and typ not in seen);seen.add(typ)
        scale=timescale(data,child(data,md,b"mdhd"))
        ed=child(data,tr,b"edts",True)
        el=child(data,ed,b"elst",True) if ed else None
        entries=[]
        if el:
            p,e=el[1:];req(e-p>=8 and data[p] in (0,1))
            version=data[p];count=struct.unpack_from(">I",data,p+4)[0];fmt=">Qqhh" if version else ">Iihh";size=struct.calcsize(fmt)
            req(count<=32 and p+8+count*size==e)
            for i in range(count):entries.append(struct.unpack_from(fmt,data,p+8+i*size))
        name="audio" if typ==b"soun" else "video"
        print(f"C545D_AAC_MP4_TRACK,track={name},movie_scale={movie},media_scale={scale},edit_count={len(entries)}")
        for i,(duration,start,rate_i,rate_f) in enumerate(entries):
            print(f"C545D_AAC_MP4_EDIT,track={name},index={i},duration_movie_ticks={duration},media_start_ticks={start},rate_integer={rate_i},rate_fraction={rate_f}")
    req(seen==({b"soun",b"vide"} if video else {b"soun"}))
    print(f"C545D_AAC_MP4_STRUCTURE_PASS,video={video},tracks={len(tracks)}")
def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"))
    stage=Path(sys.argv[1]).resolve(strict=True);root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    req(stage.parent==root and stage.name.startswith("c545d-aac-calibration-") and (stage/".c545d-ci-owned").read_text().strip()=="CI_AAC_CALIBRATION_ONLY")
    f=stage/"calibration.mp4";req(f.is_file() and 1000<=f.stat().st_size<=16*1024*1024)
    inspect(f.read_bytes(),int(sys.argv[2]))
if __name__=="__main__":main()
