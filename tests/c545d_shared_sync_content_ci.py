"""Compare actual decoded left/right content on a common output frame.
Use sender pre-encode frame IDs and timestamps, not receiver timestamps.
Fresh RTSP sessions are not packet replay. No qualification or audio sync claim.
"""
import sys
from c545d_source_latency_correlation_ci import rows

START, END = 2_000_000_000, 5_000_000_000

def assess(source, output):
    if sum(x.strip() == "C545D_SYNC_SOURCE_EPOCH,tracks=3" for x in source) != 1:
        raise ValueError("source epoch")
    sent = {}
    for t, ident, marker, offset, pts in rows(source, "C545D_FRAME_SOURCE",
            ("track","id","marker","offset_ns","pts_ns")):
        if t not in (0,1) or not t*512 <= ident < t*512+512 or not 0 <= offset < 30_000_000_000:
            raise ValueError("sender identity")
        k = t, ident-t*512
        if k in sent:
            raise ValueError("duplicate sender identity")
        sent[k] = offset
    windows = [{i for (k,i),v in sent.items() if k==t and START<=v<END} for t in (0,1)]
    seen = [set(),set()]
    previous = -1
    paired = unknown = one_sided = outside = max_skew = 0
    for pts,lv,l,rv,r,lb,rb in rows(output,"C545D_FULL_VIDEO",
            ("pts_ns","left_valid","left","right_valid","right","left_bright","right_bright")):
        if pts<=previous or lv not in (0,1) or rv not in (0,1):
            raise ValueError("output order")
        previous=pts
        ids=(l,r)
        inside=[bool(v and i in windows[t]) for t,(v,i) in enumerate(zip((lv,rv),ids))]
        for t in (0,1):
            if inside[t]:
                seen[t].add(ids[t])
        if not any(inside):
            continue
        if not all((lv,rv)) or any((t,ids[t]) not in sent for t in (0,1)):
            unknown+=1
            continue
        if not all(inside):
            one_sided+=1
        delta=sent[1,r]-sent[0,l]
        paired+=1
        max_skew=max(max_skew,abs(delta))
        outside+=abs(delta)>100_000_000
    audio=list(rows(output,"C545D_FULL_CONTENT",("track","buffers","valid","invalid","duplicates","skips","reverse","wraps","edges","end_ns")))
    pcm=[x for x in audio if x[0]==2]
    if previous<0 or len(pcm)!=1 or pcm[0][2]<=0:
        raise ValueError("output census")
    fault=sum(x.strip().startswith("C545D_SR_FAULT,track=1,") for x in source)
    # Coverage is explicit; absence is never declared a timing success.
    return dict(left_expected=len(windows[0]),right_expected=len(windows[1]),
        left_seen=len(seen[0]),right_seen=len(seen[1]),paired=paired,
        unknown=unknown,one_sided=one_sided,outside_100ms=outside,max_skew_ns=max_skew,
        fault_rows=fault,audio_samples=pcm[0][2],audio_gap_buffers=pcm[0][5],
        audio_reverse=pcm[0][6])

if __name__=="__main__":
    if len(sys.argv)!=4 or sys.argv[1] not in ("stock","current"):
        raise SystemExit(2)
    with open(sys.argv[2],encoding="utf-8-sig") as f:s=f.readlines()
    with open(sys.argv[3],encoding="utf-8-sig") as f:o=f.readlines()
    result=assess(s,o)
    print("C545D_SHARED_SYNC_CONTENT,arm="+sys.argv[1]+","+",".join(f"{k}={v}" for k,v in result.items())+
          ",same_fixture=1,same_packets=0,audio_sync_proof=0,qualification=0,publication=0")
