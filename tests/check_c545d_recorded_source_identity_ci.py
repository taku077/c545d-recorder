"""CI-only gate for the exact recorder's private, finite synthetic MP4."""
import os
from pathlib import Path
import shutil
import sys
import tempfile
from check_c545d_source_identity_fixture_ci import identify

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT")) != ("true","Windows","github-hosted"):
        raise RuntimeError("Hosted CI only")
    if len(sys.argv)!=4:
        raise RuntimeError("Expected SDK executable, owned stage and MP4")
    gst=Path(sys.argv[1]).resolve(strict=True)
    stage=Path(sys.argv[2]).resolve(strict=True)
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    if stage.parent!=root or not stage.name.startswith("c545d-ci-production-mirror-"):
        raise RuntimeError("Invalid stage")
    if (stage/".c545d-ci-owned").read_text().strip()!="CI_MIRROR_ONLY_NOT_FOR_EXECUTION":
        raise RuntimeError("Invalid ownership")
    media=Path(sys.argv[3]).resolve(strict=True)
    if media.parent!=stage/"private-output" or media.suffix.lower()!=".mp4":
        raise RuntimeError("Invalid media location")
    if not 30000<=media.stat().st_size<=128*1024*1024:
        raise RuntimeError("Invalid finite media size")
    with tempfile.TemporaryDirectory(prefix="identity-",dir=stage) as tmp:
        scratch=Path(tmp)
        shutil.copyfile(media,scratch/"sample.mp4")
        left,right,audio=identify(gst,scratch,"sample.mp4",min_seconds=5,max_seconds=30)
        print(f"C545D_RTSP_SOURCE_IDENTITY,left={left},right={right},audio={audio},sync_proven=0",flush=True)
        if (left,right,audio)!=(1,1,1):
            raise RuntimeError("Source identity gate failed")
        print("C545D_RTSP_SOURCE_IDENTITY_PASS,synthetic=1,real_tapo=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    try:
        main()
    except Exception:
        print("C545D_RTSP_SOURCE_IDENTITY_FAIL",flush=True)
        sys.exit(3)
