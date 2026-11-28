#!/usr/bin/env python3
"""Validate exact scoped observations from synthetic real GLib containers."""
import argparse
import re
from pathlib import Path
H=re.compile(r"C545D_CAP_HASH,nodes=(\d+),occupied=(\d+),slots=(\d+),key_width=(\d+),value_width=(\d+),alias=(\d+),bytes=(\d+)")
A=re.compile(r"C545D_CAP_PTR,len=(\d+),slots=(\d+),terminated=(\d+),bytes=(\d+)")
MARK="C545D_CAP_LIVE_PROBE_PASS,hash_points=5,ptr_points=3,exact_module=1,private_casts=0"
def need(ok,why):
    if not ok: raise ValueError(why)
def audit(raw):
    points=[]; current=None; seen=None; mark=0
    for row in raw.splitlines():
        if row.startswith("C545D_CAP_LIVE_BEGIN,"):
            need(current is None and not mark and row==f"C545D_CAP_LIVE_BEGIN,index={len(points)}","begin")
            current=len(points); seen=None
        elif row.startswith(("C545D_CAP_HASH,","C545D_CAP_PTR,")) and current is not None:
            m=(H if current<5 else A).fullmatch(row)
            need(m is not None and seen is None,"scope")
            seen=tuple(map(int,m.groups()))
        elif row.startswith("C545D_CAP_LIVE_END,"):
            need(current is not None and seen is not None and row==f"C545D_CAP_LIVE_END,index={current}","end")
            points.append(seen);current=None
        elif row==MARK:
            need(current is None and len(points)==8 and not mark,"marker")
            mark=1
    need(mark==1 and len(points)==8 and current is None,"coverage")
    for i,(n,o,s,k,v,alias,b) in enumerate(points[:5]):
        need(n==(0,256,256,512,0)[i] and n<=o<=s and s>0 and s&(s-1)==0,"hash_shape")
        need(k in (4,8) and v in (4,8) and alias in (0,1) and b==s*(4+k+(0 if alias else v)),"hash_bytes")
    need(points[1][5]==1 and points[2][5]==0 and points[2][-1]>points[1][-1],"set_to_map")
    need(points[3][3:5]==(8,8) and points[3][-1]>points[2][-1] and points[4][-1]<points[3][-1],"promotion_clear")
    for i,(n,s,t,b) in enumerate(points[5:]):
        need(n==(0,256,1)[i] and t==1 and (s>=n+1 or (n==0 and s==0)) and b==s*8,"array_bytes")
    need(points[6][1]==points[7][1] and points[6][-1]==points[7][-1],"array_retention")
    for i,v in enumerate(points):
        yield f"C545D_CAP_LIVE_POINT,index={i},values="+":".join(map(str,v))
    yield "C545D_CAP_LIVE_AUDIT_PASS,points=8,real_containers=1,ownership_proven=0"
def main():
    p=argparse.ArgumentParser()
    p.add_argument("input",type=Path)
    a=p.parse_args()
    need(a.input.stat().st_size<=1_000_000,"size")
    for row in audit(a.input.read_text(encoding="utf-8-sig")): print(row)
if __name__=="__main__": main()
