"""Independent evidence for one scoped prefix refusal, not normal PCM qualification."""
import argparse
import json
import os
from pathlib import Path
from c545d_split_qtmux_handoff_ci import adts, pcm, probe, check_roll
from c545d_aac_offset_compare_ci import command, require, sha

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-prefix-preserve-"),"fixture path")
    for exe,version in ((a.ff7,"7.1.1"),(a.fp7,"7.1.1"),(a.ff9,"9.1"),(a.fp9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(version),"decoder version")
    command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i","anoisesrc=sample_rate=48000:amplitude=0.3:seed=44","-t","9","-ac","1","-c:a","aac","-b:a","192k","-f","adts","full-source.aac")
    frames,p=adts(Path("full-source.aac").read_bytes())
    require(len(p)>=375,"source census")
    Path("source.aac").write_bytes(b"".join(frames[:375]))
    for i in range(375):
        with open(f"au-{i:03d}.bin","xb") as f:
            f.write(p[i])
    import subprocess
    run=subprocess.run([a.mux],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=90,check=False)
    out=run.stdout.decode(errors="replace")
    print(out,flush=True)
    require(run.returncode==0 and "C545D_PREFIX_PRESERVE_EOS,opened=2,closed=2,refused=1" in out,"actual EOS and refusal")
    parts=sorted(root.glob("part-*.mp4"))
    require([f.name for f in parts]==["part-00.mp4","part-01.mp4"],"fragment census")
    # No roll group in either file: the second is explicitly unqualified.
    digests=[check_roll(f,True,0,0) for f in parts]
    hashes=[sha(x) for x in p[:375]]
    ref_hash=sha(Path("single.mp4").read_bytes())
    for ff,fp,v in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
        full=probe(fp,"single.mp4",True)
        require(full[0]["audio"]==hashes and len(full[0]["video"])==120,"reference encoded census")
        reference=pcm(ff,"source.aac",True)
        require(len(reference)==375*1024*2 and pcm(ff,"single.mp4")==reference,"continuous reference")
        command(ff,"-nostdin","-v","error","-xerror","-i","single.mp4","-map","0:v:0","-f","null","-")
        for i,f in enumerate(parts):
            begin,end=((0,188),(188,375))[i]
            raw=probe(fp,f,True); presented=probe(fp,f)
            require(raw[0]["audio"]==hashes[begin:end],"original AAC identity, no copied predecessor")
            require(raw[0]["video"]==full[0]["video"][60*i:60*(i+1)],"video identity")
            require(presented[1]==begin*1024-i*192000,"presented A/V offset")
            b=pcm(ff,f); expected=reference[begin*1024*2:end*1024*2]
            command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
            require(sha(f.read_bytes())==digests[i],"closed file immutable")
            exact=b==expected
            if i==0:
                require(exact,"prior normal file strict PCM")
            # Fault file count/content reported, not corrected or declared normal.
            # Encoded retention + decodability is a separate diagnostic.
            print("C545D_PREFIX_PRESERVE_CASE,"+json.dumps(dict(
                decoder=v,fragment=i,original_aus=end-begin,decode_only_aus=0,
                samples=len(b)//2,expected_samples=len(expected)//2,
                exact_pcm=int(exact),encoded_identity=1,video_decode=1,
                fault_associated=int(i==1),normal_av_pass=int(i==0 and exact),
                publication=0)),flush=True)
        require(sha(Path("single.mp4").read_bytes())==ref_hash,"reference unchanged")
    print("C545D_PREFIX_PRESERVE_ENCODED_PASS,files=2,original_aus=375,decoder_cases=4,worker_bound=0,fault_drain_pass=0,normal_av_pass=0,publication=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
