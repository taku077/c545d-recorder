"""Synthetic two-edit AAC fixture; no production file or recorder mutation."""
import json
import os
from pathlib import Path
import struct
import argparse
from c545d_aac_offset_compare_ci import adts, command, pcm, probe, require, sha

def box(kind, data):
    return struct.pack(">I4s", 8+len(data), kind)+data

def boxes(data):
    pos=0
    while pos<len(data):
        require(len(data)-pos>=8, "box header")
        n,k=struct.unpack_from(">I4s",data,pos)
        require(8<=n<=len(data)-pos,"box size")
        yield k,data[pos+8:pos+n]
        pos+=n

def child(data,kind):
    v=[p for k,p in boxes(data) if k==kind]
    require(len(v)==1,"unique box")
    return v[0]

def replace(data,kind,value):
    child(data,kind)
    return b"".join(box(k,value if k==kind else p) for k,p in boxes(data))

def fixture(base,out,scale,offset):
    data=base.read_bytes()
    require(0<len(data)<8_000_000,"fixture bound")
    top=list(boxes(data))
    require(top[-1][0]==b"moov" and not out.exists(),"moov-last private output")
    moov=top[-1][1]
    mvhd=bytearray(child(moov,b"mvhd"))
    require(mvhd[0]==0 and struct.unpack_from(">I",mvhd,12)[0]==scale,"movie scale")
    def ticks(n):
        require(n*scale%48000==0,"exact ticks")
        return n*scale//48000
    struct.pack_into(">I",mvhd,16,ticks(max(192000,offset+191488)))
    moov=replace(moov,b"mvhd",bytes(mvhd))
    result=[]
    count=0
    for kind,p in boxes(moov):
        if kind==b"trak" and child(child(p,b"mdia"),b"hdlr")[8:12]==b"soun":
            count+=1
            mdia=child(p,b"mdia")
            mdhd=child(mdia,b"mdhd")
            require(mdhd[0]==0 and struct.unpack_from(">II",mdhd,12)==(48000,192512),"audio media span")
            tbl=child(child(mdia,b"minf"),b"stbl")
            require(child(tbl,b"sgpd")==bytes.fromhex("01000000726f6c6c0000000200000001ffff"),"existing roll -1")
            require(child(tbl,b"sbgp")==bytes.fromhex("00000000726f6c6c00000001000000bc00000001"),"existing roll census")
            tkhd=bytearray(child(p,b"tkhd"))
            require(tkhd[0]==0,"track version")
            struct.pack_into(">I",tkhd,20,ticks(offset+191488))
            p=replace(p,b"tkhd",bytes(tkhd))
            entries=([(ticks(offset),-1)] if offset else [])+[(ticks(191488),1024)]
            edits=b"\0"*4+struct.pack(">I",len(entries))+b"".join(struct.pack(">IiI",d,t,65536) for d,t in entries)
            p=replace(p,b"edts",box(b"elst",edits))
        result.append(box(kind,p))
    require(count==1,"audio track")
    with out.open("xb") as f:
        f.write(b"".join(box(k,p) for k,p in top[:-1])+box(b"moov",b"".join(result)))
    require(child(out.read_bytes(),b"mdat")==child(data,b"mdat"),"mdat unchanged")

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-aac-two-edit-"),"private fixture path")
    for exe,v in ((a.ff7,"7.1.1"),(a.fp7,"7.1.1"),(a.ff9,"9.1"),(a.fp9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(v),"version")
    command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i","anoisesrc=sample_rate=48000:amplitude=0.3:seed=42","-t","5","-ac","1","-c:a","aac","-b:a","192k","-f","adts","source.aac")
    frames,payload=adts(Path("source.aac").read_bytes())
    require(len(frames)>=197,"source census")
    Path("part.aac").write_bytes(b"".join(frames[9:197]))
    hashes=[sha(x) for x in payload[9:197]]
    cases=[]
    for scale in (3000,48000):
        base=Path(f"base-{scale}.mp4")
        command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i","testsrc2=size=160x90:rate=15:duration=4","-f","aac","-i","part.aac","-map","0:v","-map","1:a","-c:v","libx264","-tune","zerolatency","-c:a","copy","-use_editlist","1","-movie_timescale",scale,base)
        for offset in (0,512,1024):
            out=Path(f"fixture-{scale}-{offset}.mp4")
            fixture(base,out,scale,offset)
            for ff,fp,v in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
                expected=pcm(ff,"source.aac",True)[10*1024*2:197*1024*2]
                require(len(expected)==191488*2,"reference length")
                raw=probe(fp,out,True)
                require(raw["hashes"]==hashes,"ordered AAC identity")
                actual=probe(fp,out)
                b=pcm(ff,out)
                command(ff,"-nostdin","-v","error","-xerror","-i",out,"-map","0:v:0","-f","null","-")
                ok=actual["start"]==str(offset) and b==expected
                row=dict(decoder=v,movie_timescale=scale,intended_offset=offset,presented_offset=actual["start"],samples=len(b)//2,expected_samples=len(expected)//2,exact_pcm=int(b==expected),side_data=actual["side_data"],encoded_identity=1,mdat_identity=1,video_decode=1,strict_case_pass=int(ok),publication=0)
                print("C545D_AAC_TWO_EDIT_RESULT,"+json.dumps(row),flush=True)
                cases.append(row)
    require(len(cases)==12,"complete matrix")
    print("C545D_AAC_TWO_EDIT_COMPLETE,"+json.dumps(dict(cases=12,strict_case_passes=sum(r["strict_case_pass"] for r in cases),normal_av_pass=0,publication=0,release_HOLD=1)),flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
