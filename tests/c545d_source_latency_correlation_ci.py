"""CI-only numeric sender latency correlation. No admission or clock mutation."""
import argparse
import re
import statistics
import unittest

def rows(lines, name, fields):
    prefix = name + ","
    pattern = re.compile(prefix + ",".join(f"{f}=(-?[0-9]+)" for f in fields))
    for line in lines:
        line = line.strip()
        if line.startswith(prefix):
            m = pattern.fullmatch(line)
            if not m:
                raise ValueError("bad " + name)
            yield tuple(map(int, m.groups()))

KEY = ("track", "ssrc", "tick", "seq")
def unique(items):
    result, ambiguous = {}, set()
    for *key, value in items:
        key = tuple(key)
        if key in result:
            ambiguous.add(key)
        result[key] = value
    return {k:v for k,v in result.items() if k not in ambiguous}

def correlate(source, receiver, detail=None):
    settings = list(rows(source, "C545D_SOURCE_CLOCK_SETTINGS",
        ("track","valid","managers","bin_send","bin_ntp","session_send","session_ntp")))
    events = {}
    for k,i,valid,ns in rows(source,"C545D_SOURCE_LATENCY_EVENT",("track","index","valid","ns")):
        if k not in (0,1) or not 1<=i<=32 or (k,i) in events:
            raise ValueError("latency event identity")
        events[k,i] = (valid,ns)
    raw = unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_CLOCK_ROW",
        KEY+("low_ns","high_ns","bracket_ns"))])
    latency = unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_CLOCK_LATENCY_JOIN",
        KEY+("events","valid","latency_ns"))])
    recv = unique([(*r[:4],r[4:]) for r in rows(receiver,"C545D_RECEIVER_CLOCK_MARKER",
        KEY+("ref_ns","pts_ns"))])
    result = {}
    for k in (0,1):
        config = [r for r in settings if r[0]==k]
        mode = config[0][5] if len(config)==1 and config[0][1:3]==(1,1) and config[0][3]==config[0][5] and config[0][4]==config[0][6]==0 and config[0][5] in (0,1) else None
        entries=[]; missing=0; unknown=0
        for key,(ref,pts) in recv.items():
            if key[0]!=k: continue
            if key not in raw:
                missing+=1; continue
            lo,hi,width=raw[key]
            if not (0<lo<=hi<2**63 and hi-lo==width and 0<=width<=1000000):
                raise ValueError("clock bracket")
            if not 0<ref<2**63: raise ValueError("reference")
            if mode is None or key not in latency:
                unknown+=1; continue
            i,valid,ns=latency[key]
            if mode==1 and (valid!=1 or events.get((k,i))!=(1,ns) or not 0<=ns<=10**9):
                unknown+=1; continue
            correction=ns if mode==1 else 0
            entry=(pts,ref-hi,ref-lo,correction,ref-hi-correction,ref-lo-correction)
            entries.append(entry)
            if detail is not None:
                detail[key]=(entry,i,width,ref,lo,hi)
        entries.sort()
        result[k]=(mode,entries,missing,unknown)
    return result

def summarize(result):
    for k,(mode,entries,missing,unknown) in result.items():
        print(f"C545D_LATENCY_COVERAGE,track={k},mode={-1 if mode is None else mode},joined={len(entries)},missing={missing},unknown={unknown}")
        if entries:
            def median(col):
                return statistics.median_low([r[col] for r in entries])
            print(f"C545D_LATENCY_RESIDUAL,track={k},rows={len(entries)},latency_median_ns={median(3)},raw_min_ns={min(r[1] for r in entries)},raw_max_ns={max(r[2] for r in entries)},adjusted_min_ns={min(r[4] for r in entries)},adjusted_max_ns={max(r[5] for r in entries)},adjusted_median_low_ns={median(4)},adjusted_median_high_ns={median(5)},certified_bound=0")
    return all(mode is not None and len(entries)>0 for mode,entries,_,_ in result.values())

