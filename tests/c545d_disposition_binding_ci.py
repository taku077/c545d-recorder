"""Hosted-only binding of actual graph closure to independent fault readback.
No production policy, file rename/delete, or normal acceptance change."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

from c545d_audio_admitted_readback_ci import evidence as audio_evidence, read_parts, inspect_windows
from c545d_video_fault_readback_ci import evidence as video_evidence, read_video, census
from c545d_fault_tail_live_audit_ci import inspect, inspect_fragments, fragment_timing_report, REJECTED_NAME

def require(ok, reason):
    if not ok:
        raise ValueError(reason)

KEYS = ("generation","opened","closed","eos_mask","reason","stop_latched",
        "fragment_generation","next_id","output_eos","phase","pending","initialized")
SEAL = re.compile("C545D_DISPOSITION_CLOSURE," +
    ",".join(k+r"=(\d+)" for k in KEYS)+",publication=0")
FILE = re.compile(r"C545D_DISPOSITION_CLOSED_FILE,generation=(\d+),id=(\d+),sha256=([0-9a-f]{64}),disposition=0,publication=0")
OWNER_HASH = re.compile(r"C545D_AUDIO_OWNERSHIP_OLD_HASH,(?:id=(\d+),)?sha256=([0-9a-f]{64}),snapshot_ms=\d+,publication=0")
RESULT = "C545D_DISPOSITION_CLOSURE_RESULT,proof=1,session_changed=0,publication=0"
# Phase -> generation and serialized C545dEpochReason from c545d_epoch_gate.h.
CASES = {7: (3, 3), 8: (3, 3), 13: (1, 6), 30: (1, 7)}

def closure(lines, phase):
    seals=[x for x in lines if x.startswith("C545D_DISPOSITION_CLOSURE,")]
    results=[x for x in lines if x.startswith("C545D_DISPOSITION_CLOSURE_RESULT,")]
    require(len(seals)==1 and results==[RESULT],"actual closure result")
    match=SEAL.fullmatch(seals[0])
    require(match is not None,"closure schema")
    a=list(map(int,match.groups()))
    generation,reason=CASES[phase]
    n=a[2]
    require(1<=n<=4 and a==[generation,n,n,7,reason,0,generation,n,1,2,0,1],"closure values")
    rows=[FILE.fullmatch(x) for x in lines if x.startswith("C545D_DISPOSITION_CLOSED_FILE,")]
    if phase==30:
        hashes=[OWNER_HASH.fullmatch(x) for x in lines if x.startswith("C545D_AUDIO_OWNERSHIP_OLD_HASH,")]
        require(not rows and len(hashes)==n and all(hashes),"owner snapshot census")
        ids=[m[1] for m in hashes]
        require(ids==([None] if n==1 else list(map(str,range(n)))),"owner snapshot identity")
        require(lines.index(seals[0])<lines.index(RESULT)<lines.index(hashes[0][0]),"owner snapshot order")
        return a,[m[2] for m in hashes]
    require(len(rows)==n and all(rows) and [(int(x[1]),int(x[2])) for x in rows]==
            [(generation,i) for i in range(n)],
            "closure file identity")
    require(all(lines.index(x.group(0))<lines.index(seals[0])<lines.index(RESULT) for x in rows),"closure order")
    return a,[x[3] for x in rows]

def run(root, exe, ffprobe, ffmpeg, phase):
    require(os.environ.get("GITHUB_ACTIONS")=="true" and
            os.environ.get("RUNNER_OS")=="Windows" and
            os.environ.get("RUNNER_ENVIRONMENT")=="github-hosted","hosted only")
    root=root.resolve(strict=True)
    temp=Path(os.environ["RUNNER_TEMP"]).resolve()
    if phase==13:
        owned=(root.name=="old" and root.parent.name.startswith("c545d-audio-auto-") and root.parent.parent==temp)
    elif phase==30:
        owned=(root.name=="old" and root.parent.name=="phase-30" and
               root.parent.parent.name.startswith("native-same-process-") and root.parent.parent.parent==temp)
    else:
        owned=(root.parent==temp and root.name.startswith("c545d-disposition-"))
    require(owned,"owned fixture root")
    def log(name):
        p=root/name
        require(p.is_file() and not p.is_symlink() and p.stat().st_size<=8*1024*1024,"log bound")
        return p.read_text(encoding="utf-8-sig").splitlines()
    w,s=log("worker.stderr"),log("server.stdout")
    a,hashes=closure(w,phase)
    generation=a[0]
    files=sorted(root.glob("*.mp4"))
    require([p.name for p in files]==[f"segment-{i:010d}.mp4" for i in range(len(hashes))],"file census")
    def verify():
        require(all(p.is_file() and not p.is_symlink() and 0<p.stat().st_size<=64*1024*1024
                    and hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in zip(files,hashes)),
                "closure/readback byte identity")
    verify()
    _,admitted,fragments=audio_evidence(s,w,generation=generation)
    pcm,counts,overlaps=read_parts(root,fragments,ffprobe,ffmpeg)
    markers=inspect_windows(admitted,pcm)
    holes=max(pcm)-min(pcm)+1-len(pcm) if pcm else None
    require(markers["matched"]==len(admitted) and overlaps==0 and holes==0,"admitted audio coverage")
    expected,video_fragments,ids=video_evidence(w,exact=True,generation=generation)
    parts=[read_video(p,ffprobe,ffmpeg) for p in files]
    v=census(parts,expected,actual_ids=ids)
    require(v["admitted_id_coverage_pass"]==1,"admitted video coverage")
    verify()
    # Strict audit may legitimately fail. Capture only the actual verified
    # rejected record, not any unrelated exception or missing evidence.
    rejected=None
    if generation==1:
        fragment_timing_report(fragments,video_fragments)
        end,rows,_,_=inspect_fragments(root,ffprobe,ffmpeg,admitted,fragments)
    else:
        rejected=False
        try:
            audit=inspect(root,ffprobe,ffmpeg,phase,capture_rejected=True)
        except ValueError as exc:
            path=root/REJECTED_NAME
            require(path.is_file() and path.stat().st_size<=256*1024,"missing rejected evidence")
            record=json.loads(path.read_text(encoding="utf-8"))
            require(record["status"]=="strict_gate_rejected" and str(exc) in record["reasons"]
                    and record["publication"]==0 and record["normal_av_pass"]==0,"rejection mismatch")
            audit=record["audit"];rejected=True
        require(audit["phase"]==phase and audit["audio_admitted"]==len(admitted)
                and audit["video_admitted"]==expected
                and all(audit[k]==0 for k in ("normal_av_pass","publication","recovery")),"audit scope")
        end,rows=audit["last_audio_end_ns"],audit["fragments"]
    verify()
    require(len(rows)==len(files),"audit file census")
    result=[]
    for i,row in enumerate(rows):
        require(row["id"]==i and row["sha256"]==hashes[i]
                and row["video_frames"]==len(parts[i]) and bool(row["audio_frames"])==bool(counts[i]),
                "same fragment evidence")
        video,audio=row["decoded_video"],row["decoded_audio"]
        # The fault association requires actual measured post-admission
        # coverage, not just a fault somewhere in the same epoch. Never
        # claim exact pixel/sample identity or physical synchronization.
        tail_ns=max(0,video["end_ns"]-max(video["first_ns"],end,audio["end_ns"] if audio else 0))
        partial=tail_ns>0
        valid=all(x["internal_gap_ns"]==0 and x["internal_overlap_ns"]==0
                  for x in (video,audio) if x is not None)
        # A repeated/invalid barcode is reported, not exact frame proof.
        # This gate uses the independently verified epoch marker census.
        params=a+[i,1,int(bool(audio)),int(partial),row["admitted_audio_intersections"],
                   int(partial),1,int(valid)]
        out=subprocess.check_output([str(exe),*map(str,params)],timeout=5,text=True).strip()
        require(out in ("0","2"),"disposition scope")
        want=2 if partial and valid and (audio or row["admitted_audio_intersections"]==0) else 0
        require(int(out)==want,"disposition mismatch")
        result.append(dict(id=i,sha256=hashes[i],disposition=int(out),
                           video_frames=len(parts[i]),audio_frames=row["audio_frames"],
                           post_admission_partial=int(partial),interval_valid=int(valid),tail_ns=tail_ns))
    verify()
    partial_candidates=sum(x["disposition"]==2 for x in result)
    # An isolated ownership fault can close before an audio-less video tail.
    # In that case the real file is kept unqualified by this read-only gate.
    require(phase==30 or partial_candidates,"partial case not exercised")
    print("C545D_DISPOSITION_BOUND_READBACK_PASS,"+json.dumps(dict(phase=phase,
          generation=generation,reason=a[4],partial_candidates=partial_candidates,
          strict_audit_rejected=None if rejected is None else int(rejected),
          audio_markers=markers["matched"],video_unique=v["unique"],
          video_repeats=v["repeats"],video_invalid=v["invalid"],fragments=result,
          normal_av_pass=0,publication=0,recovery=0,physical_sync_proven=0)),flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("root",type=Path)
    p.add_argument("--classifier",required=True,type=Path)
    p.add_argument("--ffprobe",required=True)
    p.add_argument("--ffmpeg",required=True)
    p.add_argument("--phase",type=int,choices=CASES,required=True)
    x=p.parse_args()
    run(x.root,x.classifier,x.ffprobe,x.ffmpeg,x.phase)
