"""Independent finite source/decoded MP4 onset audit.
One common offset from the raw bridge, no alignment using content peaks.
The audio onset is a 5 ms PCM envelope estimate, not sensor exposure truth.
"""
import sys
from pathlib import Path
from check_c545d_rtsp_truth_ci import rows, unique, COUNTS

PERIOD = 66_666_667
AUDIO_LIMIT = 45_000_000
MARKERS = 3
SENTINEL = 4_294_967_295

def analyze(source, receiver):
    sr = unique(rows(source, "C545D_TRUTH_SOURCE", ("track", "index", "valid", "offset_ns")), lambda r: r[:2])
    rx = unique(rows(receiver, "C545D_TRUTH_OUTPUT", ("track", "index", "pts_ns")), lambda r: r[:2])
    expected = {(k, i) for k,n in enumerate(COUNTS) for i in range(n)}
    if set(sr) != expected or set(rx) != expected or any(r[2] != 1 for r in sr.values()):
        raise ValueError("raw coverage/validity")
    sm = unique(rows(source, "C545D_TRUTH_CONTENT_MARKER", ("track","index","ordinal","offset_ns")), lambda r: r[:2])
    dm = unique(rows(receiver, "C545D_MP4_CONTENT_MARKER", ("track","index","ordinal","pts_ns")), lambda r: r[:2])
    keys = {(k,i) for k in range(3) for i in range(MARKERS)}
    if set(sm) != keys or set(dm) != keys:
        raise ValueError("marker coverage")
    if rows(receiver, "C545D_MP4_CONTENT_CENSUS", ("left","right","audio")) != [(3,3,3)]:
        raise ValueError("decoded census")
    common = rx[0,0][2] - sr[0,0][3]
    errors = {}
    ok = True
    for k,n in enumerate(COUNTS):
        last = -1
        last_pts = -1
        for i in range(MARKERS):
            _,_,ordinal,truth = sm[k,i]
            _,_,observed_id,pts = dm[k,i]
            if not last < ordinal < n or sr[k,ordinal][3] != truth or pts <= last_pts:
                raise ValueError("marker identity/order")
            if observed_id != (ordinal if k<2 else SENTINEL):
                raise ValueError("decoded video marker ID or audio sentinel")
            last,last_pts = ordinal,pts
            error = pts-(truth+common)
            errors[k,i] = error
            limit = PERIOD if k<2 else AUDIO_LIMIT
            ok = ok and abs(error) <= limit
            print(f"C545D_MP4_CONTENT_ERROR,track={k},index={i},source_ordinal={ordinal},error_ns={error},limit_ns={limit}")
    for i in range(MARKERS):
        print(f"C545D_MP4_CONTENT_PAIR,index={i},lr_error_ns={errors[1,i]-errors[0,i]},la_error_ns={errors[2,i]-errors[0,i]}")
    print(f"C545D_MP4_CONTENT_RESULT,complete={int(ok)},matched=9,production_qualification_implied=0")
    return ok

if __name__ == "__main__":
    try:
        sys.exit(0 if analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig"),Path(sys.argv[2]).read_text(encoding="utf-8-sig")) else 3)
    except (ValueError,OSError,IndexError,KeyError) as e:
        print("C545D_MP4_CONTENT_ERROR,"+type(e).__name__+":"+str(e))
        sys.exit(3)
