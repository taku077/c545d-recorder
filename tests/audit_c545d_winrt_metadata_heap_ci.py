#!/usr/bin/env python3
"""Strict metadata boundary arithmetic; gaps include unmeasured XML and cleanup."""
import argparse
import re
from pathlib import Path
from patch_c545d_winrt_metadata_heap_ci import NAMES
from audit_c545d_uwp_heap_phase_ci import CACHE, BRIDGE, RES, point, delta, total, fmt, need
V=r",ok=([01]),allocated=(\d+),committed=(\d+),reserved=(\d+)"
SCAN=re.compile(r"C545D_META_SCAN,scan=(\d+),point=(\d+)"+V)
PKG=re.compile(r"C545D_META_POINT,scan=(\d+),package=(\d+),point=(\d+)"+V)
END=re.compile(r"C545D_META_END,scan=(\d+),seen=(\d+),overflow=([01]),raw_result=([01])")
PATTERNS=(SCAN,PKG,END,CACHE,BRIDGE,RES)
def evidence(raw):
    rows=[l for l in raw.splitlines() if any(p.fullmatch(l) for p in PATTERNS)]
    need(0<len(rows)<=2700,"evidence_bound")
    return rows
def parse(raw,arm):
    scans=[];a=None;cache=[];bridge=[]
    for l in raw.splitlines():
        for prefix,rx in (("C545D_META_SCAN,",SCAN),("C545D_META_POINT,",PKG),("C545D_META_END,",END),("C545D_DISPLAY_CACHE,",CACHE),("C545D_WINRT_BRIDGE,",BRIDGE)):
            if not l.startswith(prefix):continue
            m=rx.fullmatch(l);need(m is not None,"format")
            v=tuple(map(int,m.groups()))
            if rx is CACHE:cache.append(v);continue
            if rx is BRIDGE:bridge.append(v);continue
            if rx is SCAN and v[1]==0:
                need(a is None and v[0]==len(scans)+1 and len(scans)<(3 if arm else 1),"scan_order")
                a={"id":v[0],"points":[],"packages":[]}
            need(a is not None and v[0]==a["id"],"scan_scope")
            if rx is SCAN:
                need(not a["packages"] and v[1]==len(a["points"])<3,"scan_point")
                a["points"].append(point(v[2:]))
            elif rx is PKG:
                need(len(a["points"])==3,"outer_coverage")
                i,k=v[1:3]
                if k==0:
                    need(i==len(a["packages"])<64 and (not i or len(a["packages"][-1])==13),"package_order")
                    a["packages"].append([])
                need(i==len(a["packages"])-1 and k==len(a["packages"][i])<13,"point_order")
                a["packages"][i].append(point(v[3:]))
            else:
                need(len(a["points"])==3 and v[1]==len(a["packages"]) and 0<v[1]<=64 and v[2:]==(0,1) and all(len(p)==13 for p in a["packages"]),"scan_end")
                scans.append(a);a=None
    n=18 if arm else 1
    need(a is None and len(scans)==(3 if arm else 1) and len(cache)==len(bridge)==n,"coverage")
    need([b[0] for b in bridge]==list(range(1,n+1)) and all(b[1:]==(0,0,0,1) for b in bridge),"bridge")
    need(all(0<=h<2**64 and 0<=m<2**64 and 0<e<=1024 for h,m,e in cache),"cache_range")
    need(all(b[0]>=a[0] and b[1]>=a[1] for a,b in zip(cache,cache[1:])) and cache[-1][1]>0 and (not arm or cache[-1][0]>0),"cache")
    prev=0
    for i,(h,m,_) in enumerate(cache[:len(scans)]):
        need(h+m-prev==len(scans[i]["packages"]),"package_coverage");prev=h+m
    return scans

