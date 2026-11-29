"""Hosted CI only: synthetic source identity fixture, not A/V sync proof."""
import array
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile

def run(gst, args, root):
    p = subprocess.run([str(gst), "-q", *args], cwd=root,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
    if p.returncode:
        raise RuntimeError("Synthetic media command failed")

def identify(gst, root, name):
    # Explicit small RGB output: evaluate inner pixels, away from seam.
    run(gst, ["filesrc", "location="+name, "!", "qtdemux", "!",
              "h264parse", "!", "avdec_h264", "!", "videoconvert", "!",
              "videoscale", "!", "video/x-raw,format=RGB,width=16,height=4,pixel-aspect-ratio=1/1",
              "!", "filesink", "location=video.raw"], root)
    run(gst, ["filesrc", "location="+name, "!", "qtdemux", "!",
              "aacparse", "!", "avdec_aac", "!", "audioconvert", "!",
              "audioresample", "!", "audio/x-raw,format=S16LE,rate=48000,channels=1,layout=interleaved",
              "!", "filesink", "location=audio.raw"], root)
    raw = (root/"video.raw").read_bytes()
    stride = 16*4*3
    if len(raw)%stride or not 15 <= len(raw)//stride <= 45:
        raise RuntimeError("Video fixture coverage")
    left = right = 0
    frames = len(raw)//stride
    for off in range(0, len(raw), stride):
        def color(xs, channel):
            pixels = [raw[off+(y*16+x)*3:off+(y*16+x)*3+3]
                      for y in (1,2) for x in xs]
            return all(p[channel] >= 140 and
                       p[channel] >= max(p[k] for k in range(3) if k!=channel)+65
                       for p in pixels)
        left += color(range(2,6),0)
        right += color(range(10,14),2)
    audio = array.array("h")
    audio.frombytes((root/"audio.raw").read_bytes())
    if sys.byteorder != "little":
        audio.byteswap()
    if not 48000 <= len(audio) <= 144000:
        raise RuntimeError("Audio fixture coverage")
    # Central 0.5s excludes AAC priming/tail. Coherent tone projection.
    mid = len(audio)//2
    segment = audio[mid-12000:mid+12000]
    n = len(segment)
    def power(freq):
        step=2*math.pi*freq/48000
        re=sum(v*math.cos(i*step) for i,v in enumerate(segment))
        im=sum(v*math.sin(i*step) for i,v in enumerate(segment))
        return (re*re+im*im)/(n*n)
    wide, tele = power(440), power(880)
    rms2=sum(v*v for v in segment)/n
    # Require strong expected tone and reject tele tone even if mixed.
    audio_ok = rms2 > 10000 and wide > 0.25*rms2 and tele < 0.02*wide
    return int(left*10>=frames*9),int(right*10>=frames*9),int(audio_ok)

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT")) != ("true","Windows","github-hosted"):
        raise RuntimeError("Hosted CI only")
    gst=Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="c545d-source-identity-",dir=os.environ["RUNNER_TEMP"]) as tmp:
        root=Path(tmp)
        cases=[("correct","red","blue",440,(1,1,1)),
               ("swapped","blue","red",440,(0,0,1)),
               ("wrong_audio","red","blue",880,(1,1,0)),
               ("missing_right","red","black",440,(1,0,1)),
               ("mixed_audio","red","blue",440,(1,1,0))]
        for name,l,r,f,expected in cases:
            graph=["mp4mux","name=m","!","filesink","location="+name+".mp4",
                   "compositor","name=c","sink_0::xpos=0","sink_1::xpos=1280",
                   "!","video/x-raw,width=2560,height=720,framerate=15/1",
                   "!","videoconvert","!","x264enc","speed-preset=ultrafast","tune=zerolatency",
                   "!","h264parse","!","queue","!","m."]
            for idx,pattern in enumerate((l,r)):
                graph += ["videotestsrc","num-buffers=30","pattern="+pattern,
                          "!","video/x-raw,width=1280,height=720,framerate=15/1",
                          "!","queue","!","c.sink_"+str(idx)]
            graph += ["audiomixer","name=a","!","audioconvert","!","avenc_aac","bitrate=192000",
                      "!","aacparse","!","queue","!","m."]
            for freq in ([f,880] if name=="mixed_audio" else [f]):
                graph += ["audiotestsrc","num-buffers=94","samplesperbuffer=1024","wave=sine",
                          "freq="+str(freq),"volume=0.25",
                          "!","audio/x-raw,rate=48000,channels=1","!","queue","!","a."]
            run(gst,graph,root)
            result=identify(gst,root,name+".mp4")
            print(f"C545D_SOURCE_IDENTITY_CASE,mode={name},left={result[0]},right={result[1]},audio={result[2]}",flush=True)
            if result!=expected:
                raise RuntimeError("Source identity fixture mismatch")
        print("C545D_SOURCE_IDENTITY_FIXTURE_PASS,positive=1,negative=4,synthetic=1,sync_proven=0,release_HOLD=1")

if __name__=="__main__":
    main()
