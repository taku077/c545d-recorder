#!/usr/bin/env python3
"""Audit parser-owned COM/HSTRING counters, never infer OS object destruction."""
import argparse
import re
from pathlib import Path

ROW = re.compile(r"C545D_PARSER_OWNERSHIP,slot=(\d+),acquired=(\d+),released=(\d+),failed_output=(\d+),raw_result=([01])")
CACHE = re.compile(r"C545D_DISPLAY_CACHE,hits=(\d+),misses=(\d+),entries=(\d+)")
BRIDGE = re.compile(r"C545D_WINRT_BRIDGE,scans=(\d+),injections=(\d+),evictions=(\d+),errors=(\d+),ready=([01])")
N = 15
MAX = 2**64-1

def need(ok, why):
    if not ok:
        raise ValueError(why)

def parse(raw, arm):
    rows, cache, bridge = [], [], []
    for line in raw.splitlines():
        for prefix, pattern, dest in (
            ("C545D_PARSER_OWNERSHIP,", ROW, rows),
            ("C545D_DISPLAY_CACHE,", CACHE, cache),
            ("C545D_WINRT_BRIDGE,", BRIDGE, bridge),
        ):
            if line.startswith(prefix):
                m = pattern.fullmatch(line)
                need(m is not None, "format")
                v = tuple(map(int, m.groups()))
                need(all(0 <= x <= MAX for x in v), "range")
                dest.append(v)
    scans = 18 if arm else 1
    need(len(rows) == scans*N and len(cache) == len(bridge) == scans, "coverage")
    need([v[0] for v in bridge] == list(range(1, scans+1)), "bridge_scan_order")
    need(all(v[1:]==(0,0,0,1) for v in bridge), "bridge_state")
    need(all(0 < v[2] <= 1024 for v in cache), "cache_entries")
    need(all(b[0]>=a[0] and b[1]>=a[1] for a,b in zip(cache,cache[1:])), "cache_order")
    need(cache[-1][1]>0 and (not arm or cache[-1][0]>0), "cache_active")
    result = []
    prev = (0,0,0)
    for i in range(scans):
        block = rows[i*N:(i+1)*N]
        need([v[0] for v in block] == list(range(N)), "slot_order")
        need(len({v[4] for v in block}) == 1, "result_inconsistent")
        acq, rel, failed = (tuple(v[k] for v in block) for k in (1,2,3))
        delta = tuple(a-r for a,r in zip(acq,rel))
        h,m = cache[i][0]-prev[0],cache[i][1]-prev[1]
        prev = cache[i]
        # Mandatory acquisition coverage for this exact normal, cache-on,
        # native-path-off workload. Preserve unexpected activity as evidence.
        coverage = (acq[:4] == (1,1,1,1) and acq[4]>0
                    and all(acq[j]==acq[4] for j in (5,6,7,8,9))
                    and h+m==acq[4] and acq[12]<=m
                    and all(acq[j]<=acq[4] for j in (10,11,13,14)))
        result.append((acq,rel,failed,delta,block[0][4],int(not coverage),h,m))
    return result

def report(raw, arm):
    scans=parse(raw,arm)
    fmt=lambda v:":".join(map(str,v))
    for i,(a,r,f,d,ok,gap,h,m) in enumerate(scans,1):
        yield (f"C545D_OWN_SCAN,seq={i},acq={fmt(a)},rel={fmt(r)},failed={fmt(f)},"
               f"delta={fmt(d)},raw_result={ok},coverage_gap={gap},hits_delta={h},misses_delta={m}")
    for j in range(N):
        a,r,f,d=([s[k][j] for s in scans] for k in range(4))
        yield (f"C545D_OWN_SLOT,slot={j},acq={sum(a)},rel={sum(r)},failed={sum(f)},"
               f"net={sum(d)},min={min(d)},max={max(d)},nonzero_scans={sum(x!=0 for x in d)}")
    mismatches=sum(any(s[3]) for s in scans)
    failure_outputs=sum(sum(s[2]) for s in scans)
    raw_failures=sum(s[4]==0 for s in scans)
    gaps=sum(s[5] for s in scans)
    yield (f"C545D_OWN_AUDIT_PASS,arm={arm},scans={len(scans)},slots=15,"
           f"mismatch_scans={mismatches},failed_outputs={failure_outputs},raw_failures={raw_failures},"
           f"coverage_gaps={gaps},global_destruction_proven=0")

def fixture(arm=0, anomaly=False):
    rows=[]
    for i in range(18 if arm else 1):
        rows += [f"C545D_DISPLAY_CACHE,hits={2*i},misses=2,entries=2",
                 f"C545D_WINRT_BRIDGE,scans={i+1},injections=0,evictions=0,errors=0,ready=1"]
        for j in range(N):
            a=1 if j<4 else (0 if j==12 and i else 2)
            r=a
            f=0
            if anomaly and i==0 and j==4: r=1
            if anomaly and i==1 and j==4: r=3;f=1
            rows.append(f"C545D_PARSER_OWNERSHIP,slot={j},acquired={a},released={r},failed_output={f},raw_result=1")
    return "\n".join(rows)

def selftest():
    need(len(list(report(fixture(),0)))==17,"positive")
    need(len(list(report(fixture(1),1)))==34,"registry")
    a=list(report(fixture(1,True),1))
    need(any("slot=4,acq=36,rel=36,failed=1,net=0,min=-1,max=1,nonzero_scans=2" in x for x in a),"cancelled_mismatch")
    need("mismatch_scans=2,failed_outputs=1" in a[-1],"preserve_anomaly")
    raw=fixture()
    for bad in (raw.replace("slot=0,","slot=1,",1),
                raw.replace("raw_result=1","raw_result=0",1),
                raw.replace("acquired=1","acquired=-1",1),
                raw.replace("scans=1","scans=2",1),
                raw.replace("ready=1","ready=0",1),
                raw.rsplit("\n",1)[0],
                raw+"\n"+raw):
        try: parse(bad,0)
        except ValueError: continue
        raise ValueError("negative accepted")
    print("C545D_OWN_AUDIT_SELFTEST_PASS,positive=3,negative=7")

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
    else: p.error("mode required")
if __name__=="__main__":
    main()
