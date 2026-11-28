#!/usr/bin/env python3
"""Audit bounded UWP default-heap snapshots; no allocation-owner inference."""
import argparse
import re
from pathlib import Path
from patch_c545d_uwp_heap_phase_ci import SLOTS
from audit_c545d_capacity_smoke_ci import RES

V=r",ok=([01]),allocated=(\d+),committed=(\d+),reserved=(\d+)"
SCAN=re.compile(r"C545D_UWP_HEAP_SCAN,scan=(\d+),point=(\d+)"+V)
PKG=re.compile(r"C545D_UWP_HEAP,scan=(\d+),package=(\d+),point=(\d+)"+V)
CB=re.compile(r"C545D_UWP_HEAP_CALLBACK,scan=(\d+),package=(\d+),count=(\d+),bad=(\d+),allocated_delta=(-?\d+),committed_delta=(-?\d+)")
END=re.compile(r"C545D_UWP_HEAP_END,scan=(\d+),seen=(\d+),overflow=([01]),raw_result=([01])")
CACHE=re.compile(r"C545D_DISPLAY_CACHE,hits=(\d+),misses=(\d+),entries=(\d+)")
BRIDGE=re.compile(r"C545D_WINRT_BRIDGE,scans=(\d+),injections=(\d+),evictions=(\d+),errors=(\d+),ready=([01])")
PATTERNS=(SCAN,PKG,CB,END,CACHE,BRIDGE,RES)
MAX=2**64-1
def need(ok,msg):
    if not ok:raise ValueError(msg)
def delta(a,b):return tuple(y-x for x,y in zip(a,b))
def total(rows):return tuple(sum(x) for x in zip(*rows)) if rows else (0,0,0)
def fmt(v):return ":".join(map(str,v))
def evidence(raw):
    # Only allowlisted numeric rows, including failed snapshots (ok=0).
    rows=[l for l in raw.splitlines() if any(p.fullmatch(l) for p in PATTERNS)]
    need(0<len(rows)<=2500,"evidence_bound")
    return rows
def point(values):
    ok,*v=values
    need(ok==1 and 0<=v[0]<=v[1]<=v[2]<=MAX,"snapshot_invalid")
    return tuple(v)

def parse(raw,arm):
    scans=[];a=None;cache=[];bridge=[]
    for l in raw.splitlines():
        for prefix,rx in (("C545D_UWP_HEAP_SCAN,",SCAN),("C545D_UWP_HEAP,",PKG),("C545D_UWP_HEAP_CALLBACK,",CB),("C545D_UWP_HEAP_END,",END),("C545D_DISPLAY_CACHE,",CACHE),("C545D_WINRT_BRIDGE,",BRIDGE)):
            if not l.startswith(prefix):continue
            m=rx.fullmatch(l);need(m is not None,"format")
            v=tuple(map(int,m.groups()))
            if rx is CACHE:cache.append(v);continue
            if rx is BRIDGE:bridge.append(v);continue
            if rx is SCAN and v[1]==0:
                need(a is None and v[0]==len(scans)+1 and len(scans)<(3 if arm else 1),"scan_order")
                a={"id":v[0],"points":[],"packages":[],"callback":[]}
            need(a is not None and v[0]==a["id"],"scan_scope")
            if rx is SCAN:
                need(not a["packages"] and v[1]==len(a["points"])<3,"scan_point")
                a["points"].append(point(v[2:]))
            elif rx is PKG:
                need(len(a["points"])==3,"scan_point_coverage")
                i,k=v[1:3]
                if k==0:
                    need(i==len(a["packages"])==len(a["callback"]) and i<64,"package_order")
                    a["packages"].append([])
                need(i==len(a["packages"])-1 and i==len(a["callback"]) and k==len(a["packages"][i])<11,"package_point")
                a["packages"][i].append(point(v[3:]))
            elif rx is CB:
                i,n,bad,ad,cd=v[1:]
                need(i==len(a["callback"])==len(a["packages"])-1 and len(a["packages"][i])==11,"callback_order")
                need(0<=n<=10000 and bad==0 and abs(ad)<=MAX and abs(cd)<=MAX and (n>0 or ad==cd==0),"callback_range")
                a["callback"].append((n,ad,cd))
            else:
                need(len(a["points"])==3 and v[1]==len(a["packages"])==len(a["callback"]) and 0<v[1]<=64 and v[2:]==(0,1),"scan_end")
                scans.append(a);a=None
    n=18 if arm else 1
    need(a is None and len(scans)==(3 if arm else 1) and len(cache)==len(bridge)==n,"coverage")
    need([b[0] for b in bridge]==list(range(1,n+1)) and all(b[1:]==(0,0,0,1) for b in bridge),"bridge")
    need(all(0<=h<=MAX and 0<=m<=MAX and 0<e<=1024 for h,m,e in cache),"cache_range")
    need(all(b[0]>=a[0] and b[1]>=a[1] for a,b in zip(cache,cache[1:])) and cache[-1][1]>0 and (not arm or cache[-1][0]>0),"cache_activity")
    prev=0
    for i,(h,m,_) in enumerate(cache[:len(scans)]):
        need(h+m-prev==len(scans[i]["packages"]),"package_coverage")
        prev=h+m
    need(all(sum(v[0] for v in a["callback"])>0 for a in scans),"callback_activity")
    return scans

