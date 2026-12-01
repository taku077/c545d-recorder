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
    # Decoder barcodes wrap at 512; source truth is only the first 330.
    # A later cycle must never join to the first cycle. Fail closed if
    # the observed order does not establish an unambiguous first cycle.
    last = [None, None]
    ordinal = [None, None]
    repeats = [0, 0]
    later = [0, 0]
    paired = unknown = one_sided = outside = max_skew = 0
    for pts,lv,l,rv,r,lb,rb in rows(output,"C545D_FULL_VIDEO",
            ("pts_ns","left_valid","left","right_valid","right","left_bright","right_bright")):
        if pts<=previous or lv not in (0,1) or rv not in (0,1):
            raise ValueError("output order")
        previous=pts
        ids=[None,None]
        for t,(valid,ident) in enumerate(((lv,l),(rv,r))):
            if not valid:
                continue
            if not 0<=ident<512:
                raise ValueError("output identity")
            if last[t] is None:
                if ident>=128 or pts>=8_000_000_000:
                    raise ValueError("first cycle not established")
                ordinal[t]=ident
            else:
                delta=(ident-last[t])%512
                if delta>=256:
                    raise ValueError("reverse or ambiguous barcode")
                if delta==0:
                    repeats[t]+=1
                ordinal[t]+=delta
            last[t]=ident
            if ordinal[t]>=512:
                later[t]+=1
            else:
                ids[t]=ordinal[t]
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
        left_repeats=repeats[0],right_repeats=repeats[1],
        left_later_cycle=later[0],right_later_cycle=later[1],
        unknown=unknown,one_sided=one_sided,outside_100ms=outside,max_skew_ns=max_skew,
        fault_rows=fault,audio_samples=pcm[0][2],audio_gap_buffers=pcm[0][5],
        audio_reverse=pcm[0][6])

def selftest():
    s=["C545D_SYNC_SOURCE_EPOCH,tracks=3"]
    for t in (0,1):
        for i in range(100):
            s.append(f"C545D_FRAME_SOURCE,track={t},id={t*512+i},marker=0,offset_ns={i*66666667},pts_ns={i*66666667}")
    o=[f"C545D_FULL_VIDEO,pts_ns={i*66666667},left_valid=1,left={i%512},right_valid=1,right={i%512},left_bright=0,right_bright=0" for i in range(620)]
    o.append("C545D_FULL_CONTENT,track=2,buffers=1,valid=48000,invalid=0,duplicates=0,skips=0,reverse=0,wraps=0,edges=0,end_ns=1000000000")
    r=assess(s,o)
    assert r["paired"]==45 and r["left_seen"]==45 and r["right_seen"]==45
    assert r["left_later_cycle"]==108 and r["right_later_cycle"]==108
    # A repeated frame must count as a repeat, not a new identity.
    r=assess(s,o[:51]+[o[50].replace("pts_ns=3333333350","pts_ns=3333333351")]+o[51:])
    assert r["left_repeats"]==1 and r["paired"]==46
    try:
        assess(s,o[:51]+[o[49].replace("pts_ns=3266666683","pts_ns=3333333351")]+o[51:])
    except ValueError:
        pass
    else:
        raise AssertionError("reverse accepted")
    print("C545D_SHARED_WRAP_SELFTEST_PASS,cycles=2,publication=0")

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:
        selftest()
        raise SystemExit(0)
    if len(sys.argv)!=4 or sys.argv[1] not in ("stock","current"):
        raise SystemExit(2)
    with open(sys.argv[2],encoding="utf-8-sig") as f:s=f.readlines()
    with open(sys.argv[3],encoding="utf-8-sig") as f:o=f.readlines()
    result=assess(s,o)
    print("C545D_SHARED_SYNC_CONTENT,arm="+sys.argv[1]+","+",".join(f"{k}={v}" for k,v in result.items())+
          ",same_fixture=1,same_packets=0,audio_sync_proof=0,qualification=0,publication=0")
