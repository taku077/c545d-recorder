#!/usr/bin/env python3
"""Audit all six root payload vectors per enumeration; preserve real growth.
Logical edge-weighted bytes, not unique allocations or capacity.
"""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_graph_lifetime_ci import N, STAGE, STAGES, POINTS, need

NAMES=("roots","root_key_bytes","nested_entries","nested_key_bytes","verbs","string_bytes","icon_slots")
ROW=re.compile(r"C545D_GRAPH_PAYLOAD,seq=(\d+),root=(\d+)"+ "".join(fr",{x}=(\d+)" for x in NAMES))
WINDOWS=((0,1),(1,64),(64,128),(128,192),(192,256),(224,256),(1,256),(0,258))
def parse(raw):
    need(len(raw)<=1_000_000,"size")
    samples=[]; pending=[]; stages=0; last=0
    for line in raw.splitlines():
        if line.startswith("C545D_GIO_ENUM_SUBSTAGE,"):
            m=STAGE.fullmatch(line)
            need(m is not None,"stage_format")
            index,stamp=int(m[2]),int(m[3])
            need(index==stages//6 and m[1]==STAGES[stages%6] and stamp>=last and stamp>0,"stage_order")
            if m[1]=="get_begin": need(not pending,"nested_get")
            if m[1]=="get_end":
                need(len(pending)==6,"root_coverage")
                samples.append(tuple(pending)); pending=[]
            stages+=1; last=stamp
        elif line.startswith("C545D_GRAPH_PAYLOAD,"):
            m=ROW.fullmatch(line)
            need(m is not None and stages%6==1,"scope")
            seq,root,*vals=map(int,m.groups())
            need(seq==len(samples)+1 and root==len(pending) and root<6,"order")
            need(all(0<=x<=2**64-1 for x in vals),"range")
            roots,keys,entries,nkeys,verbs,strings,icons=vals
            need(keys>=roots and nkeys>=entries and icons<=roots,"logical_range")
            need(roots or not any(vals),"empty_root")
            if root in (0,1): need(not verbs and not icons,"root_kind")
            if root==5: need(not entries and not nkeys,"handler_kind")
            pending.append(tuple(vals))
    need(stages==N*6 and len(samples)==N and not pending,"coverage")
    need(all(samples[0][i][0]>0 for i in (0,1,2,5)),"required_roots")
    return samples
def fmt(x): return ":".join(map(str,x))
def report(samples):
    for root in range(6):
        v=[s[root] for s in samples]
        for i in POINTS:
            yield f"C545D_PAYLOAD_POINT,root={root},index={i},values={fmt(v[i])}"
        for a,b in WINDOWS:
            yield f"C545D_PAYLOAD_WINDOW,root={root},start={a},end={b},delta={fmt(y-x for x,y in zip(v[a],v[b]))}"
        cols=list(zip(*v))
        yield f"C545D_PAYLOAD_EXTREMA,root={root},min={fmt(map(min,cols))},max={fmt(map(max,cols))},changed_samples={sum(x!=v[0] for x in v)}"
    yield "C545D_PAYLOAD_AUDIT_PASS,samples=259,roots=6,metrics=7,edge_weighted=1,allocation_identity_proven=0"
def fixture():
    rows=[]
    for i in range(N):
        for j,stage in enumerate(STAGES):
            rows.append(f"C545D_GIO_ENUM_SUBSTAGE,stage={stage},index={i},qpc={i*6+j+1}")
            if j==0:
                for root in range(6):
                    vals=(1,2,0,0,0,10,0)
                    rows.append(f"C545D_GRAPH_PAYLOAD,seq={i+1},root={root},"+",".join(f"{k}={v}" for k,v in zip(NAMES,vals)))
    return "\n".join(rows)
def selftest():
    raw=fixture()
    rows=list(report(parse(raw)))
    need(len(rows)==121 and "changed_samples=0" in rows[19],"stable")
    grow=raw.replace("seq=259,root=5,roots=1,root_key_bytes=2,nested_entries=0,nested_key_bytes=0,verbs=0,string_bytes=10","seq=259,root=5,roots=1,root_key_bytes=2,nested_entries=0,nested_key_bytes=0,verbs=0,string_bytes=15",1)
    need("changed_samples=1" in list(report(parse(grow)))[119],"growth")
    for bad in (raw.replace("seq=1,root=1","seq=1,root=0",1),
                raw.replace("seq=2,root=0","seq=1,root=0",1),
                raw.replace("root_key_bytes=2","root_key_bytes=0",1),
                raw.replace("icon_slots=0","icon_slots=2",1),
                raw.replace("stage=get_end,index=0","stage=free_end,index=0",1),
                "\n".join(raw.splitlines()[:-1])):
        try: parse(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_PAYLOAD_SELFTEST_PASS,positive=2,negative=6")
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.input:
        need(a.input.stat().st_size<=1_000_000,"size")
        for line in report(parse(a.input.read_text(encoding="utf-8-sig"))): print(line)
    else: p.error("mode required")
if __name__=="__main__": main()
