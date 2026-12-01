"""Offline verification of same held mixed AU, exact wire and paired source.
No release authority. Reuses existing source correlation functions."""
import sys
from c545d_source_latency_correlation_ci import rows, correlate, report_sr, conflict_evidence, project_sr

def verify(source, receiver, output):
    detail={}
    correlate(source,receiver,detail)
    wire=report_sr(source,receiver)
    faults=list(rows(source,"C545D_SR_FAULT",("track","ssrc","tick","original_ntp","shifted_ntp","delta_fixed")))
    if len(faults)!=1 or any(x.strip().startswith("C545D_SR_FAULT_ERROR,") for x in source):
        return 0
    k,ssrc,srtick,old,new,delta=faults[0]
    if k!=1 or new-old!=delta or delta!=5969532 or (k,ssrc,srtick,new) not in wire:
        return 0
    received=set(r[:4] for r in rows(receiver,"C545D_RECEIVER_SR",("track","ssrc","tick","ntp","session")) if r[4]==0)
    if (k,ssrc,srtick,new) not in received:
        return 0
    held={(t,pts,span) for t,row,pts,span in rows(output,"C545D_HOLD_LARGE",("track","row","pts_ns","span_ns")) if (t==1 and 45<=row<120)}
    matched=0
    attrs=list(rows(receiver,"C545D_HOLD_ATTRIBUTED",("track","pts_ns","ssrc","tick","seq","low_ref_ns","high_ref_ns")))
    for key,result in conflict_evidence(source,receiver,detail,wire):
        if result is None or key[:2]!=(k,ssrc):
            continue
        span,_,low,high=result
        projected=project_sr(new,key[2],srtick)
        for t,pts,s,tick,seq,lo,hi in attrs:
            if (t,s,tick,seq)!=key or (t,pts,span) not in held or hi-lo!=span:
                continue
            # Same marker, exact injected candidate, other uniquely matching
            # wire candidate, independent precise intervals inside/outside.
            if projected==hi and high[2]==-1 and low[2]==1 and high[3]==low[3]==1:
                matched+=1
            elif projected==lo and low[2]==-1 and high[2]==1 and high[3]==low[3]==1:
                matched+=1
    return matched

if __name__=="__main__":
    data=[]
    for path in sys.argv[1:]:
        with open(path,encoding="utf-8-sig",errors="strict") as f:
            data.append(f.readlines())
    if len(data)!=3:
        raise SystemExit("expected source receiver output")
    n=verify(*data)
    print(f"C545D_HOLD_FAULT_QUALIFIED,matched={n},admission=0")
    if not n:
        raise SystemExit("HOLD_FAULT_UNQUALIFIED")
