"""Strict independent readback of real synchronous splitmux outputs, CI only."""
import argparse
import json
import os
from fractions import Fraction
from pathlib import Path
import struct
from c545d_aac_offset_compare_ci import command, require, sha

def adts(data):
    frames,payloads=[],[]
    pos=0
    while pos<len(data):
        h=data[pos:pos+7]
        require(len(h)==7 and h[0]==255 and (h[1]&0xf6)==0xf0,"ADTS sync")
        require((h[2]>>6)==1 and ((h[2]>>2)&15)==3 and (((h[2]&1)<<2)|(h[3]>>6))==1 and (h[6]&3)==0,"AAC LC mono 48k")
        n=((h[3]&3)<<11)|(h[4]<<3)|(h[5]>>5)
        head=7 if h[1]&1 else 9
        require(head<n<=len(data)-pos and len(frames)<700,"ADTS bounds")
        frames.append(data[pos:pos+n])
        payloads.append(data[pos+head:pos+n])
        pos+=n
    return frames,payloads

def pcm(ff,path,raw_aac=False):
    args=[ff,"-nostdin","-v","error","-xerror"]
    if raw_aac:
        args+=["-f","aac"]
    b=command(*args,"-i",path,"-map","0:a:0","-c:a","pcm_s16le","-f","s16le","-")
    require(0<len(b)<=1_500_000 and len(b)%2==0,"PCM bound")
    return b
from check_c545d_aac_mp4_edits_ci import boxes, child, timescale

def probe(exe,path,raw=False):
    args=[exe,"-v","error"]
    if raw:
        args+=["-ignore_editlist","1"]
    data=json.loads(command(*args,"-show_streams","-show_packets",
                            "-show_data_hash","sha256","-of","json",path))
    streams={}
    for s in data["streams"]:
        k=s["codec_type"]
        require(k in ("audio","video") and k not in streams,"stream census")
        streams[k]=s
    require(set(streams)=={"audio","video"},"two tracks")
    a,v=streams["audio"],streams["video"]
    require(a["codec_name"]=="aac" and a["sample_rate"]=="48000" and
            a["channels"]==1 and v["codec_name"]=="h264","track caps")
    packets={k:[p for p in data["packets"] if p["stream_index"]==s["index"]]
             for k,s in streams.items()}
    require(len(packets["audio"])<=565 and len(packets["video"])<=180,"packet bounds")
    require(len(data["packets"])==sum(map(len,packets.values())),"packet census")
    hashes={k:[p["data_hash"].removeprefix("SHA256:").lower() for p in rows]
            for k,rows in packets.items()}
    require(all(len(h)==64 for rows in hashes.values() for h in rows),"hash shape")
    start=(int(a["start_pts"])*Fraction(a["time_base"])-
           int(v["start_pts"])*Fraction(v["time_base"]))*48000
    return hashes,start,streams,packets

def payload(d,b):
    return d[b[1]:b[2]]

