#!/usr/bin/env python3
"""Audit six edge-weighted capacity vectors across 259 enumerations."""
import argparse
from pathlib import Path
from audit_c545d_capacity_smoke_ci import ROW
from audit_c545d_capacity_smoke_compare import shape
from audit_c545d_gio_graph_lifetime_ci import N,STAGE,STAGES,POINTS,need
from audit_c545d_gio_graph_payload_ci import WINDOWS,fmt

def parse(raw):
    samples=[]; pending=[]; stages=0; last=0
    for line in raw.splitlines():
        if line.startswith("C545D_GIO_ENUM_SUBSTAGE,"):
            m=STAGE.fullmatch(line)
            need(m is not None,"stage_format")
            idx,stamp=int(m[2]),int(m[3])
            need(idx==stages//6 and m[1]==STAGES[stages%6] and stamp>=last and stamp>0,"stage_order")
            if m[1]=="get_begin": need(not pending,"nested")
            if m[1]=="get_end":
                need(len(pending)==6,"root_coverage")
                samples.append(tuple(pending));pending=[]
            stages+=1;last=stamp
        elif line.startswith("C545D_CAP_GRAPH,"):
            m=ROW.fullmatch(line)
            need(m is not None and stages%6==1,"scope")
            seq,root,*v=map(int,m.groups())
            need(seq==len(samples)+1 and root==len(pending) and root<6,"order")
            need(all(0<=x<2**64 for x in v) and shape(v,root),"range")
            pending.append(tuple(v))
    need(stages==N*6 and len(samples)==N and not pending,"coverage")
    return samples

def report(samples):
    for root in range(6):
        v=[s[root] for s in samples]
        for i in POINTS:
            yield f"C545D_CAP256_POINT,root={root},index={i},values={fmt(v[i])}"
        for a,b in WINDOWS:
            yield f"C545D_CAP256_WINDOW,root={root},start={a},end={b},delta={fmt(y-x for x,y in zip(v[a],v[b]))}"
        cols=list(zip(*v))
        yield f"C545D_CAP256_EXTREMA,root={root},min={fmt(map(min,cols))},max={fmt(map(max,cols))},changed_samples={sum(x!=v[0] for x in v)}"
    yield "C545D_CAP256_AUDIT_PASS,samples=259,roots=6,metrics=6,edge_weighted=1,ownership_proven=0"

def fixture(growth=False):
    rows=[]
    for i in range(N):
        for j,stage in enumerate(STAGES):
            rows.append(f"C545D_GIO_ENUM_SUBSTAGE,stage={stage},index={i},qpc={i*6+j+1}")
            if j==0:
                for root in range(6):
                    hb=128 if growth and root==0 and i==N-1 else 64
                    rows.append(f"C545D_CAP_GRAPH,seq={i+1},root={root},hashes=1,arrays=0,hash_bytes={hb},array_bytes=0,hash_nodes=1,ptr_len=0")
    return "\n".join(rows)
def selftest():
    raw=fixture()
    need(len(list(report(parse(raw))))==121,"stable")
    need("changed_samples=1" in list(report(parse(fixture(True))))[19],"growth")
    for bad in (raw.replace("seq=1,root=1","seq=1,root=0",1),
                raw.replace("seq=2,root=0","seq=1,root=0",1),
                raw.replace("hash_bytes=64","hash_bytes=63",1),
                raw.replace("hashes=1,arrays=0","hashes=4097,arrays=0",1),
                raw.replace("stage=get_end,index=0","stage=free_end,index=0",1),
                "\n".join(raw.splitlines()[:-1])):
        try:parse(bad)
        except ValueError:continue
        raise ValueError("negative_accepted")
    print("C545D_CAP256_SELFTEST_PASS,positive=2,negative=6")
def main():
    p=argparse.ArgumentParser();p.add_argument("--selftest",action="store_true");p.add_argument("--input",type=Path);a=p.parse_args()
    if a.selftest:selftest()
    elif a.input:
        need(a.input.stat().st_size<=1_000_000,"size")
        for row in report(parse(a.input.read_text(encoding="utf-8-sig"))):print(row)
    else:p.error("mode required")
if __name__=="__main__":main()
