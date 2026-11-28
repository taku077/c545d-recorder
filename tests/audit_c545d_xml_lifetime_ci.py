#!/usr/bin/env python3
"""Audit bounded XML lifecycle census. Counts are not object identity or byte attribution."""
import argparse
import re
from pathlib import Path
from patch_c545d_xml_lifetime_ci import STREAM_NAMES, PARSER_NAMES

def need(ok, why):
    if not ok:
        raise ValueError(why)

def pattern(prefix,names):
    return re.compile(prefix+","+",".join(n+r"=(\d+)" for n in names))

P=pattern("C545D_XML_PARSER",PARSER_NAMES)
S=pattern("C545D_XML_STREAM",STREAM_NAMES)
B=pattern("C545D_WINRT_BRIDGE",("scans","injections","evictions","errors","ready"))
C=pattern("C545D_DISPLAY_CACHE",("hits","misses","entries"))
MAX=2**31-1

def check(p,s):
    # Signed conservation residuals: retain nonzero values, never silently drop.
    return (
        p["attempt"]-p["open_ok"]-p["open_fail"],
        p["open_ok"]-p["stream_ok"]-p["stream_fail"],
        p["stream_ok"]-p["reader_ok"]-p["reader_fail"],
        p["reader_ok"]-p["input_ok"]-p["input_fail"],
        p["reader_ok"]-p["reader_release"],
        p["stream_ok"]-p["stream_release"],
        p["input_ok"]-p["parse_ok"]-p["parse_fail"],
        p["stream_fail"]-p["direct_close_ok"]-p["direct_close_fail"],
        p["stream_ok"]-s["born"],
        p["stream_fail"]-s["constructor_fail"],
        s["born"]-s["final"],
        s["add"]-s["release"],
        s["final"]-s["close_ok"]-s["close_fail"],
    )

def parse(raw,arm):
    blocks=[]; pending=None; caches=[]; bridges=[]
    for row in raw.splitlines():
        for prefix,regex in (("C545D_XML_PARSER,",P),("C545D_XML_STREAM,",S),("C545D_WINRT_BRIDGE,",B),("C545D_DISPLAY_CACHE,",C)):
            if not row.startswith(prefix):
                continue
            m=regex.fullmatch(row)
            need(m is not None,"format")
            vals=tuple(map(int,m.groups()))
            need(all(0<=v<=MAX for v in vals),"counter_range")
            if regex is P:
                need(pending is None,"parser_order")
                pending=vals
            elif regex is S:
                need(pending is not None,"stream_order")
                blocks.append((pending,vals))
                pending=None
            elif regex is B:
                bridges.append(vals)
            else:
                caches.append(vals)
    n=18 if arm else 1
    need(pending is None and len(blocks)==len(caches)==len(bridges)==n,"coverage")
    need([v[0] for v in bridges]==list(range(1,n+1)),"bridge_order")
    need(all(v[1:]==(0,0,0,1) for v in bridges),"bridge_state")
    need(all(0<v[2]<=1024 for v in caches) and caches[-1][1]>0 and (not arm or caches[-1][0]>0),"cache_active")
    need(all(b[0]>=a[0] and b[1]>=a[1] for a,b in zip(caches,caches[1:])),"cache_order")
    prevp=(0,)*len(PARSER_NAMES);prevs=(0,)*len(STREAM_NAMES);prevc=(0,0,0)
    result=[]
    for i,((pv,sv),cache) in enumerate(zip(blocks,caches),1):
        dp=tuple(x-y for x,y in zip(pv,prevp)); ds=tuple(x-y for x,y in zip(sv,prevs))
        need(min(dp+ds)>=0,"counter_decrease")
        p=dict(zip(PARSER_NAMES,pv));s=dict(zip(STREAM_NAMES,sv))
        window=check(dict(zip(PARSER_NAMES,dp)),dict(zip(STREAM_NAMES,ds)))
        total=check(p,s)
        # All enumerated packages should attempt a manifest parse in this
        # native-path-off / skip-manifest-off normal configuration.
        packages=cache[0]+cache[1]-prevc[0]-prevc[1]
        gap=int(packages<=0 or packages!=dp[0] or dp[1]<=0 or dp[3]<=0 or dp[5]<=0 or dp[7]<=0)
        result.append((dp,ds,total,window,gap,packages))
        prevp,prevs,prevc=pv,sv,cache
    return result

def report(raw,arm):
    rr=parse(raw,arm)
    fmt=lambda v:":".join(map(str,v))
    for i,(p,s,t,w,g,n) in enumerate(rr,1):
        yield f"C545D_XML_SCAN,seq={i},parser={fmt(p)},stream={fmt(s)},cumulative_residual={fmt(t)},window_residual={fmt(w)},coverage_gap={g},packages={n}"
    p=tuple(map(sum,zip(*(x[0] for x in rr))))
    s=tuple(map(sum,zip(*(x[1] for x in rr))))
    yield f"C545D_XML_TOTAL,arm={arm},parser={fmt(p)},stream={fmt(s)},residual={fmt(rr[-1][2])}"
    yield (f"C545D_XML_AUDIT_PASS,arm={arm},scans={len(rr)},"
           f"residual_scans={sum(any(x[2]) or any(x[3]) for x in rr)},"
           f"coverage_gaps={sum(x[4] for x in rr)},close_failures={p[14]+s[5]},"
           "reader_destruction_proven=0")

def fixture(arm=0,anomaly=False,failures=False):
    rows=[]
    for i in range(1,19 if arm else 2):
        n=2*i
        # Balanced test with optional open failure per scan, no fabricated release.
        opened=i if failures else n
        p=(n,opened,n-opened,opened,0,opened,0,opened,0,opened,opened,opened,0,0,0)
        final=opened-1 if anomaly and i==1 else opened
        s=(opened,final,opened*2,opened*2-(opened-final),final,0,0,0,0,0)
        rows += [f"C545D_DISPLAY_CACHE,hits={n-2},misses=2,entries=2",
                 f"C545D_WINRT_BRIDGE,scans={i},injections=0,evictions=0,errors=0,ready=1",
                 "C545D_XML_PARSER,"+",".join(f"{k}={v}" for k,v in zip(PARSER_NAMES,p)),
                 "C545D_XML_STREAM,"+",".join(f"{k}={v}" for k,v in zip(STREAM_NAMES,s))]
    return "\n".join(rows)

def selftest():
    need(len(list(report(fixture(),0)))==3,"control")
    need(len(list(report(fixture(1),1)))==20,"registry")
    need("residual_scans=2" in list(report(fixture(1,True),1))[-1],"transient_residual")
    need("residual_scans=0" in list(report(fixture(1,failures=True),1))[-1],"open_fail")
    raw=fixture()
    for bad in (raw.rsplit("\n",1)[0],raw+"\n"+raw,
                raw.replace("born=2","born=-2"),raw.replace("scans=1","scans=2"),
                raw.replace("ready=1","ready=0"),raw.replace("final=2","final=2147483648"),
                fixture(1).replace("born=4,","born=1,",1)):
        try: parse(bad,1 if "scans=18" in bad else 0)
        except ValueError: continue
        raise ValueError("negative accepted")
    print("C545D_XML_AUDIT_SELFTEST_PASS,positive=4,negative=7")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    p.add_argument("--arm",type=int,choices=(0,1))
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.input is not None and a.arm is not None:
        need(a.input.stat().st_size<=1_000_000,"size")
        for row in report(a.input.read_text(encoding="utf-8-sig"),a.arm): print(row)
    else: p.error("mode")
if __name__=="__main__": main()
