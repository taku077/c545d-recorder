"""Check independent closed files after two same-object restarts and one refusal."""
import os
import argparse
import subprocess
from pathlib import Path
from c545d_split_qtmux_handoff_ci import adts, pcm, probe, check_roll
from c545d_aac_offset_compare_ci import command, require, sha

def main(a):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted" and os.environ.get("RUNNER_OS")=="Windows","hosted only")
    root=Path.cwd().resolve()
    require(root.parent==Path(os.environ["RUNNER_TEMP"]).resolve() and root.name.startswith("c545d-split-lifecycle-"),"fixture path")
    for exe,version in ((a.ff7,"7.1.1"),(a.fp7,"7.1.1"),(a.ff9,"9.1"),(a.fp9,"9.1")):
        require(command(exe,"-version").splitlines()[0].decode().split()[2].startswith(version),"decoder version")
    source=[]
    for epoch in range(3):
        path=Path(f"input-{epoch}.aac")
        command(a.ff7,"-nostdin","-v","error","-f","lavfi","-i",
                f"anoisesrc=sample_rate=48000:amplitude=0.3:seed={42+epoch}",
                "-t","9","-ac","1","-c:a","aac","-b:a","192k","-f","adts",path)
        frames,p=adts(path.read_bytes())
        require(len(p)>=375,"source census")
        path.write_bytes(b"".join(frames[:375]))
        source.append([sha(x) for x in p[:375]])
        for i in range(375):
            with open(f"au-{epoch}-{i:03d}.bin","xb") as f:
                f.write(p[i])
    require(len({row[187] for row in source})==3,"distinct predecessor identity")
    # Preserve evidence even on non-zero exit or timeout; do not relax gates.
    result=subprocess.run([str(a.mux)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=90,check=False)
    output=result.stdout.decode(errors="replace")
    print(output,flush=True)
    require(result.returncode==0,f"lifecycle executable exit {result.returncode}")
    for epoch in range(3):
        require(f"C545D_SPLIT_LIFECYCLE,epoch={epoch}," in output,"observed lifecycle")
    cases=0
    for epoch in range(3):
        parts=[Path(f"epoch-{epoch}-part-{i:02d}.mp4") for i in range(1 if epoch==2 else 2)]
        bounds=[0,188,375]
        digests=[check_roll(f,i==0,bounds[i+1]-bounds[i],bounds[i]*1024-i*192000)
                 for i,f in enumerate(parts)]
        for ff,fp,version in ((a.ff7,a.fp7,"7.1.1"),(a.ff9,a.fp9,"9.1")):
            ref=pcm(ff,f"input-{epoch}.aac",True)
            require(len(ref)==375*1024*2,"reference PCM length")
            if epoch<2:
                single=Path(f"epoch-{epoch}-single.mp4")
                full=probe(fp,single,True)
                require(full[0]["audio"]==source[epoch] and len(full[0]["video"])==120,"reference packet census")
                require(pcm(ff,single)==ref,"reference PCM")
                command(ff,"-nostdin","-v","error","-xerror","-i",single,"-map","0:v:0","-f","null","-")
            for i,f in enumerate(parts):
                begin,end=bounds[i:i+2]
                raw=probe(fp,f,True)
                require(raw[0]["audio"]==source[epoch][(begin-1 if i else begin):end],"same epoch original ownership")
                require(len(raw[0]["video"])==60,"video census")
                if epoch<2:
                    require(raw[0]["video"]==full[0]["video"][60*i:60*(i+1)],"video identity")
                require(probe(fp,f)[1]==begin*1024-i*192000,"presented offset")
                require(pcm(ff,f)==ref[begin*1024*2:end*1024*2],"exact independent PCM")
                command(ff,"-nostdin","-v","error","-xerror","-i",f,"-map","0:v:0","-f","null","-")
                require(sha(f.read_bytes())==digests[i],"immutable closed file")
                cases+=1
                print(f"C545D_SPLIT_LIFECYCLE_CLOSED_PASS,epoch={epoch},fragment={i},decoder={version}",flush=True)
    require(cases==10,"closed file census")
    print("C545D_SPLIT_LIFECYCLE_PASS,closed_cases=10,normal_epochs=2,refusal=1,fault_drain_pass=0,publication=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    for k in ("ff7","fp7","ff9","fp9","mux"):
        p.add_argument("--"+k,required=True)
    main(p.parse_args())