def report_detail(detail):
    # Preserve bounded per-marker outliers, distinguish sender observation
    # changes from receiver nominal 90kHz steps. No admission decision.
    for track in (0,1):
        ordered=sorted(((key,*value) for key,value in detail.items() if key[0]==track),
                       key=lambda x:x[1][0])
        previous=None
        evidence=[]
        for key,entry,event,width,ref,lo,hi in ordered:
            step=None
            if previous is not None:
                pk,pr,pl,ph,pc=previous
                ticks=(key[2]-pk[2]) & 0xffffffff
                if key[1]==pk[1] and 0<ticks<=90000:
                    nominal=ticks*10**9//90000
                    step=(ref-pr-nominal,lo-ph-nominal,hi-pl-nominal,entry[3]-pc)
            previous=(key,ref,lo,hi,entry[3])
            evidence.append((max(abs(entry[4]),abs(entry[5])),key,entry,event,width,step))
        definite=sum(e[2][4]>500000 or e[2][5]<-500000 for e in evidence)
        pairs=[e[5] for e in evidence if e[5] is not None]
        print(f"C545D_LATENCY_OUTLIER_CENSUS,track={track},rows={len(evidence)},definite_gt500us={definite},pairs={len(pairs)},receiver_step_gt500us={sum(abs(p[0])>500000 for p in pairs)},certified_bound=0")
        for _,key,entry,event,width,step in sorted(evidence,key=lambda e:(-e[0],e[1]))[:8]:
            _,ssrc,tick,seq=key
            valid=int(step is not None)
            dr,sl,sh,dl=step or (0,0,0,0)
            print(f"C545D_LATENCY_OUTLIER,track={track},ssrc={ssrc},tick={tick},seq={seq},pts_ns={entry[0]},event={event},bracket_ns={width},adjusted_low_ns={entry[4]},adjusted_high_ns={entry[5]},step_valid={valid},receiver_step_ns={dr},sender_step_low_ns={sl},sender_step_high_ns={sh},latency_step_ns={dl}")

def report_precise(source,detail):
    # Compare the same marker using the two wall-clock APIs; do not replace
    # the old observation or modify the 500us admission gate.
    precise=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_PRECISE_ROW",
        KEY+("low_ns","high_ns","bracket_ns"))])
    for track in (0,1):
        data=[]
        for key,(entry,event,width,ref,lo,hi) in detail.items():
            if key[0]!=track or key not in precise:
                continue
            p,q,b=precise[key]
            if not (0<p<=q<2**63 and q-p==b and 0<=b<=1000000):
                raise ValueError("precise bracket")
            pl,ph=ref-q-entry[3],ref-p-entry[3]
            data.append((key,entry,pl,ph,p-hi,q-lo,b))
        if not data:
            print(f"C545D_PRECISE_COMPARE,track={track},rows=0,certified_bound=0")
            continue
        outside=lambda lo,hi:lo>500000 or hi< -500000
        print(f"C545D_PRECISE_COMPARE,track={track},rows={len(data)},missing={sum(k[0]==track for k in detail)-len(data)},old_gt500us={sum(outside(e[4],e[5]) for _,e,*_ in data)},precise_gt500us={sum(outside(pl,ph) for _,_,pl,ph,*_ in data)},precise_min_ns={min(x[2] for x in data)},precise_max_ns={max(x[3] for x in data)},precise_median_low_ns={statistics.median_low([x[2] for x in data])},precise_median_high_ns={statistics.median_low([x[3] for x in data])},certified_bound=0")
        for key,e,pl,ph,dl,dh,b in sorted(data,key=lambda x:max(abs(x[1][4]),abs(x[1][5])),reverse=True)[:8]:
            _,ssrc,tick,seq=key
            print(f"C545D_PRECISE_OUTLIER,track={track},ssrc={ssrc},tick={tick},seq={seq},old_low_ns={e[4]},old_high_ns={e[5]},precise_low_ns={pl},precise_high_ns={ph},clock_delta_low_ns={dl},clock_delta_high_ns={dh},bracket_ns={b}")

def report_sr(source,receiver):
    # Exact wire tuple, not generation-time internals. Match only unique
    # sender observations; count missing and duplicate tuples explicitly.
    fields=("track","ssrc","tick","ntp")
    sent=list(rows(source,"C545D_SOURCE_SR",fields+("event","valid","latency_ns")))
    received=list(rows(receiver,"C545D_RECEIVER_SR",fields+("session",)))
    table=unique([(*r[:4],r[4:]) for r in sent])
    for track in (0,1):
        keys={r[:4] for r in received if r[0]==track and r[4]==0}
        matches=keys & table.keys()
        valid=sum(table[k][1]==1 and 0<=table[k][2]<=10**9 for k in matches)
        print(f"C545D_SR_WIRE_JOIN,track={track},sender={sum(r[0]==track for r in sent)},receiver_unique={len(keys)},joined={len(matches)},valid_latency_snapshot={valid},missing={len(keys-matches)},generation_proof=0")
    return table

