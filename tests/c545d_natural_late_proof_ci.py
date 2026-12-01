"""CI-only independent arithmetic/provenance check for late source evidence.
No receiver qualification, no physical capture proof. Zero admissions are
reported as zero coverage, not as evidence of a successful late trial.
"""
import sys
import unittest
from pathlib import Path
from c545d_source_latency_correlation_ci import rows, KEY

BOUND=500_000
NS=1_000_000_000
REJECT_FIELDS=("common_mask","precise_mask","legacy_mask","precise_logged","legacy_logged",
               "media_ns","base_ns","run_ns","precise_before_ns","precise_after_ns",
               "legacy_before_ns","legacy_after_ns","publication")

def table(lines, name, fields, keylen=4):
    out={}
    for r in rows(lines,name,fields):
        k=r[:keylen]
        if k in out:
            raise ValueError("duplicate "+name)
        out[k]=r[keylen:]
    return out

def assess(lines):
    observed=table(lines,"C545D_NATURAL_LATE_CLOCK",KEY+(
        "lag_ns","anchor_age_ns","paired","worst_ns","pass","publication"))
    admitted=table(lines,"C545D_NATURAL_LATE_ADMITTED",KEY+(
        "low_ns","high_ns","worst_ns","publication"))
    intervals=table(lines,"C545D_NATURAL_LATE_INTERVALS",KEY+(
        "early_lo","early_hi","late_lo","late_hi","publication"))
    rejected=table(lines,"C545D_SOURCE_OBSERVATION_REJECT",KEY+REJECT_FIELDS)
    if admitted.keys()!=intervals.keys():
        raise ValueError("interval coverage")
    precise={}; latency={}; legacy={}; events={}
    for prefix in ("C545D_SOURCE_","C545D_AUDIO_SOURCE_"):
        for target,suffix,fields,n in (
            (precise,"PRECISE_ROW",KEY+("low_ns","high_ns","bracket_ns"),4),
            (legacy,"CLOCK_ROW",KEY+("low_ns","high_ns","bracket_ns"),4),
            (latency,"LATENCY_JOIN" if "AUDIO" in prefix else "CLOCK_LATENCY_JOIN",
             KEY+("events","valid","latency_ns"),4),
            (events,"LATENCY_EVENT",("track","index","valid","ns"),2)):
            part=table(lines,prefix+suffix,fields,n)
            if target.keys()&part.keys():
                raise ValueError("cross-track duplicate")
            target.update(part)
    counts=[0,0,0]
    for k,(lo,hi,worst,pub) in admitted.items():
        t,s,tick,seq=k
        if not (t in (0,1,2) and 0<=s<2**32 and 0<=tick<2**32 and 0<=seq<65536):
            raise ValueError("RTP identity")
        if k not in observed or k not in rejected or k not in precise or k not in latency or k in legacy:
            raise ValueError("missing or conflicting provenance")
        lag,age,paired,w,passed,p0=observed[k]
        el,eh,ll,lh,p1=intervals[k]
        if not (pub==p0==p1==0 and paired==passed==1 and NS<lag<=3*NS and 0<=age<=250_000_000):
            raise ValueError("clock evidence")
        if not (0<el<=eh<2**63 and 0<ll<=lh<2**63 and
                lo==min(el,ll) and hi==max(eh,lh) and
                worst==w==max(abs(el-lh),abs(eh-ll)) and
                0<=worst<=BOUND and 0<=hi-lo<=BOUND):
            raise ValueError("conservative union")
        common,pr,lr,pl,old,media,base,run,pb,pa,lb,la,p2=rejected[k]
        if not (common==0 and pr==lr==16 and pl==1 and old==p2==0 and
                media==base+run and base>0 and run>=0 and
                pb-media==lag and NS<pb-media<=pa-media<=3*NS and
                0<=pa-pb<=1_000_000 and lb-media>NS and 0<=la-lb<=1_000_000 and
                lh-ll==pa-pb+200 and 200<=eh-el<=1_000_200):
            raise ValueError("pure lateness")
        if precise[k]!=(lo,hi,hi-lo):
            raise ValueError("precise row")
        event,v,n=latency[k]
        if not (event>0 and v==1 and 0<=n<=NS and events.get((t,event))==(1,n)):
            raise ValueError("latency event")
        counts[t]+=1
    return counts

class Tests(unittest.TestCase):
    def fixture(self):
        b=4_000_000_000_000_000_000
        k="track=0,ssrc=7,tick=6000,seq=1"
        return [
          f"C545D_NATURAL_LATE_CLOCK,{k},lag_ns=1200000000,anchor_age_ns=100000000,paired=1,worst_ns=500,pass=1,publication=0",
          f"C545D_NATURAL_LATE_ADMITTED,{k},low_ns={b},high_ns={b+500},worst_ns=500,publication=0",
          f"C545D_NATURAL_LATE_INTERVALS,{k},early_lo={b},early_hi={b+300},late_lo={b+200},late_hi={b+500},publication=0",
          f"C545D_SOURCE_OBSERVATION_REJECT,{k},common_mask=0,precise_mask=16,legacy_mask=16,precise_logged=1,legacy_logged=0,media_ns=2000000000,base_ns=1000000000,run_ns=1000000000,precise_before_ns=3200000000,precise_after_ns=3200000100,legacy_before_ns=3200000000,legacy_after_ns=3200000100,publication=0",
          f"C545D_SOURCE_PRECISE_ROW,{k},low_ns={b},high_ns={b+500},bracket_ns=500",
          f"C545D_SOURCE_CLOCK_LATENCY_JOIN,{k},events=1,valid=1,latency_ns=1000",
          "C545D_SOURCE_LATENCY_EVENT,track=0,index=1,valid=1,ns=1000",
        ]
    def test_valid(self):
        self.assertEqual(assess(self.fixture()),[1,0,0])
        self.assertEqual(assess([]),[0,0,0])
    def test_missing(self):
        s=self.fixture()
        for i in (0,1,2,3,4,5,6):
            with self.subTest(i=i), self.assertRaises(ValueError):
                assess(s[:i]+s[i+1:])
    def test_mutations(self):
        s=self.fixture()
        for i,old,new in ((0,"paired=1","paired=0"),(0,"worst_ns=500","worst_ns=501"),
            (0,"anchor_age_ns=100000000","anchor_age_ns=250000001"),
            (1,"high_ns=4000000000000000500","high_ns=4000000000000000300"),
            (2,"late_hi=4000000000000000500","late_hi=4000000000000000400"),
            (3,"precise_mask=16","precise_mask=20"),(3,"precise_logged=1","precise_logged=0"),
            (4,"bracket_ns=500","bracket_ns=499"),(5,"events=1","events=2"),
            (6,"ns=1000","ns=1001")):
            m=list(s);m[i]=m[i].replace(old,new)
            self.assertNotEqual(m,s)
            with self.subTest(i=i,old=old), self.assertRaises(ValueError):
                assess(m)
        with self.assertRaises(ValueError):
            assess(s+[s[2]])
        with self.assertRaises(ValueError):
            assess(s+[s[4].replace("PRECISE_ROW","CLOCK_ROW")])

if __name__=="__main__":
    if len(sys.argv)==2 and sys.argv[1]=="--selftest":
        unittest.main(argv=[sys.argv[0]])
    elif len(sys.argv)==2:
        counts=assess(Path(sys.argv[1]).read_text(encoding="utf-8-sig").splitlines())
        print(f"C545D_NATURAL_LATE_PROOF_PASS,left={counts[0]},right={counts[1]},audio={counts[2]},coverage={sum(counts)},publication=0")
    else:
        raise SystemExit(2)
