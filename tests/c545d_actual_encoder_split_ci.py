"""Independent readback of actual AAC encoder + B-frame split candidate."""
import argparse
import os
import json
import re
import struct
import subprocess
from pathlib import Path
from c545d_split_qtmux_handoff_ci import probe, pcm, payload
from c545d_aac_offset_compare_ci import command, require, sha
from check_c545d_aac_mp4_edits_ci import boxes, child, timescale

def ticks(ns):
    return (ns*48000+500000000)//1000000000

def native_audio(path, count, offset, duration, prefix):
    d=path.read_bytes()
    require(1000<len(d)<32_000_000,"bounded file")
    moov=child(d,(b"root",0,len(d)),b"moov")
    require(timescale(d,child(d,moov,b"mvhd"))==48000,"movie scale")
    tracks=[]
    for tr in boxes(d,moov[1],moov[2]):
        if tr[0]!=b"trak": continue
        md=child(d,tr,b"mdia")
        if payload(d,child(d,md,b"hdlr"))[8:12]==b"soun": tracks.append((tr,md))
    require(len(tracks)==1,"audio track")
    tr,md=tracks[0]
    stbl=child(d,child(d,md,b"minf"),b"stbl")
    mdhd=payload(d,child(d,md,b"mdhd"))
    require(mdhd[0]==0 and struct.unpack_from(">II",mdhd,12)==(48000,duration+1024*prefix),"native media duration")
    if prefix:
        require(payload(d,child(d,stbl,b"sgpd"))==bytes.fromhex("01000000726f6c6c0000000200000001ffff"),"roll")
        require(payload(d,child(d,stbl,b"sbgp"))==bytes.fromhex("00000000726f6c6c00000001")+struct.pack(">II",count+1,1),"roll count")
        entries=([(offset,-1)] if offset else [])+[(duration,1024)]
        require(payload(d,child(d,child(d,tr,b"edts"),b"elst"))==b"\0"*4+struct.pack(">I",len(entries))+b"".join(struct.pack(">IiI",n,t,65536) for n,t in entries),"native edits")
    else:
        require(not any(b[0] in (b"sgpd",b"sbgp") for b in boxes(d,stbl[1],stbl[2])),"no prefix")
    return sha(d)

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-actual-encoder-"),"private fixture")
    for exe,v in ((a.ff7,"7.1.1"),(a.fp7,"7.1.1"),(a.ff9,"9.1"),(a.fp9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(v),"version")
    run=subprocess.run([a.mux],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=90,check=False)
    out=run.stdout.decode(errors="replace")
    print(out,flush=True)
    require(run.returncode==0 and "C545D_ACTUAL_ENCODER_SPLIT_EOS,opened=2,closed=2" in out,"actual split EOS")
    rows=[(int(p),int(d),int(t),h) for p,d,t,h in re.findall(r"C545D_ENCODER_AU,pts=(\d+),dts=(\d+),duration=(\d+),sha256=([0-9a-f]{64})",out)]
    require(360<len(rows)<400,"encoder observed AU census")
    origin=rows[0][0]
    require(origin==123456789,"non-grid start preserved at encoder")
    require(all(p==d and abs((p-origin)*48000-i*1024*1000000000)<=48000 for i,(p,d,t,h) in enumerate(rows)),"relative time evidence")
    ds=[ticks(t) for p,d,t,h in rows]
    require(all(n==1024 for n in ds[:-1]) and 0<ds[-1]<1024,"real terminal partial AU")
    hashes=[h for p,d,t,h in rows]
    # Expected cut follows known 4s video GOP boundary and original AAC time.
    cut=next(i for i,r in enumerate(rows) if r[0]-origin>=4000000000)
    require(cut==188,"split boundary")
    bounds=[0,cut,len(rows)]
    offsets=[0,ticks(rows[cut][0]-origin-4000000000)]
    parts=sorted(root.glob("part-*.mp4"))
    require([f.name for f in parts]==["part-00.mp4","part-01.mp4"],"file inventory")
    digests=[native_audio(f,bounds[i+1]-bounds[i],offsets[i],sum(ds[bounds[i]:bounds[i+1]]),i) for i,f in enumerate(parts)]
    reference=Path("single.mp4")
    refhash=native_audio(reference,len(rows),0,sum(ds),0)
    all_ok=True
    for ff,fp,v in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
        full=probe(fp,reference,True)
        require(full[0]["audio"]==hashes and len(full[0]["video"])==120,"original encoder payloads in reference")
        require(probe(fp,reference)[1]==0,"reference AV start")
        whole=pcm(ff,reference)
        command(ff,"-nostdin","-v","error","-xerror","-i",reference,"-map","0:v:0","-f","null","-")
        joined=b""
        for i,f in enumerate(parts):
            lo,hi=bounds[i:i+2]
            raw=probe(fp,f,True)
            require(raw[0]["audio"]==hashes[lo-int(i>0):hi],"original AU ownership")
            require(raw[0]["video"]==full[0]["video"][60*i:60*(i+1)],"video encoded identity")
            require(probe(fp,f)[1]==offsets[i],"presented AV offset")
            b=pcm(ff,f)
            joined+=b
            command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
            require(sha(f.read_bytes())==digests[i],"immutable")
            exact=b==whole[lo*1024*2:hi*1024*2]
            print("C545D_ACTUAL_ENCODER_SPLIT_CASE,"+json.dumps(dict(decoder=v,fragment=i,original_aus=hi-lo,valid_samples=sum(ds[lo:hi]),decoded_samples=len(b)//2,exact_pcm=int(exact),encoded_identity=1,offset_samples=offsets[i],publication=0)),flush=True)
            all_ok &= exact and len(b)//2==sum(ds[lo:hi])
        all_ok &= joined==whole and len(whole)//2==sum(ds)
        require(sha(reference.read_bytes())==refhash,"reference immutable")
    print(f"C545D_ACTUAL_ENCODER_SPLIT_RESULT,original_aus={len(rows)},terminal_samples={ds[-1]},strict_pcm_pass={int(all_ok)},worker_bound=0,normal_av_pass=0,publication=0,release_HOLD=1",flush=True)
    require(all_ok,"strict decoder sample count and PCM")

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
