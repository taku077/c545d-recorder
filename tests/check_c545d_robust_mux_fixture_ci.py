"""Four-arm corrected active-mux normal EOS/split regression; fault evidence retained separately."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import uuid
from check_c545d_tcp_fragment_diagnostic_ci import diagnose, inspect_boxes

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):
        raise RuntimeError("Hosted only")
    sdk,exe=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    results={}
    for fault,split in ((0,0),(0,1)):
        for robust in (0,1):
            stage=root/("c545d-ci-production-mirror-"+uuid.uuid4().hex)
            stage.mkdir()
            try:
                (stage/".c545d-ci-owned").write_text("CI_MIRROR_ONLY_NOT_FOR_EXECUTION")
                out=stage/"private-output"
                out.mkdir()
                p=subprocess.run([str(exe),str(robust),str(fault),str(split)],cwd=out,
                                 capture_output=True,text=True,timeout=55)
                print(f"C545D_ROBUST_CASE,robust={robust},fault={fault},split={split},rc={p.returncode}",flush=True)
                for row in p.stdout.splitlines():
                    if row.startswith(("C545D_ROBUST_RUN,","C545D_ROBUST_ACTIVE,","C545D_ROBUST_FINAL_ACTIVE,")):
                        print(row,flush=True)
                if (p.returncode or p.stdout.count("C545D_ROBUST_RUN,")!=1 or
                    p.stdout.count("C545D_ROBUST_ACTIVE,")!=1 or
                    p.stdout.count("C545D_ROBUST_FINAL_ACTIVE,same=1,")!=1):
                    raise RuntimeError("Active mux configuration/identity failed")
                if robust and (f"C545D_ROBUST_ACTIVE,robust=1,split={split},actual_child=1,update_ns=1000000000,reserve_ns={(4 if split else 3600)*1000000000}" not in p.stdout or
                               "C545D_ROBUST_FINAL_ACTIVE,same=1,update_ns=1000000000" not in p.stdout):
                    raise RuntimeError("Synthetic source error/EOS gate failed")
                files=sorted(out.glob("record-*.mp4"))
                if not files or len(files)>4:
                    raise RuntimeError("Unexpected fragment count")
                qualified=0;video=0;audio=0;size=0
                for i,media in enumerate(files):
                    print(f"C545D_ROBUST_FRAGMENT,index={i}",flush=True)
                    flags,counts=diagnose(sdk,stage,media,1)
                    layout,boxes=inspect_boxes(media)
                    v,a=counts["video"],counts["audio"]
                    good=bool(layout and boxes[b"moov"] and all(flags.values()) and
                              v[0]==0 and a[0]==0 and v[1]==1 and a[1]==1 and v[2]>0 and a[2]>0)
                    qualified+=int(good);video+=v[2];audio+=a[2];size+=media.stat().st_size
                results[(robust,fault,split)]=(len(files),qualified,video,audio,size)
                print(f"C545D_ROBUST_RESULT,robust={robust},fault={fault},split={split},files={len(files)},qualified={qualified},video_frames={video},audio_samples={audio},bytes={size}",flush=True)
            finally:
                shutil.rmtree(stage)
    failures=0
    for split in (0,1):
        baseline=results[(0,0,split)];candidate=results[(1,0,split)]
        # Require normal output and same fragment count. Quantify decoded
        # coverage independently; live scheduling can drop raw frames.
        ok=(baseline[0]==candidate[0] and baseline[0]==baseline[1] and
            candidate[0]==candidate[1] and baseline[0]==(3 if split else 1)
            and baseline[2]>=145 and candidate[2]>=145
            and baseline[3]>=470000 and candidate[3]>=470000)
        failures+=int(not ok)
        print(f"C545D_ROBUST_NORMAL_COMPARE,split={split},qualified={int(ok)},extra_bytes={candidate[4]-baseline[4]},video_delta={candidate[2]-baseline[2]},audio_delta={candidate[3]-baseline[3]}",flush=True)
    if failures:
        raise RuntimeError("Robust candidate fixture gate failed")
    print("C545D_ROBUST_NORMAL_REGRESSION_PASS,arms=4,actual_mux_verified=1,actual_rtsp=0,real_hourly_split=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    main()
