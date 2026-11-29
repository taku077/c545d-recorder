"""CI-only in-place-size edit-list experiment on known synthetic AAC.
Never use on real recordings; not a deployable repair tool."""
import os
from pathlib import Path
import re
import struct
import sys
import hashlib
from check_c545d_aac_mp4_edits_ci import boxes, child, timescale, req, inspect

def change_duration(data,b,offsets,value):
    p,e=b[1:];version=data[p];req(version in (0,1))
    off=p+offsets[version];fmt=">Q" if version else ">I"
    req(off+struct.calcsize(fmt)<=e)
    old=struct.unpack_from(fmt,data,off)[0]
    req(old>value)
    struct.pack_into(fmt,data,off,value)
    return old

def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"))
    stage=Path(sys.argv[1]).resolve(strict=True);root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    req(stage.parent==root and re.fullmatch(r"c545d-aac-calibration-[a-f0-9]{32}",stage.name) and (stage/".c545d-ci-owned").read_text().strip()=="CI_AAC_CALIBRATION_ONLY")
    mode=int(sys.argv[2]);req(mode in (0,1))
    src=stage/"calibration.mp4";dst=stage/"edited.mp4"
    req(src.is_file() and not dst.exists() and 1000<=src.stat().st_size<=16*1024*1024)
    before=src.read_bytes();data=bytearray(before)
    top=(b"root",0,len(data));moov=child(data,top,b"moov");mdat=child(data,top,b"mdat")
    mvhd=child(data,moov,b"mvhd");movie=timescale(data,mvhd)
    tracks=[b for b in boxes(data,moov[1],moov[2]) if b[0]==b"trak"];req(len(tracks)==1+mode)
    seen=set()
    for tr in tracks:
        md=child(data,tr,b"mdia");hd=child(data,md,b"hdlr");typ=data[hd[1]+8:hd[1]+12]
        typ=bytes(typ);req(typ in (b"soun",b"vide") and typ not in seen);seen.add(typ)
        if typ!=b"soun":continue
        mdhd=child(data,md,b"mdhd");scale=timescale(data,mdhd);req(scale==48000)
        p,e=mdhd[1:];version=data[p];req(version in (0,1));off=p+(24 if version else 16)
        md_duration=struct.unpack_from(">Q" if version else ">I",data,off)[0]
        req(md_duration>=576000+1024)
        el=child(data,child(data,tr,b"edts"),b"elst")
        p,e=el[1:];version=data[p];req(version in (0,1) and struct.unpack_from(">I",data,p+4)[0]==1)
        fmt=">Qqhh" if version else ">Iihh";req(p+8+struct.calcsize(fmt)==e)
        duration,start,ri,rf=struct.unpack_from(fmt,data,p+8)
        req(start==0 and ri==1 and rf==0 and 12*movie<duration<=13*movie)
        struct.pack_into(fmt,data,p+8,12*movie,1024,1,0)
        old_track=change_duration(data,child(data,tr,b"tkhd"),(20,28),12*movie)
        print(f"C545D_AAC_EDIT_PATCH,old_start={start},new_start=1024,old_duration={duration},new_duration={12*movie},old_track_duration={old_track},media_duration={md_duration},media_scale={scale}")
    req(seen==({b"soun",b"vide"} if mode else {b"soun"}))
    old_movie=change_duration(data,mvhd,(16,24),12*movie)
    req(before[:moov[1]]==data[:moov[1]] and before[moov[2]:]==data[moov[2]:])
    digest=hashlib.sha256(before[mdat[1]:mdat[2]]).digest()
    req(digest==hashlib.sha256(data[mdat[1]:mdat[2]]).digest() and len(before)==len(data))
    dst.write_bytes(data)
    req(src.read_bytes()==before)
    print(f"C545D_AAC_EDIT_PATCH_PASS,video={mode},old_movie_duration={old_movie},new_movie_duration={12*movie},mdat_unchanged=1,original_unchanged=1,bytes_changed={sum(x!=y for x,y in zip(before,data))}")
    # The shared inspector uses hashable bytes track identifiers.
    inspect(dst.read_bytes(),mode)
if __name__=="__main__":main()