def project_sr(ntp,tick,sr_tick):
    # Match native sr_project: truncate magnitude before applying sign.
    if not (0<ntp<2**64 and 0<=tick<2**32 and 0<=sr_tick<2**32):
        return None
    delta=(tick-sr_tick)&0xffffffff
    if delta>=2**31:
        delta-=2**32
    if abs(delta)>900000:
        return None
    ns=ntp*10**9//2**32
    step=abs(delta)*10**9//90000
    projected=ns-step if delta<0 else ns+step
    return projected if 0<projected<2**63 else None

def interval_status(lo,hi,bound=500000):
    # Entire interval inside, entire interval outside, or undecidable.
    if lo>hi:
        raise ValueError("interval order")
    if -bound<=lo and hi<=bound:
        return 1
    if lo>bound or hi< -bound:
        return -1
    return 0

def conflict_evidence(source,receiver,detail,wire):
    precise=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_PRECISE_ROW",
        KEY+("low_ns","high_ns","bracket_ns"))])
    received={r[:4] for r in rows(receiver,"C545D_RECEIVER_SR",
        ("track","ssrc","tick","ntp","session")) if r[4]==0}
    events={(k,i):(valid,ns) for k,i,valid,ns in rows(source,"C545D_SOURCE_LATENCY_EVENT",
        ("track","index","valid","ns"))}
    conflicts=list(rows(receiver,"C545D_RECEIVER_CLOCK_CONFLICT",
        KEY+("low_ref_ns","high_ref_ns")))
    seen=set()
    for *key,low,high in conflicts:
        key=tuple(key)
        if key in seen:
            raise ValueError("duplicate conflict")
        seen.add(key)
        track,ssrc,tick,seq=key
        if not 0<low<high<2**63:
            raise ValueError("conflict references")
        if key not in detail or key not in precise:
            yield (key,None)
            continue
        entry,event,width,ref,_,_=detail[key]
        p,q,b=precise[key]
        if not (0<p<=q<2**63 and q-p==b and 0<=b<=1000000):
            raise ValueError("conflict precise bracket")
        if ref not in (low,high):
            yield (key,None)
            continue
        correction=entry[3]
        candidates=[]
        for candidate in (low,high):
            matched=[]
            for sr,snapshot in wire.items():
                if sr[:2]!=(track,ssrc) or sr not in received:
                    continue
                if project_sr(sr[3],tick,sr[2])!=candidate:
                    continue
                idx,valid,latency=snapshot
                # Same observed latency and valid event identity required.
                # Wire snapshot cannot establish private generation state.
                if valid==1 and 0<=latency<=10**9 and events.get((track,idx))==(1,latency) and latency==correction:
                    matched.append(sr)
            lo,hi=candidate-q-correction,candidate-p-correction
            candidates.append((lo,hi,interval_status(lo,hi),len(matched)))
        yield (key,(high-low,b,*candidates))

def report_conflicts(source,receiver,detail,wire):
    results=list(conflict_evidence(source,receiver,detail,wire))
    qualified=0
    for key,result in results:
        track,ssrc,tick,seq=key
        prefix=f"C545D_PRECISE_CONFLICT,track={track},ssrc={ssrc},tick={tick},seq={seq}"
        if result is None:
            print(prefix+",joined=0,certified_bound=0,generation_proof=0,mutation=0")
            continue
        span,b,low,high=result
        qualified+=1
        print(prefix+f",joined=1,span_ns={span},bracket_ns={b},low_residual_min_ns={low[0]},low_residual_max_ns={low[1]},low_status={low[2]},low_sr_matches={low[3]},high_residual_min_ns={high[0]},high_residual_max_ns={high[1]},high_status={high[2]},high_sr_matches={high[3]},certified_bound=0,generation_proof=0,mutation=0")
    print(f"C545D_PRECISE_CONFLICT_CENSUS,conflicts={len(results)},joined={qualified},missing={len(results)-qualified},mutation=0")

