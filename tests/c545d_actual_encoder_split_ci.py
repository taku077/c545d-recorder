"""Independent readback of actual AAC encoder + B-frame split candidate."""
import argparse
import array
import math
import os
import json
import re
import struct
import subprocess
from pathlib import Path
from c545d_split_qtmux_handoff_ci import probe, pcm, payload, adts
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

def packet_edges(p):
    rows=p[3]["audio"]
    require(len(rows)>0,"audio packet census")
    keys=("pts","dts","duration","flags","side_data_list")
    return dict(first={k:rows[0].get(k) for k in keys},
                last={k:rows[-1].get(k) for k in keys},
                side_data=[dict(index=i,pts=r.get("pts"),side_data=r["side_data_list"])
                           for i,r in enumerate(rows) if r.get("side_data_list")],
                stream_duration_ts=p[2]["audio"].get("duration_ts"),
                stream_start_pts=p[2]["audio"].get("start_pts"))

def check_presentation(p, hashes, durations, offset, prefix, version):
    # The AAC pre-roll is decode-only; the valid interval is not shortened.
    rows=p[3]["audio"]
    stream=p[2]["audio"]
    require(stream["time_base"]=="1/48000","audio time base")
    require(p[0]["audio"]==hashes and len(rows)==len(durations)+prefix,
            "presented packet identity/census")
    require(int(stream["start_pts"])==offset and
            int(stream["duration_ts"])==offset+sum(durations),"presented track interval")
    expected_durations=[1024]*prefix+durations
    pos=offset-1024*prefix
    for i,(row,n) in enumerate(zip(rows,expected_durations)):
        require(int(row["pts"])==pos and int(row["dts"])==pos and
                int(row["duration"])==n,"presented packet timing")
        skip=1024 if prefix and i==0 else 0
        discard=(1024-n) if version=="9.1" and i==len(rows)-1 else 0
        side=row.get("side_data_list",[])
        require(len(side)==int(bool(skip or discard)),"skip/padding side data census")
        if side:
            require(side[0]["side_data_type"]=="Skip Samples" and
                    int(side[0]["skip_samples"])==skip and
                    int(side[0]["discard_padding"])==discard,"exact skip/padding")
        pos+=n
    require(pos==offset+sum(durations),"presentation end")

def check_local_decode(ordinary,raw,prefix,valid,extra):
    # Compare ALL untrimmed decoded output, including any documented legacy
    # terminal padding, against the same AU window and decoder history.
    # Do not normalize the media, tolerate arbitrary differences or hide gaps.
    require(len(ordinary)==2*(valid+extra),"exact decoder-specific output count")
    require(ordinary==raw[2*prefix:2*(prefix+valid+extra)],
            "same-payload independent decode identity")

def extract_original_aac(ff, path, out, expected_hashes):
    # Diagnostic copy in disposable synthetic CI directory only.
    # Ignore presentation edits solely to inventory all stored access units.
    # Never use this path as ordinary playback acceptance.
    require(not out.exists(), "raw diagnostic output already exists")
    command(ff,"-nostdin","-v","error","-xerror","-ignore_editlist","1",
            "-i",path,"-map","0:a:0","-c:a","copy","-f","adts",out)
    data=out.read_bytes()
    require(0<len(data)<2_000_000,"raw diagnostic bound")
    frames,payloads=adts(data)
    require([sha(p) for p in payloads]==expected_hashes,"raw extraction exact AU identity")
    return len(frames)