def audit(raw,arm):
    for a in parse(raw,arm):
        s=a["id"];p=a["packages"];q=a["points"]
        rows=[[delta(v[k-1],v[k]) for v in p] for k in range(1,13)]
        sums=[total(v) for v in rows];meta=total(sums)
        setup=delta(q[0],q[1]);gaps=total([delta(q[1],p[0][0])]+[delta(x[-1],y[0]) for x,y in zip(p,p[1:])]);tail=delta(p[-1][-1],q[2]);net=delta(q[0],q[2])
        need(total([setup,gaps,tail,meta])==net,"telescoping")
        yield f"C545D_META_SUM,scan={s},packages={len(p)},net={fmt(net)},metadata={fmt(meta)},setup={fmt(setup)},gaps_unmeasured={fmt(gaps)},tail_unmeasured={fmt(tail)}"
        for k,(ds,d) in enumerate(zip(rows,sums),1):
            pos=sum(max(0,x[1]) for x in ds);neg=sum(min(0,x[1]) for x in ds)
            yield f"C545D_META_API,scan={s},phase={NAMES[k]},net={fmt(d)},commit_positive={pos},commit_negative={neg},changed_packages={sum(x[1]!=0 for x in ds)}"
        # Per-package positive/negative events retained in evidence; no owner claim.
        yield f"C545D_META_PEAK,scan={s},allocated={max(x[0] for x in q+[x for v in p for x in v])},committed={max(x[1] for x in q+[x for v in p for x in v])},sampled_only=1"
    yield f"C545D_META_AUDIT_PASS,arm={arm},scans={3 if arm else 1},points=13,ownership_proven=0"

def fixture(arm=1):
    rows=[]
    for s in range(1,19 if arm else 2):
        rows.extend([f"C545D_DISPLAY_CACHE,hits={(s-1)*2},misses=2,entries=2",f"C545D_WINRT_BRIDGE,scans={s},injections=0,evictions=0,errors=0,ready=1"])
        if s>3:continue
        def v(a,c):return f"ok=1,allocated={a},committed={c},reserved=1000"
        for k,(a,c) in enumerate(((100,200),(110,210),(110,240))):
            rows.append(f"C545D_META_SCAN,scan={s},point={k},"+v(a,c))
        for i in range(2):
            for k in range(13):
                rows.append(f"C545D_META_POINT,scan={s},package={i},point={k},"+v(110+k%2,210+i*10+(20 if k==8 else 10 if k>=9 else 0)))
        rows.append(f"C545D_META_END,scan={s},seen=2,overflow=0,raw_result=1")
    return "\n".join(rows)
def selftest():
    raw=fixture();a=list(audit(raw,1))
    need(len(a)==43 and len(list(audit(fixture(0),0)))==15,"summary_count")
    need(any("phase=installed_location,net=-2:40:0,commit_positive=40,commit_negative=0" in l for l in a),"increase")
    need(any("phase=storage_qi,net=2:-20:0,commit_positive=0,commit_negative=-20" in l for l in a),"decrease")
    need(list(audit("\n".join(evidence(raw)),1))==a,"replay")
    failed=raw.replace("point=0,ok=1","point=0,ok=0",1)
    need(any("ok=0" in l for l in evidence(failed)),"retain_failed")
    for bad in (failed,raw.replace("point=0,ok=1","point=1,ok=1",1),raw.replace("seen=2,overflow=0","seen=2,overflow=1",1),raw.replace("hits=0,misses=2","hits=0,misses=3",1),raw.replace("raw_result=1","raw_result=0",1),raw.replace("reserved=1000","reserved=10",1),raw+"\n"+raw,raw.replace("package=0,point=12","package=0,point=11",1)):
        need(bad!=raw,"mutation")
        try:list(audit(bad,1))
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_META_AUDIT_SELFTEST_PASS,positive=5,negative=8")

def main():
    p=argparse.ArgumentParser();p.add_argument("--selftest",action="store_true");p.add_argument("--input",type=Path);p.add_argument("--arm",type=int,choices=(0,1));p.add_argument("--evidence",action="store_true");a=p.parse_args()
    if a.selftest:selftest()
    elif a.input:
        need(a.input.stat().st_size<=1_000_000,"size")
        raw=a.input.read_text(encoding="utf-8-sig")
        if a.evidence:
            for l in evidence(raw):print(l)
        else:
            need(a.arm is not None,"arm")
            for l in audit(raw,a.arm):print(l)
    else:p.error("mode")
if __name__=="__main__":main()
