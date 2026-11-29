"""Qualify fragment diagnostics with known private synthetic media cases."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
from check_c545d_tcp_fragment_diagnostic_ci import diagnose

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):
        raise RuntimeError("Hosted Windows only")
    sdk=Path(sys.argv[1]).resolve(strict=True)
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    import uuid
    stage=root/("c545d-ci-production-mirror-"+uuid.uuid4().hex)
    stage.mkdir()
    try:
        (stage/".c545d-ci-owned").write_text("CI_MIRROR_ONLY_NOT_FOR_EXECUTION")
        out=stage/"private-output"
        out.mkdir()
        gst=sdk/"gst-launch-1.0.exe"
        for name,video,audio,fps in (("both",True,True,15),("video_only",True,False,15),
                                     ("audio_only",False,True,15),("fps_mismatch",True,True,10)):
            media=out/(name+".mp4")
            args=[str(gst),"-q","mp4mux","name=m","!","filesink","location=private-output/"+name+".mp4"]
            if video:
                args+=["videotestsrc","num-buffers="+str(fps*2),"pattern=black","!",
                       f"video/x-raw,format=I420,width=2560,height=720,framerate={fps}/1",
                       "!","x264enc","speed-preset=ultrafast","!","h264parse","!","queue","!","m."]
            if audio:
                args+=["audiotestsrc","num-buffers=94","samplesperbuffer=1024","!",
                       "audio/x-raw,rate=48000,channels=1","!","audioconvert","!",
                       "avenc_aac","!","aacparse","!","queue","!","m."]
            subprocess.run(args,cwd=stage,check=True,capture_output=True,timeout=60)
            if not media.is_file() or media.stat().st_size==0:
                raise RuntimeError("Fixture output missing or empty")
            print("C545D_TCP_FRAGMENT_FIXTURE_BEGIN,case="+name,flush=True)
            flags,counts=diagnose(sdk,stage,media,1)
            if flags["h264"]!=int(video) or flags["aac"]!=int(audio) or flags["fps"]!=int(video and fps==15):
                raise RuntimeError("Unexpected caps classification")
            for kind,exists in (("video",video),("audio",audio)):
                rc,aligned,count=counts[kind]
                if exists:
                    if rc!=0 or aligned!=1 or count<=0:
                        raise RuntimeError("Present track decode failed")
                elif count!=0:
                    raise RuntimeError("Absent track produced units")
            if video and (flags["width"]!=1 or flags["height"]!=1):
                raise RuntimeError("Video dimensions")
            if audio and (flags["rate"]!=1 or flags["mono"]!=1):
                raise RuntimeError("Audio format")
            print("C545D_TCP_FRAGMENT_FIXTURE_CASE_PASS,case="+name,flush=True)
        print("C545D_TCP_FRAGMENT_FIXTURE_PASS,cases=4,qualification_not_implied=1,release_HOLD=1",flush=True)
    finally:
        import shutil
        shutil.rmtree(stage)
if __name__=="__main__":
    main()