def metrics(a,b):
    x=array.array("h",a)
    y=array.array("h",b)
    require(len(x)==len(y) and len(x)>0,"diagnostic interval census")
    err=[u-v for u,v in zip(x,y)]
    se=sum(e*e for e in err)
    sy=sum(v*v for v in y)
    return dict(samples=len(x),different=sum(e!=0 for e in err),
                rms_error=math.sqrt(se/len(x)),
                reference_rms=math.sqrt(sy/len(y)),
                peak_error=max(abs(e) for e in err),
                snr_db=(10*math.log10(sy/se) if se and sy else None),
                exact=int(se==0))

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
    # Compare container and raw decode of precisely the SAME encoded audio.
    # No source re-encoding, no changed encoder settings, no MP4 rewriting.
    raw_ref=Path("diagnostic-single.aac")
    raw_parts=[Path(f"diagnostic-part-{i}.aac") for i in range(2)]
    require(extract_original_aac(a.ff7,reference,raw_ref,hashes)==len(rows),"raw reference packet count")
    for i,f in enumerate(parts):
        lo,hi=bounds[i:i+2]
        require(extract_original_aac(a.ff7,f,raw_parts[i],hashes[lo-int(i>0):hi])
                ==hi-lo+int(i>0),"raw fragment packet count")
    raw_digests=[sha(f.read_bytes()) for f in [raw_ref,*raw_parts]]
    all_ok=True
    for ff,fp,v in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
        full=probe(fp,reference,True)
        require(full[0]["audio"]==hashes and len(full[0]["video"])==120,"original encoder payloads in reference")
        ref_presented=probe(fp,reference)
        require(ref_presented[1]==0,"reference AV start")
        check_presentation(ref_presented,hashes,ds,0,0,v)
        whole=pcm(ff,reference)
        raw_whole=pcm(ff,raw_ref,True)
        require(len(raw_whole)==len(rows)*1024*2,"raw reference decode census")
        require(len(whole)>=sum(ds)*2,"ordinary reference covers valid interval")
        # FFmpeg 7.1.1 exposes terminal AAC padding in both reference and split.
        # 9.1 respects the final partial duration. No new generic tolerance.
        tail_extra=(1024-ds[-1]) if v=="7.1.1" else 0
        check_local_decode(whole,raw_whole,0,sum(ds),tail_extra)
        print("C545D_AAC_STATE_REFERENCE,"+json.dumps(dict(
            decoder=v,comparison=metrics(whole[:sum(ds)*2],raw_whole[:sum(ds)*2]),
            raw_samples=len(raw_whole)//2,ordinary_samples=len(whole)//2,
            publication=0)),flush=True)
        print("C545D_ACTUAL_ENCODER_REFERENCE,"+json.dumps(dict(
            decoder=v,valid_samples=sum(ds),decoded_samples=len(whole)//2,
            duration_delta=len(whole)//2-sum(ds),
            edges=packet_edges(ref_presented),publication=0)),flush=True)
        command(ff,"-nostdin","-v","error","-xerror","-i",reference,"-map","0:v:0","-f","null","-")
        joined=b""
        for i,f in enumerate(parts):
            lo,hi=bounds[i:i+2]
            raw=probe(fp,f,True)
            require(raw[0]["audio"]==hashes[lo-int(i>0):hi],"original AU ownership")
            require(raw[0]["video"]==full[0]["video"][60*i:60*(i+1)],"video encoded identity")
            presented=probe(fp,f)
            require(presented[1]==offsets[i],"presented AV offset")
            check_presentation(presented,hashes[lo-int(i>0):hi],ds[lo:hi],offsets[i],int(i>0),v)
            b=pcm(ff,f)
            joined+=b
            command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
            require(sha(f.read_bytes())==digests[i],"immutable")
            # Reference coordinates come from observed original AU durations.
            # Report historical continuous-waveform equality separately.
            # Untrimmed local output and exact presentation remain gated.
            valid=sum(ds[lo:hi])
            start=sum(ds[:lo])
            expected=whole[start*2:(start+valid)*2]
            actual=array.array("h",b)
            target=array.array("h",expected)
            common=min(len(actual),len(target))
            diff=[k for k,(x,y) in enumerate(zip(actual,target)) if x!=y]
            exact=len(target)==valid and len(actual)==valid and b==expected
            legacy_exact=b==whole[lo*1024*2:hi*1024*2]
            raw_part=pcm(ff,raw_parts[i],True)
            prefix=int(i>0)*1024
            require(len(raw_part)==(hi-lo+int(i>0))*1024*2,"raw fragment decode census")
            require(len(b)>=valid*2 and len(expected)==valid*2,"ordinary fragment covers valid interval")
            # Diagnostic valid intervals; acceptance below compares the entire
            # untrimmed candidate against the independently decoded same AU window.
            raw_window=raw_part[prefix*2:(prefix+valid)*2]
            raw_target=raw_whole[start*2:(start+valid)*2]
            ordinary_window=b[:valid*2]
            raw_compare=metrics(raw_window,raw_target)
            ordinary_compare=metrics(ordinary_window,expected)
            check_local_decode(b,raw_part,prefix,valid,tail_extra if hi==len(rows) else 0)
            require(raw_whole[start*2:(start+valid)*2]==expected,"same-history reference identity")
            print("C545D_AAC_STATE_CASE,"+json.dumps(dict(
                decoder=v,fragment=i,raw_vs_continuous=raw_compare,
                ordinary_vs_continuous=ordinary_compare,
                raw_vs_ordinary=metrics(raw_window,ordinary_window),
                raw_ref_vs_ordinary_ref=metrics(raw_target,expected),
                same_error_vector=int(all(
                    (u-v)==(w-z) for u,v,w,z in zip(
                        array.array("h",raw_window),array.array("h",raw_target),
                        array.array("h",ordinary_window),array.array("h",expected)))),
                raw_packet_identity=1,publication=0)),flush=True)
            print("C545D_ACTUAL_ENCODER_SPLIT_CASE,"+json.dumps(dict(
                decoder=v,fragment=i,original_aus=hi-lo,valid_samples=valid,
                decoded_samples=len(actual),reference_valid_samples=len(target),
                common_samples=common,common_differences=len(diff),
                first_difference=diff[0] if diff else None,
                last_difference=diff[-1] if diff else None,
                extra_samples=max(0,len(actual)-valid),
                missing_samples=max(0,valid-len(actual)),
                exact_pcm=int(exact),legacy_exact_pcm=int(legacy_exact),
                encoded_identity=1,offset_samples=offsets[i],
                edges=packet_edges(presented),publication=0)),flush=True)
            all_ok &= exact and legacy_exact and len(b)//2==valid
        all_ok &= joined==whole and len(whole)//2==sum(ds)
        require(len(joined)==len(whole),"aggregate decoded sample census")
        require(sha(reference.read_bytes())==refhash,"reference immutable")
        require([sha(f.read_bytes()) for f in [raw_ref,*raw_parts]]==raw_digests,"raw diagnostic inputs immutable")
    print(f"C545D_ACTUAL_ENCODER_SPLIT_RESULT,original_aus={len(rows)},terminal_samples={ds[-1]},strict_pcm_pass={int(all_ok)},worker_bound=0,normal_av_pass=0,publication=0,release_HOLD=1",flush=True)
    print("C545D_AAC_STATE_DIAGNOSTIC_COMPLETE,cases=4,strict_gate_unchanged=0,publication=0,release_HOLD=1",flush=True)
    print("C545D_ACTUAL_ENCODER_LOCAL_READBACK_PASS,original_au_identity=1,presentation_timing=1,same_history_pcm=1,decoder_specific_count=1,worker_bound=0,normal_av_pass=0,publication=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
