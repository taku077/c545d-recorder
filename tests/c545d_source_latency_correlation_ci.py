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

def correlate(source, receiver):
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
            entries.append((pts,ref-hi,ref-lo,correction,ref-hi-correction,ref-lo-correction))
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
    def test_capture_mode(self):
        s=[x.replace("bin_send=1","bin_send=0").replace("session_send=1","session_send=0") for x in self.s]
        self.assertEqual(correlate(s,self.r)[0][1][0][3],0)

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("source",nargs="?");p.add_argument("receiver",nargs="?")
    a=p.parse_args()
    if a.selftest:
        unittest.main(argv=["selftest"])
    else:
        with open(a.source,encoding="utf-8-sig",errors="strict") as s,open(a.receiver,encoding="utf-8-sig",errors="strict") as r:
            result=correlate(s.readlines(),r.readlines())
        if not summarize(result):
            raise SystemExit("LATENCY_UNQUALIFIED_COVERAGE")
