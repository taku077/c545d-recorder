"""Offline verification of same held mixed AU, exact wire and paired source.
No release authority. Reuses existing source correlation functions."""
import sys
from c545d_source_latency_correlation_ci import rows, correlate, report_sr, conflict_evidence, project_sr, unique, KEY, interval_status

# Stable site IDs are the original verifier line numbers at c2226c8b.
# No evidence values or qualification predicates are changed.
def reject(site):
    print(f"C545D_FAULT_ORACLE_REJECT,site={site},publication=0")
    return (0,0)

def verify(source, receiver, output):
    detail={}
    correlate(source,receiver,detail)
    wire=report_sr(source,receiver)
    faults=list(rows(source,"C545D_SR_FAULT",("track","ssrc","tick","original_ntp","shifted_ntp","delta_fixed")))
    if len(faults)!=1 or any(x.strip().startswith("C545D_SR_FAULT_ERROR,") for x in source):
        return reject(12)
    k,ssrc,srtick,old,new,delta=faults[0]
    if k!=1 or new-old!=delta or delta!=5969532 or (k,ssrc,srtick,new) not in wire:
        return reject(15)
    received=set(r[:4] for r in rows(receiver,"C545D_RECEIVER_SR",("track","ssrc","tick","ntp","session")) if r[4]==0)
    if (k,ssrc,srtick,new) not in received:
        return reject(18)
    held={(t,pts,span) for t,row,pts,span in rows(output,"C545D_HOLD_LARGE",("track","row","pts_ns","span_ns")) if (t==1 and 45<=row<120)}
    matched=set()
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
                matched.add(key)
            elif projected==lo and low[2]==-1 and high[2]==1 and high[3]==low[3]==1:
                matched.add(key)
    # A separate class: reference transition at the AU boundary.
    # Require adjacent marker, exact old/new wire projections, exact held
    # parser PTS+reference, and independent precise interval on same row.
    # Neither class authorizes publication.
    parsed=unique([(t,pts,(row,n,lo,hi))
                   for t,row,pts,n,lo,hi in rows(output,"C545D_HOLD_REFERENCE",
                       ("track","row","pts_ns","count","low_ns","high_ns"))
                   if t==1 and 45<=row<120])
    precise=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_PRECISE_ROW",
                    KEY+("low_ns","high_ns","bracket_ns"))])
    events={(t,i):(v,n) for t,i,v,n in rows(source,"C545D_SOURCE_LATENCY_EVENT",
                    ("track","index","valid","ns"))}
    sr_order=[r[:4] for r in rows(receiver,"C545D_RECEIVER_SR",
                    ("track","ssrc","tick","ntp","session")) if r[4]==0 and r[:2]==(k,ssrc)]
    injected=(k,ssrc,srtick,new)
    boundary=set()
    if len(sr_order)==len(set(sr_order)) and injected in sr_order and sr_order.index(injected)>0:
        earlier=sr_order[sr_order.index(injected)-1]
        # Receiver marker log order follows packet observation, not raw
        # PTS sorting (which can reverse across SR updates).
        marker_keys=[r[:4] for r in rows(receiver,"C545D_RECEIVER_CLOCK_MARKER",
                     KEY+("ref_ns","pts_ns")) if r[:2]==(k,ssrc)]
        if len(marker_keys)!=len(set(marker_keys)):
            return reject(59)
        markers=[(key,detail.get(key)) for key in marker_keys]

        for (pk,pv),(key,v) in zip(markers,markers[1:]):
            if v is None or pv is None:
                continue
            entry,_,_,ref,_,_=v
            prev_entry,_,_,prev_ref,_,_=pv
            pts=entry[0]
            if ((key[2]-pk[2])&0xffffffff)!=6000 or not 1<=((key[3]-pk[3])&65535)<=128:
                continue
            if abs(ref-prev_ref-6000*10**9//90000)<=500000:
                continue
            if parsed.get((k,pts),(0,0,0,0))[1:]!=(1,ref,ref):
                continue
            if project_sr(new,key[2],srtick)!=ref or project_sr(earlier[3],pk[2],earlier[2])!=prev_ref:
                continue
            old_ref=project_sr(earlier[3],key[2],earlier[2])
            if old_ref is None or key not in precise:
                continue
            # Both exact source snapshots must match the marker correction.
            def qualified(sr):
                snap=wire.get(sr)
                return snap is not None and snap[1]==1 and 0<=snap[2]<=10**9 and snap[2]==entry[3] and events.get((k,snap[0]))==(1,snap[2])
            if not qualified(earlier) or not qualified(injected):
                continue
            if sum(project_sr(sr[3],key[2],sr[2])==ref for sr in sr_order)!=1:
                continue
            if sum(project_sr(sr[3],key[2],sr[2])==old_ref for sr in sr_order)!=1:
                continue
            p,q,b=precise[key]
            if not (0<p<=q<2**63 and q-p==b and 0<=b<=1000000):
                continue
            new_lo,new_hi=ref-q-entry[3],ref-p-entry[3]
            old_lo,old_hi=old_ref-q-entry[3],old_ref-p-entry[3]
            if interval_status(new_lo,new_hi)==-1 and interval_status(old_lo,old_hi)==1:
                boundary.add(key)
                print(f"C545D_HOLD_BOUNDARY,track={k},ssrc={ssrc},tick={key[2]},seq={key[3]},old_low_ns={old_lo},old_high_ns={old_hi},new_low_ns={new_lo},new_high_ns={new_hi},admission=0")
    shadow=list(rows(output,"C545D_SHADOW_ROW",("track","row","ssrc","tick","seq","pts_ns","old_ns","suspect_ns","chosen_ns")))
    if not shadow or len({(r[0],r[1]) for r in shadow})!=len(shadow):
        return reject(99)
    repaired_sr={}
    for t,row,s,tk,q,pts,observed,suspect,chosen in shadow:
        key=(t,s,tk,q)
        if t!=k or s!=ssrc or not 45<=row<120 or key not in detail or key not in precise:
            return reject(104)
        entry,_,_,ref,_,_=detail[key]
        p,u,b=precise[key]
        if entry[0]!=pts or ref!=observed or not (0<p<=u<2**63 and u-p==b and 0<=b<=1000000):
            return reject(108)
        bad=[v for v in sr_order if project_sr(v[3],tk,v[2])==suspect]
        good=[v for v in sr_order if project_sr(v[3],tk,v[2])==chosen]
        if len(bad)!=1 or len(good)!=1 or sr_order.index(bad[0])<=sr_order.index(good[0]):
            return reject(112)
        if any(v not in wire or wire[v][1]!=1 or wire[v][2]!=entry[3] or events.get((k,wire[v][0]))!=(1,wire[v][2]) for v in (bad[0],good[0])):
            return reject(114)
        if interval_status(chosen-u-entry[3],chosen-p-entry[3])!=1 or interval_status(suspect-u-entry[3],suspect-p-entry[3])!=-1:
            return reject(116)
        if bad[0]!=injected:
            # Only the immediate earlier ordinary suspect generation.
            if sr_order.index(bad[0])!=sr_order.index(injected)-1 or sr_order.index(good[0])!=sr_order.index(bad[0])-1:
                return reject(120)
            if parsed.get((k,pts))!=(row,1,suspect,suspect):
                # First mixed ordinary suspect AU: require exact two-ref
                # attribution and adjacent predecessor with the good SR.
                # The independent inside/outside intervals above still apply.
                lo,hi=sorted((suspect,chosen))
                if row!=min(v[1] for v in shadow) or observed!=suspect or hi-lo<=500000 or parsed.get((k,pts))!=(row,2,lo,hi) or attrs.count((t,pts,s,tk,q,lo,hi))!=1:
                    return reject(127)
                packet_rows=list(rows(receiver,"C545D_NATIVE_PACKET_ATTR",("track","pts_ns","rows","valid","markers","breaks","other_group","boundary","refs","matched","input_span_ns","attributed")))
                proof=[v for v in packet_rows if v[:2]==(t,pts)]
                if len(proof)!=1 or not (proof[0][2]>0 and proof[0][2]==proof[0][3] and proof[0][4:]==(1,0,0,1,2,2,hi-lo,1)):
                    return reject(131)
                ordered=[r for r in rows(receiver,"C545D_RECEIVER_CLOCK_MARKER",KEY+("ref_ns","pts_ns")) if r[:2]==(t,s)]
                hits=[i for i,v in enumerate(ordered) if v[:4]==key]
                if len(hits)!=1 or hits[0]==0:
                    return reject(135)
                pt,ps,ptk,pq,pref,ppts=ordered[hits[0]-1]
                if ((tk-ptk)&0xffffffff)!=6000 or not 1<=((q-pq)&65535)<=128 or pref!=project_sr(good[0][3],ptk,good[0][2]) or parsed.get((pt,ppts))!=(row-1,1,pref,pref):
                    return reject(138)
                print(f"C545D_ORDINARY_SUSPECT_MIXED_ORACLE,track={t},row={row},span_ns={hi-lo},publication=0")
        repaired_sr[row]=(bad[0],good[0],key)
    if not any(v[0]==injected for v in repaired_sr.values()):
        return reject(142)
    ordinary=[r for r,v in repaired_sr.items() if v[0]!=injected]
    if ordinary:
        start=min(r for r,v in repaired_sr.items() if v[0]==injected)
        if sorted(ordinary)!=list(range(min(ordinary),start)) or sorted(repaired_sr)!=list(range(min(ordinary),max(repaired_sr)+1)):
            return reject(147)
        old,good,pk=repaired_sr[start-1]
        inj,anchor,key=repaired_sr[start]
        if good!=anchor or ((key[2]-pk[2])&0xffffffff)!=6000 or not 1<=((key[3]-pk[3])&65535)<=128:
            return reject(151)
        if parsed.get((k,detail[key][0][0]),(0,0,0,0))[1:]!=(1,detail[key][3],detail[key][3]):
            return reject(153)
        boundary.add(key)
        print(f"C545D_CONSECUTIVE_SUSPECT_ORACLE,ordinary={len(ordinary)},injected={len(shadow)-len(ordinary)},publication=0")
    pre_normal=list(rows(output,"C545D_SHADOW_PRE_NORMAL_MIXED",("track","row","ssrc","tick","seq","pts_ns","lo_ns","hi_ns","chosen_ns")))
    if len({(v[0],v[1]) for v in pre_normal})!=len(pre_normal):
        return reject(158)
    for t,row,s,tk,q,pts,lo,hi,chosen in pre_normal:
        key=(t,s,tk,q)
        if t!=k or s!=ssrc or not 45<=row<min(repaired_sr) or key not in detail or key not in precise or not 0<hi-lo<=500000 or chosen not in (lo,hi):
            return reject(162)
        entry,_,_,observed,_,_=detail[key]
        if entry[0]!=pts or observed not in (lo,hi) or parsed.get((k,pts))!=(row,2,lo,hi) or attrs.count((t,pts,s,tk,q,lo,hi))!=1:
            return reject(165)
        candidates=[[v for v in sr_order if project_sr(v[3],tk,v[2])==r] for r in (chosen,hi if chosen==lo else lo)]
        if any(len(v)!=1 for v in candidates):
            return reject(168)
        prior,successor=[v[0] for v in candidates]
        if sr_order.index(successor)!=sr_order.index(prior)+1 or sr_order.index(successor)>=sr_order.index(injected):
            return reject(171)
        p,u,b=precise[key]
        if not (0<p<=u<2**63 and u-p==b and 0<=b<=1000000):
            return reject(174)
        if any(v not in wire or wire[v][1]!=1 or wire[v][2]!=entry[3] or events.get((k,wire[v][0]))!=(1,wire[v][2]) for v in (prior,successor)):
            return reject(176)
        if any(interval_status(r-u-entry[3],r-p-entry[3])!=1 for r in (lo,hi)):
            return reject(178)
    if pre_normal:
        print(f"C545D_PRE_NORMAL_MIXED_ORACLE,rows={len(pre_normal)},inside={len(pre_normal)},publication=0")
    schedules=list(rows(source,"C545D_SR_RECOVERY_SCHEDULE",("old_ns","actual_ns","valid")))
    recovery=list(rows(output,"C545D_SHADOW_RECOVERY_ROW",("track","row","ssrc","tick","seq","pts_ns","ref_ns","sr_tick","sr_ntp")))
    mixed_recovery=list(rows(output,"C545D_SHADOW_RECOVERY_MIXED",("track","row","ssrc","tick","seq","pts_ns","lo_ns","hi_ns","chosen_ns")))
    normal_mixed=list(rows(output,"C545D_SHADOW_NORMAL_MIXED",("track","row","ssrc","tick","seq","pts_ns","lo_ns","hi_ns","chosen_ns")))
    normal_keys=unique([((t,row),(s,tk,q,pts,lo,hi,chosen)) for t,row,s,tk,q,pts,lo,hi,chosen in normal_mixed])
    if len(normal_keys)!=len(normal_mixed) or (normal_mixed and not schedules):
        return reject(187)
    if len(mixed_recovery)>1 or (mixed_recovery and not schedules):
        return reject(189)
    mixed_keys=unique([((t,row), (s,tk,q,pts,lo,hi,chosen)) for t,row,s,tk,q,pts,lo,hi,chosen in mixed_recovery])
    if schedules:
        windows=list(rows(source,"C545D_SR_RECOVERY_WINDOW",("ordinal","source_markers")))
        if len(schedules)!=1 or schedules[0][1:]!=(1500000000,1) or len(windows)!=1 or windows[0][0]<2 or not 60<=windows[0][1]<=90:
            return reject(194)
        if len(recovery)<3 or sorted(r[1] for r in recovery)!=list(range(max(r[1] for r in shadow)+1,120)):
            return reject(196)
        seen=set();used_mixed=set();used_normal=set()
        for t,row,s,tk,q,pts,ref,report_tick,report_ntp in recovery:
            key=(t,s,tk,q);sr=(t,s,report_tick,report_ntp)
            if t!=k or s!=ssrc or key in seen or key not in detail or key not in precise or sr not in received or sr not in wire or sr==injected:
                return reject(201)
            seen.add(key)
            entry,_,_,observed,_,_=detail[key]
            p,u,b=precise[key]
            snap=wire[sr]
            if sr_order.index(sr)<=sr_order.index(injected) or project_sr(report_ntp,tk,report_tick)!=ref or entry[0]!=pts:
                return reject(207)
            mixed=mixed_keys.get(((t,row),))
            if mixed is not None:
                ms,mt,mq,mp,lo,hi,chosen=mixed
                bad=project_sr(new,tk,srtick)
                if row!=max(v[1] for v in shadow)+1 or (ms,mt,mq,mp)!=(s,tk,q,pts) or chosen!=ref or bad is None or sorted((bad,ref))!=[lo,hi] or observed not in (lo,hi):
                    return reject(213)
                if parsed.get((k,pts))!=(row,2,lo,hi) or attrs.count((t,pts,s,tk,q,lo,hi))!=1:
                    return reject(215)
                if sr_order.index(sr)!=sr_order.index(injected)+1 or any(sum(project_sr(v[3],tk,v[2])==candidate for v in sr_order)!=1 for candidate in (bad,ref)):
                    return reject(217)
                if interval_status(bad-u-entry[3],bad-p-entry[3])!=-1:
                    return reject(219)
                used_mixed.add((t,row))
            elif ((t,row),) in normal_keys:
                ms,mt,mq,mp,lo,hi,chosen=normal_keys[((t,row),)]
                g=sr_order.index(sr)
                if row<=max(v[1] for v in shadow)+1 or g+1>=len(sr_order) or (ms,mt,mq,mp)!=(s,tk,q,pts) or chosen!=ref or observed not in (lo,hi):
                    return reject(225)
                successor=sr_order[g+1]
                other=project_sr(successor[3],tk,successor[2])
                if other is None or sorted((ref,other))!=[lo,hi] or not 0<hi-lo<=500000 or successor not in wire:
                    return reject(229)
                if parsed.get((k,pts))!=(row,2,lo,hi) or attrs.count((t,pts,s,tk,q,lo,hi))!=1:
                    return reject(231)
                if any(sum(project_sr(v[3],tk,v[2])==candidate for v in sr_order)!=1 for candidate in (ref,other)):
                    return reject(233)
                ssnap=wire[successor]
                if ssnap[1]!=1 or ssnap[2]!=entry[3] or events.get((k,ssnap[0]))!=(1,ssnap[2]):
                    return reject(236)
                if interval_status(other-u-entry[3],other-p-entry[3])!=1:
                    return reject(238)
                used_normal.add((t,row))
            elif observed!=ref:
                return reject(241)
            if not (0<p<=u<2**63 and u-p==b and 0<=b<=1000000 and snap[1]==1 and snap[2]==entry[3] and events.get((k,snap[0]))==(1,snap[2])):
                return reject(243)
            if interval_status(ref-u-entry[3],ref-p-entry[3])!=1:
                return reject(245)
        if len(used_mixed)!=len(mixed_recovery) or len(used_normal)!=len(normal_mixed):
            return reject(247)
        print(f"C545D_SHADOW_RECOVERY_ORACLE,rows={len(recovery)},inside={len(recovery)},publication=0")
    elif recovery:
        return reject(250)
    print(f"C545D_SHADOW_ORACLE,rows={len(shadow)},inside={len(shadow)},publication=0")
    return len(matched),len(boundary)

if __name__=="__main__":
    data=[]
    for path in sys.argv[1:]:
        with open(path,encoding="utf-8-sig",errors="strict") as f:
            data.append(f.readlines())
    if len(data)!=3:
        raise SystemExit("expected source receiver output")
    mixed,boundary=verify(*data)
    print(f"C545D_HOLD_FAULT_QUALIFIED,mixed={mixed},boundary={boundary},admission=0")
    if not (mixed or boundary):
        raise SystemExit("HOLD_FAULT_UNQUALIFIED")
