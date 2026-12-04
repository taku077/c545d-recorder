"""Bounded raw AAC decoder-state diagnostic, not a product or MP4 acceptance test."""
import argparse
import array
import json
import os
from pathlib import Path
from c545d_split_qtmux_handoff_ci import adts, pcm
from c545d_aac_offset_compare_ci import command, require, sha

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-pns-"),"private fixture")
    for exe,v in ((a.ff7,"7.1.1"),(a.ff9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(v),"decoder version")
    # One identical 8k mono PCM input for both settings. No actual recordings.
    command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i",
            "anoisesrc=sample_rate=8000:amplitude=0.3:seed=42",
            "-t","8","-ac","1","-c:a","pcm_s16le","-f","s16le","input.pcm")
    original=Path("input.pcm").read_bytes()
    require(len(original)==128000,"source samples")
    count=0
    for mode,option in (("default",[]),("off",["aac-pns=false"])):
        name=mode+".aac"
        command(a.launch,"-q","filesrc","location=input.pcm","!",
                "rawaudioparse","pcm-format=s16le","sample-rate=8000","num-channels=1","!",
                "audioresample","!","audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1",
                "!","audioconvert","!","avenc_aac","bitrate=192000","aac-coder=twoloop",
                *option,"!","aacparse","!","audio/mpeg,mpegversion=4,stream-format=adts",
                "!","filesink","location="+name)
        require(Path("input.pcm").read_bytes()==original,"source immutable")
        frames,_=adts(Path(name).read_bytes())
        require(300<len(frames)<400,"encoded packet census")
        # Well before terminal AU; excludes container edit/duration handling.
        for ff,v in ((a.ff7,"7.1.1"),(a.ff9,"9.1")):
            full=pcm(ff,name,True)
            require(len(full)==len(frames)*1024*2,"full raw decode")
            for start in (100,188):
                end=start+60
                for pre in (0,1):
                    part=Path(f"{mode}-{start}-{pre}.aac")
                    data=b"".join(frames[start-pre:end])
                    if part.exists():
                        require(part.read_bytes()==data,"same decoder input")
                    else:
                        part.write_bytes(data)
                    actual=pcm(ff,part,True)
                    require(len(actual)==(60+pre)*1024*2,"raw packet decode count")
                    # Diagnostic comparison of corresponding intervals only.
                    # This is NOT a presentation acceptance or file repair.
                    actual=array.array("h",actual[pre*1024*2:])
                    expect=array.array("h",full[start*1024*2:end*1024*2])
                    require(len(actual)==len(expect)==60*1024,"comparison census")
                    diff=[i for i,(x,y) in enumerate(zip(actual,expect)) if x!=y]
                    row=dict(mode=mode,decoder=v,start_au=start,predecessors=pre,
                             samples=len(actual),different=len(diff),
                             differences_after_first_au=sum(i>=1024 for i in diff),
                             first_difference=diff[0] if diff else None,
                             last_difference=diff[-1] if diff else None,
                             source_pcm_sha256=sha(original),publication=0)
                    print("C545D_PNS_DISCRIMINATOR_CASE,"+json.dumps(row),flush=True)
                    count+=1
    require(count==16,"complete comparison")
    print("C545D_PNS_DISCRIMINATOR_COMPLETE,cases=16,normal_av_pass=0,publication=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("launch","ff7","ff9"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
