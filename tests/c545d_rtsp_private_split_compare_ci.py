"""Compare short private MP4 rollover against same encoded single MP4.
No real-hour or physical synchronization claim. No media retained."""
import sys
from c545d_source_latency_correlation_ci import rows

def audit(single, split):
    fields=("pts_ns","left_valid","left","right_valid","right","left_bright","right_bright")
    a=list(rows(single,"C545D_FULL_VIDEO",fields))
    b=list(rows(split,"C545D_FULL_VIDEO",fields))
    if not a or len(a)!=len(b):
        raise ValueError("video count")
    offset=b[0][0]-a[0][0]
    max_error=max(abs(y[0]-x[0]-offset) for x,y in zip(a,b))
    if any(x[1:]!=y[1:] for x,y in zip(a,b)) or max_error>1:
        raise ValueError("video identity or cadence")
    fields=("track","buffers","valid","invalid","duplicates","skips","reverse","wraps","edges","end_ns")
    ac=list(rows(single,"C545D_FULL_CONTENT",fields))
    bc=list(rows(split,"C545D_FULL_CONTENT",fields))
    if [v[0] for v in ac]!=[0,1,2] or [v[0] for v in bc]!=[0,1,2]:
        raise ValueError("content census")
    if any(v[5] or v[6] for v in bc):
        raise ValueError("gap or reverse")
    audio_delta=bc[2][2]-ac[2][2]
    am=list(rows(single,"C545D_FULL_MARK",("track","index","pts_ns")))
    bm=list(rows(split,"C545D_FULL_MARK",("track","index","pts_ns")))
    if not am or [x[:2] for x in am]!=[x[:2] for x in bm]:
        raise ValueError("marker coverage")
    marker_error=max(abs(y[2]-x[2]-offset) for x,y in zip(am,bm))
    print(f"C545D_PRIVATE_SPLIT_COMPARE,video_rows={len(a)},video_identity={len(a)},offset_ns={offset},max_video_cadence_error_ns={max_error},audio_single_samples={ac[2][2]},audio_split_samples={bc[2][2]},audio_sample_delta={audio_delta},max_marker_error_ns={marker_error},publication=0")
    # Diagnostic audio difference is not treated as a pass.
    if offset!=0 or audio_delta!=0 or marker_error>1000000:
        raise ValueError("split timeline or audio differs")
    print("C545D_PRIVATE_SPLIT_COMPARE_PASS,publication=0")

if __name__=="__main__":
    with open(sys.argv[1],encoding="utf-8-sig") as f:a=f.readlines()
    with open(sys.argv[2],encoding="utf-8-sig") as f:b=f.readlines()
    audit(a,b)
