"""Independent sender observation census for every mapped video row.
This is synthetic loopback timing evidence, not physical capture truth,
audio verification or permission to publish. No missing rows silently pass.
"""
import sys
import unittest
from c545d_source_latency_correlation_ci import rows, unique, KEY, interval_status

def assess(source, output, expected=120):
    sent=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_PRECISE_ROW",KEY+("low_ns","high_ns","bracket_ns"))])
    latency=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_SOURCE_CLOCK_LATENCY_JOIN",KEY+("events","valid","latency_ns"))])
    events=unique([(k,i,(v,n)) for k,i,v,n in rows(source,"C545D_SOURCE_LATENCY_EVENT",("track","index","valid","ns"))])
    settings=list(rows(source,"C545D_SOURCE_CLOCK_SETTINGS",("track","valid","managers","bin_send","bin_ntp","session_send","session_ntp")))
    joins=list(rows(output,"C545D_EPOCH_VIDEO_JOIN",("track","row","ssrc","tick","seq","decoded_pts_ns")))
    maps=list(rows(output,"C545D_EPOCH_VIDEO_MAP",("track","row","decoded_pts_ns","reference_ns","mapped_ns","inferred")))
    anchors=list(rows(output,"C545D_FULL_EPOCH_ANCHOR",("ref_ns","run_ns","shared_shift_ns","trusted_real_domain")))
    if len(anchors)!=1 or anchors[0][3]!=0 or len(maps)!=2*expected:
        raise ValueError("epoch map coverage")
    anchor,run,_,_=anchors[0]
    if not (0<anchor<2**63 and 0<=run<2**63):
        raise ValueError("epoch anchor")
    if any(r[0] not in (0,1) or not 0<=r[1]<expected for r in joins+maps):
        raise ValueError("track/row")
    jm=unique([(t,i,(s,tk,q,p)) for t,i,s,tk,q,p in joins])
    mm=unique([(t,i,(p,ref,mapped,inf)) for t,i,p,ref,mapped,inf in maps])
    if len(mm)!=2*expected:
        raise ValueError("duplicate map")
    results=[]
    for k in (0,1):
        config=[r for r in settings if r[0]==k]
        mode=config[0][5] if len(config)==1 and config[0][1:3]==(1,1) and config[0][3]==config[0][5] and config[0][4]==config[0][6]==0 and config[0][5] in (0,1) else None
        c=dict(rows=expected,inferred=0,joined=0,inside=0,outside=0,ambiguous=0,missing=0,inferred_inside=0,inferred_missing=0,max_abs_ns=0)
        previous=None
        used=set()
        for i in range(expected):
            pts,ref,mapped,inf=mm[k,i]
            if inf not in (0,1) or not 0<ref<2**63 or not 0<=mapped<2**63 or mapped!=run+ref-anchor:
                raise ValueError("mapped reference")
            c["inferred"]+=inf
            ident=jm.get((k,i))
            valid=False
            if ident:
                s,tick,seq,p=ident
                key=(k,s,tick,seq)
                valid=(p==pts and 0<=tick<2**32 and 0<=seq<65536 and key not in used)
                if valid and previous is not None:
                    valid=(s==previous[0] and ((tick-previous[1])&0xffffffff)==6000 and 1<=((seq-previous[2])&65535)<=128)
                used.add(key)
                previous=(s,tick,seq)
            else:
                previous=None
            if valid:
                c["joined"]+=1
            if not valid or mode is None or key not in sent or key not in latency:
                reason="identity" if not valid else "settings" if mode is None else "precise_missing" if key not in sent else "latency_missing"
                print(f"C545D_EPOCH_VIDEO_MISSING,track={k},row={i},reason={reason},identity={ident}")
                c["missing"]+=1;c["inferred_missing"]+=inf
                continue
            p,q,b=sent[key]
            event,v,ns=latency[key]
            if not (0<p<=q<2**63 and q-p==b and 0<=b<=1000000) or (mode==1 and (v!=1 or not 0<=ns<=10**9 or events.get((k,event))!=(1,ns))):
                print(f"C545D_EPOCH_VIDEO_MISSING,track={k},row={i},reason=bracket_or_latency_invalid,identity={ident},bracket_ns={b},event={event},valid={v},latency_ns={ns}")
                c["missing"]+=1;c["inferred_missing"]+=inf
                continue
            corr=ns if mode else 0
            lo,hi=ref-q-corr,ref-p-corr
            status=interval_status(lo,hi)
            c["max_abs_ns"]=max(c["max_abs_ns"],abs(lo),abs(hi))
            c[{1:"inside",-1:"outside",0:"ambiguous"}[status]]+=1
            if status==1:c["inferred_inside"]+=inf
            if status!=1:
                print(f"C545D_EPOCH_VIDEO_OUTLIER,track={k},row={i},inferred={inf},low_ns={lo},high_ns={hi},status={status}")
        results.append(c)
    return results