def fault_evidence(source,receiver,detail,wire):
    fields=("track","ssrc","tick","ntp","session")
    received={r[:4] for r in rows(receiver,"C545D_RECEIVER_SR",fields) if r[4]==0}
    faults=list(rows(source,"C545D_SR_FAULT",
        ("track","ssrc","tick","original_ntp","shifted_ntp","delta_fixed")))
    if len(faults)!=1 or any(x.startswith("C545D_SR_FAULT_ERROR,") for x in source):
        return (len(faults),0,0,0,0)
    k,ssrc,tick,old,new,delta=faults[0]
    key=(k,ssrc,tick,new)
    if k!=1 or new-old!=delta or delta!=5969532 or key not in wire or key not in received:
        return (1,0,0,0,0)
    precise=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_PRECISE_ROW",
        KEY+("low_ns","high_ns","bracket_ns"))])
    matches=0; outside=0; original_inside=0
    for marker,(entry,event,width,ref,_,_) in detail.items():
        if marker[:2]!=(k,ssrc) or marker not in precise:
            continue
        new_ref=project_sr(new,marker[2],tick)
        old_ref=project_sr(old,marker[2],tick)
        if new_ref is None or old_ref is None or ref!=new_ref:
            continue
        p,q,b=precise[marker]
        if not (0<p<=q<2**63 and q-p==b and 0<=b<=1000000):
            raise ValueError("fault precise bracket")
        matches+=1
        outside+=interval_status(new_ref-q-entry[3],new_ref-p-entry[3])==-1
        original_inside+=interval_status(old_ref-q-entry[3],old_ref-p-entry[3])==1
    return (1,1,matches,outside,original_inside)