def check_roll(path,first,count,offset):
    d=path.read_bytes()
    require(1000<len(d)<32_000_000,"file bound")
    root=(b"root",0,len(d))
    moov=child(d,root,b"moov")
    require(timescale(d,child(d,moov,b"mvhd"))==48000,"movie timescale")
    audio=[]
    for tr in boxes(d,moov[1],moov[2]):
        if tr[0]!=b"trak":
            continue
        md=child(d,tr,b"mdia")
        if payload(d,child(d,md,b"hdlr"))[8:12]==b"soun":
            audio.append((tr,md))
    require(len(audio)==1,"audio track")
    tr,md=audio[0]
    stbl=child(d,child(d,md,b"minf"),b"stbl")
    roll=[b for b in boxes(d,stbl[1],stbl[2]) if b[0] in (b"sgpd",b"sbgp")]
    if first:
        require(not roll,"no first-fragment prefix")
    else:
        require(len(roll)==2,"roll boxes")
        require(payload(d,child(d,stbl,b"sgpd"))==bytes.fromhex("01000000726f6c6c0000000200000001ffff"),"roll description")
        expected=bytes.fromhex("00000000726f6c6c00000001")+struct.pack(">II",count+1,1)
        require(payload(d,child(d,stbl,b"sbgp"))==expected,"roll sample census")
        el=payload(d,child(d,child(d,tr,b"edts"),b"elst"))
        entries=([(offset,-1)] if offset else [])+[(count*1024,1024)]
        expected=b"\0"*4+struct.pack(">I",len(entries))+b"".join(struct.pack(">IiI",n,t,65536) for n,t in entries)
        require(el==expected,"exact audio edit list")
        mdhd=payload(d,child(d,md,b"mdhd"))
        tkhd=payload(d,child(d,tr,b"tkhd"))
        require(mdhd[0]==0 and struct.unpack_from(">II",mdhd,12)==(48000,(count+1)*1024),"media duration")
        require(tkhd[0]==0 and struct.unpack_from(">I",tkhd,20)[0]==offset+count*1024,"track duration")
    return sha(d)

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-split-handoff-"),"fixture path")
    for exe,version in ((a.ff7,"7.1.1"),(a.fp7,"7.1.1"),(a.ff9,"9.1"),(a.fp9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(version),"decoder version")
    command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i","anoisesrc=sample_rate=48000:amplitude=0.3:seed=42","-t","13","-ac","1","-c:a","aac","-b:a","192k","-f","adts","full-source.aac")
    frames,p=adts(Path("full-source.aac").read_bytes())
    require(len(p)>=563,"source packet census")
    Path("source.aac").write_bytes(b"".join(frames[:563]))
    for i in range(563):
        with open(f"au-{i:03d}.bin","xb") as f:
            f.write(p[i])
    print(command(a.mux).decode(errors="replace"),flush=True)
    parts=sorted(root.glob("part-*.mp4"))
    require([f.name for f in parts]==["part-00.mp4","part-01.mp4","part-02.mp4"],"three actual fragments")
    bounds=[0,188,375,563]
    source_hashes=[sha(x) for x in p[:563]]
    count=0
    # Native output is immutable. Only read, never repair or normalize it.
    digests=[check_roll(f,i==0,bounds[i+1]-bounds[i],
                        bounds[i]*1024-i*192000) for i,f in enumerate(parts)]
    ref_hash=sha(Path("single.mp4").read_bytes())
    for ff,fp,version in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
        raw=probe(fp,"single.mp4",True)
        require(raw[0]["audio"]==source_hashes and len(raw[0]["video"])==180,"unsplit reference packet census")
        require(probe(fp,"single.mp4")[1]==0,"reference start")
        reference=pcm(ff,"source.aac",True)
        require(len(reference)==563*1024*2 and pcm(ff,"single.mp4")==reference,"continuous PCM reference")
        command(ff,"-nostdin","-v","error","-xerror","-i","single.mp4","-map","0:v:0","-f","null","-")
        for i,f in enumerate(parts):
            begin,end=bounds[i:i+2]
            actual=probe(fp,f,True)
            presented=probe(fp,f)
            want=source_hashes[(begin-1 if i else begin):end]
            require(actual[0]["audio"]==want,"exact AAC ownership and order")
            require(actual[0]["video"]==raw[0]["video"][60*i:60*(i+1)],"exact video ownership and order")
            require(presented[1]==begin*1024-i*192000,"presented A/V offset")
            expected=reference[begin*1024*2:end*1024*2]
            require(pcm(ff,f)==expected,"independent fragment PCM")
            command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
            require(sha(f.read_bytes())==digests[i],"fragment immutable")
            count+=1
            print("C545D_SPLIT_HANDOFF_CASE_PASS,"+json.dumps(dict(
                decoder=version,fragment=i,original_aus=end-begin,
                decode_only_aus=int(i>0),offset_samples=begin*1024-i*192000,
                pcm_samples=(end-begin)*1024,encoded_identity=1,exact_pcm=1,publication=0)),flush=True)
        require(sha(Path("single.mp4").read_bytes())==ref_hash,"reference immutable")
    require(count==6,"case census")
    print("C545D_SPLIT_HANDOFF_LIVE_PASS,decoder_cases=6,fragments=3,synthetic_only=1,fault_bound=0,normal_av_pass=0,publication=0",flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