def audit(raw,arm):
    for a in parse(raw,arm):
        s=a["id"];p=a["packages"];q=a["points"]
        phases=[[delta(v[k-1],v[k]) for v in p] for k in range(1,11)]
        sums=[total(d) for d in phases]
        # Account for scan setup, gaps between packages, and scan tail.
        setup=delta(q[0],q[1])
        gaps=total([delta(q[1],p[0][0])]+[delta(x[-1],y[0]) for x,y in zip(p,p[1:])])
        tail=delta(p[-1][-1],q[2])
        net=delta(q[0],q[2])
        need(total([setup,gaps,tail]+sums)==net,"telescoping")
        yield f"C545D_UWP_SCAN_SUM,scan={s},packages={len(p)},net={fmt(net)},setup={fmt(setup)},gaps={fmt(gaps)},tail={fmt(tail)}"
        for k,(rows,netphase) in enumerate(zip(phases,sums),1):
            pos=sum(max(0,d[1]) for d in rows);neg=sum(min(0,d[1]) for d in rows)
            yield f"C545D_UWP_PHASE_SUM,scan={s},phase={SLOTS[k]},net={fmt(netphase)},commit_positive={pos},commit_negative={neg},commit_changed_packages={sum(d[1]!=0 for d in rows)}"
        n,ad,cd=map(sum,zip(*a["callback"]))
        # Callback windows are nested in the XML loop, NOT additive.
        yield f"C545D_UWP_CALLBACK_SUM,scan={s},count={n},allocated_delta={ad},committed_delta={cd},nested=1"
        yield f"C545D_UWP_PEAK,scan={s},allocated={max(x[0] for x in q+[x for v in p for x in v])},committed={max(x[1] for x in q+[x for v in p for x in v])},sampled_only=1"
    yield f"C545D_UWP_HEAP_AUDIT_PASS,arm={arm},scans={3 if arm else 1},points=11,ownership_proven=0"

def fixture(arm=1):
    rows=[]
    for s in range(1,19 if arm else 2):
        rows += [f"C545D_DISPLAY_CACHE,hits={(s-1)*2},misses=2,entries=2",f"C545D_WINRT_BRIDGE,scans={s},injections=0,evictions=0,errors=0,ready=1"]
        if s>3:continue
        def xyz(a,c):return f"ok=1,allocated={a},committed={c},reserved=1000"
        for k,(a,c) in enumerate(((100,200),(110,210),(110,240))):
            rows.append(f"C545D_UWP_HEAP_SCAN,scan={s},point={k},"+xyz(a,c))
        for i in range(2):
            for k in range(11):
                # Include a positive and a negative commit transition.
                rows.append(f"C545D_UWP_HEAP,scan={s},package={i},point={k},"+xyz(110+k%2,210+10*i+(20 if k==3 else 10 if k>=4 else 0)))
            rows.append(f"C545D_UWP_HEAP_CALLBACK,scan={s},package={i},count=1,bad=0,allocated_delta=-1,committed_delta=0")
        rows.append(f"C545D_UWP_HEAP_END,scan={s},seen=2,overflow=0,raw_result=1")
    return "\n".join(rows)
def selftest():
    raw=fixture();a=list(audit(raw,1))
    need(len(a)==40 and len(list(audit(fixture(0),0)))==14,"summary_count")
    need(any("phase=reader_created,net=2:40:0,commit_positive=40,commit_negative=0" in l for l in a),"increase")
    need(any("phase=input_set,net=-2:-20:0,commit_positive=0,commit_negative=-20" in l for l in a),"decrease")
    need(list(audit("\n".join(evidence(raw)),1))==a,"replay")
    failed=raw.replace("point=0,ok=1","point=0,ok=0",1)
    need(any("ok=0" in l for l in evidence(failed)),"retain_failed")
    for bad in (failed,raw.replace("point=0,ok=1","point=1,ok=1",1),
                raw.replace("seen=2,overflow=0","seen=2,overflow=1",1),
                raw.replace("count=1,bad=0","count=1,bad=1",1),
                raw.replace("hits=0,misses=2","hits=0,misses=3",1),
                raw.replace("raw_result=1","raw_result=0",1),
                raw.replace("reserved=1000","reserved=10",1),raw+"\n"+raw):
        need(bad!=raw,"mutation")
        try:list(audit(bad,1))
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_UWP_HEAP_AUDIT_SELFTEST_PASS,positive=5,negative=8")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    p.add_argument("--arm",type=int,choices=(0,1))
    p.add_argument("--evidence",action="store_true")
    a=p.parse_args()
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