class Test(unittest.TestCase):
    def setUp(self):
        self.s=[];self.r=[]
        for k in (0,1):
            self.s += [f"C545D_SOURCE_CLOCK_SETTINGS,track={k},valid=1,managers=1,bin_send=1,bin_ntp=0,session_send=1,session_ntp=0",
              f"C545D_SOURCE_LATENCY_EVENT,track={k},index=1,valid=1,ns=87000000",
              f"C545D_SOURCE_CLOCK_ROW,track={k},ssrc=7,tick=6,seq=1,low_ns=4000000000000000000,high_ns=4000000000000000300,bracket_ns=300",
              f"C545D_SOURCE_CLOCK_LATENCY_JOIN,track={k},ssrc=7,tick=6,seq=1,events=1,valid=1,latency_ns=87000000"]
            self.r += [f"C545D_RECEIVER_CLOCK_MARKER,track={k},ssrc=7,tick=6,seq=1,ref_ns=4000000000087000100,pts_ns=0"]
    def test_exact_integer(self):
        result=correlate(self.s,self.r)
        self.assertEqual(result[0][1][0][4:],(-200,100))
        self.assertTrue(summarize(result))
    def test_unknown(self):
        for s in (self.s+[self.s[0]],self.s+[self.s[2]],self.s+[self.s[3]], [x for x in self.s if x!=self.s[1]], [x.replace("session_ntp=0","session_ntp=2") for x in self.s]):
            self.assertFalse(correlate(s,self.r)[0][1])
    def test_detail_and_wire(self):
        import contextlib
        import io
        detail={}
        correlate(self.s,self.r,detail)
        self.assertEqual(len(detail),2)
        source=["C545D_SOURCE_SR,track=0,ssrc=7,tick=6,ntp=10,event=1,valid=1,latency_ns=87000000"]
        receiver=["C545D_RECEIVER_SR,track=0,ssrc=7,tick=6,ntp=10,session=0"]
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            report_detail(detail)
            self.assertEqual(len(report_sr(source,receiver)),1)
            self.assertEqual(len(report_sr(source+source,receiver)),0)
        self.assertIn("joined=1,valid_latency_snapshot=1,missing=0",out.getvalue())
        self.assertIn("joined=0,valid_latency_snapshot=0,missing=1",out.getvalue())
        self.assertIn("adjusted_low_ns=-200,adjusted_high_ns=100",out.getvalue())
    def test_precise_pair(self):
        import contextlib
        import io
        detail={}
        correlate(self.s,self.r,detail)
        src=["C545D_SOURCE_PRECISE_ROW,track=0,ssrc=7,tick=6,seq=1,low_ns=4000000000000000100,high_ns=4000000000000000200,bracket_ns=100"]
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            report_precise(src,detail)
        self.assertIn("precise_min_ns=-100,precise_max_ns=0",out.getvalue())
        self.assertIn("clock_delta_low_ns=-200,clock_delta_high_ns=200",out.getvalue())
        with self.assertRaises(ValueError):
            report_precise([src[0].replace("bracket_ns=100","bracket_ns=99")],detail)
    def test_sr_projection_saved_synthetic_wire(self):
        # Exact two SR tuples from hosted loopback CI 46604149881.
        self.assertEqual(project_sr(17201779488004153429,376168330,375723451),4005101395127038999)
        self.assertEqual(project_sr(17201779509252984435,376168330,376168711),4005101395127084666)
        self.assertEqual(project_sr(2**32,0,0xffffffff),1000011111)
        self.assertEqual(project_sr(2**32,0xffffffff,0),999988889)
        self.assertIsNone(project_sr(2**32,900001,0))
    def test_interval_classification(self):
        self.assertEqual(interval_status(-500000,500000),1)
        self.assertEqual(interval_status(500001,500002),-1)
        self.assertEqual(interval_status(-500002,-500001),-1)
        self.assertEqual(interval_status(499999,500001),0)
        self.assertEqual(interval_status(-500001,-499999),0)
        with self.assertRaises(ValueError):
            interval_status(1,0)
    def test_conflict_candidates(self):
        detail={}
        correlate(self.s,self.r,detail)
        base=4000000000000000000
        precise=f"C545D_SOURCE_PRECISE_ROW,track=0,ssrc=7,tick=6,seq=1,low_ns={base},high_ns={base+300},bracket_ns=300"
        low=base+87000100
        # Controlled larger transitions, both signs, not a camera bound.
        for offset in (45667,1389890,-1389890):
            a,b=sorted((low,low+offset))
            conflict=f"C545D_RECEIVER_CLOCK_CONFLICT,track=0,ssrc=7,tick=6,seq=1,low_ref_ns={a},high_ref_ns={b}"
            result=list(conflict_evidence(self.s+[precise],self.r+[conflict],detail,{}))
            self.assertEqual(len(result),1)
            span,_,left,right=result[0][1]
            self.assertEqual(span,abs(offset))
            self.assertEqual((left[2],right[2]),(1,1) if offset==45667 else (1,-1) if offset>0 else (-1,1))
            self.assertEqual((left[3],right[3]),(0,0))
            self.assertIsNone(list(conflict_evidence(self.s+[precise,precise],self.r+[conflict],detail,{}))[0][1])
    def test_controlled_fault_wire(self):
        # Construct exact NTP projection and paired precise observation.
        old=4000000000*2**32
        new=old+5969532
        projected=project_sr(new,6,6)
        original=project_sr(old,6,6)
        key=(1,7,6,1)
        detail={key:((0,0,0,0,0,0),1,0,projected,original,original)}
        source=[f"C545D_SR_FAULT,track=1,ssrc=7,tick=6,original_ntp={old},shifted_ntp={new},delta_fixed=5969532",
                f"C545D_SOURCE_PRECISE_ROW,track=1,ssrc=7,tick=6,seq=1,low_ns={original},high_ns={original},bracket_ns=0"]
        wire={(1,7,6,new):(1,1,0)}
        receiver=[f"C545D_RECEIVER_SR,track=1,ssrc=7,tick=6,ntp={new},session=0"]
        self.assertEqual(fault_evidence(source,receiver,detail,wire),(1,1,1,1,1))
        self.assertEqual(fault_evidence(source,[],detail,wire),(1,0,0,0,0))
    def test_capture_mode(self):
        s=[x.replace("bin_send=1","bin_send=0").replace("session_send=1","session_send=0") for x in self.s]
        self.assertEqual(correlate(s,self.r)[0][1][0][3],0)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--expect-sr-fault",action="store_true")
    p.add_argument("source",nargs="?");p.add_argument("receiver",nargs="?")
    a=p.parse_args()
    if a.selftest:
        unittest.main(argv=["selftest"])
    else:
        with open(a.source,encoding="utf-8-sig",errors="strict") as s,open(a.receiver,encoding="utf-8-sig",errors="strict") as r:
            source,receiver=s.readlines(),r.readlines()
            detail={}
            result=correlate(source,receiver,detail)
            report_detail(detail)
            report_precise(source,detail)
            wire=report_sr(source,receiver)
            report_conflicts(source,receiver,detail,wire)
            if a.expect_sr_fault:
                faults,joined,markers,outside,original_inside=fault_evidence(source,receiver,detail,wire)
                print(f"C545D_SR_FAULT_CENSUS,faults={faults},wire_joined={joined},marker_matches={markers},outside={outside},original_inside={original_inside},mutation=0,certified_bound=0")
                if not (faults==joined==1 and markers>0 and outside>0 and original_inside>0):
                    raise SystemExit("SR_FAULT_COVERAGE_UNQUALIFIED")
        if not summarize(result):
            raise SystemExit("LATENCY_UNQUALIFIED_COVERAGE")