class Tests(unittest.TestCase):
    def fixture(self):
        s=[];o=["C545D_FULL_EPOCH_ANCHOR,ref_ns=4000000000000000000,run_ns=0,shared_shift_ns=0,trusted_real_domain=0"]
        for k in (0,1):
            s.append(f"C545D_SOURCE_CLOCK_SETTINGS,track={k},valid=1,managers=1,bin_send=1,bin_ntp=0,session_send=1,session_ntp=0")
            s.append(f"C545D_SOURCE_LATENCY_EVENT,track={k},index=1,valid=1,ns=1000")
            for i in range(2):
                ref=4000000000000000000+i*66666666
                key=f"track={k},ssrc=1,tick={i*6000},seq={i}"
                s.append(f"C545D_SOURCE_PRECISE_ROW,{key},low_ns={ref-1100},high_ns={ref-900},bracket_ns=200")
                s.append(f"C545D_SOURCE_CLOCK_LATENCY_JOIN,{key},events=1,valid=1,latency_ns=1000")
                o.append(f"C545D_EPOCH_VIDEO_JOIN,track={k},row={i},ssrc=1,tick={i*6000},seq={i},decoded_pts_ns={i}")
                o.append(f"C545D_EPOCH_VIDEO_MAP,track={k},row={i},decoded_pts_ns={i},reference_ns={ref},mapped_ns={i*66666666},inferred={1-i}")
        return s,o
    def test_complete(self):
        s,o=self.fixture()
        self.assertTrue(all(x["inside"]==2 and x["inferred_inside"]==1 for x in assess(s,o,2)))
    def test_missing_and_duplicate(self):
        s,o=self.fixture()
        for bad in (s[:2]+s[3:],s+[s[2]]):
            self.assertEqual(assess(bad,o,2)[0]["missing"],1)
        self.assertEqual(assess(s,o+[o[1]],2)[0]["missing"],1)
    def test_outside(self):
        s,o=self.fixture()
        s[2]=s[2].replace("3999999999999998900","3999999999998998900").replace("3999999999999999100","3999999999998999100")
        self.assertEqual(assess(s,o,2)[0]["outside"],1)
    def test_inconsistent_mapping(self):
        s,o=self.fixture()
        o[2]=o[2].replace("mapped_ns=0","mapped_ns=1")
        with self.assertRaises(ValueError):assess(s,o,2)

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:
        unittest.main(argv=[sys.argv[0]])
    elif len(sys.argv)==3:
        with open(sys.argv[1],encoding="utf-8-sig") as f:source=f.readlines()
        with open(sys.argv[2],encoding="utf-8-sig") as f:output=f.readlines()
        result=assess(source,output)
        for k,c in enumerate(result):
            print(f"C545D_EPOCH_VIDEO_ORACLE,track={k},"+",".join(f"{a}={b}" for a,b in c.items()))
        complete=int(all(c["inside"]==c["rows"] and c["joined"]==c["rows"] for c in result))
        print(f"C545D_EPOCH_VIDEO_ORACLE_RESULT,all_video_inside={complete},audio_qualified=0,physical_sync_proof=0,publication=0")
    else:
        raise SystemExit("expected --selftest or source output")
