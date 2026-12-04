"""Real native mp4mux candidate readback; no rewriting any generated MP4."""
import os
import argparse
from pathlib import Path
import struct
import json
from c545d_aac_offset_compare_ci import adts, command, pcm, probe, require, sha
from check_c545d_aac_mp4_edits_ci import boxes, child, timescale

def payload(d,b):
    return d[b[1]:b[2]]

def structure(path, scale, offset):
    d=path.read_bytes()
    require(1000<len(d)<8_000_000,"bounded fixture")
    top=(b"root",0,len(d))
    moov=child(d,top,b"moov")
    require(timescale(d,child(d,moov,b"mvhd"))==scale,"movie timescale")
    aud=[]
    for tr in boxes(d,moov[1],moov[2]):
        if tr[0]!=b"trak":
            continue
        md=child(d,tr,b"mdia")
        if payload(d,child(d,md,b"hdlr"))[8:12]==b"soun":
            aud.append((tr,md))
    require(len(aud)==1,"audio track")
    tr,md=aud[0]
    require(timescale(d,child(d,md,b"mdhd"))==48000,"media scale")
    el=payload(d,child(d,child(d,tr,b"edts"),b"elst"))
    entries=([(offset*scale//48000,-1)] if offset else [])+[(191488*scale//48000,1024)]
    expected=b"\0"*4+struct.pack(">I",len(entries))+b"".join(struct.pack(">IiI",n,t,65536) for n,t in entries)
    require(el==expected,"exact native edit list")
    stbl=child(d,child(d,md,b"minf"),b"stbl")
    require(payload(d,child(d,stbl,b"sgpd"))==bytes.fromhex("01000000726f6c6c0000000200000001ffff"),"roll -1")
    require(payload(d,child(d,stbl,b"sbgp"))==bytes.fromhex("00000000726f6c6c00000001000000bc00000001"),"roll census")
    mdhd=payload(d,child(d,md,b"mdhd"))
    tkhd=payload(d,child(d,tr,b"tkhd"))
    require(mdhd[0]==0 and struct.unpack_from(">I",mdhd,16)[0]==192512,"media duration")
    require(tkhd[0]==0 and struct.unpack_from(">I",tkhd,20)[0]==(191488+offset)*scale//48000,"track duration")
    return sha(d)

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-qtmux-preroll-"),"fixture path")
    for exe,v in ((a.ff7,"7.1.1"),(a.fp7,"7.1.1"),(a.ff9,"9.1"),(a.fp9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(v),"version")
    command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i","anoisesrc=sample_rate=48000:amplitude=0.3:seed=42","-t","5","-ac","1","-c:a","aac","-b:a","192k","-f","adts","source.aac")
    _,p=adts(Path("source.aac").read_bytes())
    require(len(p)>=197,"source count")
    for i in range(9,197):
        with open(f"packet-{i:03d}.bin","xb") as f:
            f.write(p[i])
    def select(mode):
        plugin=Path(os.environ["C545D_QTMUX_"+mode.upper()]).resolve(strict=True)
        os.environ["C545D_QTMUX_EXPECT"]=str(plugin)
        os.environ["GST_PLUGIN_SYSTEM_PATH_1_0"]=str(plugin.parent)
        os.environ["GST_REGISTRY"]=str(root/f"{mode}-registry.bin")
    def mux(mode,name,offset,scale):
        print(command(a.mux,mode,name,offset,scale).decode(errors="replace"),flush=True)
        return Path(name)
    select("stock")
    stock=mux("plain","stock-plain.mp4",512,3000)
    select("candidate")
    ordinary=mux("plain","candidate-plain.mp4",512,3000)
    for ff,fp,v in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
        require(probe(fp,stock,True)==probe(fp,ordinary,True),"unmarked raw regression")
        require(probe(fp,stock)==probe(fp,ordinary),"unmarked presentation regression")
        require(pcm(ff,stock)==pcm(ff,ordinary),"unmarked PCM regression")
        for f in (stock,ordinary):
            command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
        print(f"C545D_QTMUX_UNMARKED_PASS,decoder={v},publication=0",flush=True)
    count=0
    for scale in (3000,48000):
        for offset in (0,512,1024):
            f=mux("marked",f"marked-{scale}-{offset}.mp4",offset,scale)
            digest=structure(f,scale,offset)
            for ff,fp,v in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
                expected=pcm(ff,"source.aac",True)[10*1024*2:197*1024*2]
                raw=probe(fp,f,True); result=probe(fp,f)
                b=pcm(ff,f)
                require(raw["hashes"]==[sha(x) for x in p[9:197]],"ordered payload identity")
                require(result["start"]==str(offset) and len(expected)==191488*2 and b==expected,"strict actual playback")
                command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
                require(sha(f.read_bytes())==digest,"readback changed media")
                count+=1
                print("C545D_QTMUX_PREROLL_CASE_PASS,"+json.dumps(dict(decoder=v,scale=scale,offset=offset,samples=len(b)//2,exact_pcm=1,encoded_identity=1,publication=0)),flush=True)
    require(count==12,"matrix census")
    print("C545D_QTMUX_PREROLL_LIVE_PASS,cases=12,unmarked_controls=2,splitmux_bound=0,normal_av_pass=0,publication=0",flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
