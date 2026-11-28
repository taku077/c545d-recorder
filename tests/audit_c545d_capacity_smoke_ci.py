#!/usr/bin/env python3
"""Validate bounded actual GIO capacity smoke, not long-run qualification."""
import argparse
import re
from pathlib import Path

ROW=re.compile(r"C545D_CAP_GRAPH,seq=(\d+),root=(\d+),hashes=(\d+),arrays=(\d+),hash_bytes=(\d+),array_bytes=(\d+),hash_nodes=(\d+),ptr_len=(\d+)")
RES=re.compile(r"GIO_PROBE,(baseline|cycle|after_cleanup|settled_cleanup),(\d+),(\d+),(\d+),(\d+)")
def need(x,why):
    if not x: raise ValueError(why)
def audit(raw,mode,arm):
    rows=[];res=[];cache=[];bridge=[];done=0;core=0;gio=0
    for line in raw.splitlines():
        if line.startswith("C545D_CAP_GRAPH,"):
            m=ROW.fullmatch(line);need(m is not None and mode==1,"scope")
            seq,root,h,a,hb,ab,hn,pl=map(int,m.groups())
            need(seq==len(rows)//6+1 and root==len(rows)%6 and h>=1 and h+a<=4096,"order")
            need(hb>=h*64 and hb%4==0 and ab%8==0 and pl<=ab//8,"range")
            if root in (0,1): need(a==0 and ab==0 and pl==0,"root_kind")
            if root==5: need(h==1,"handler_root")
            rows.append((h,a,hb,ab,hn,pl))
        elif line.startswith("GIO_PROBE,"):
            m=RES.fullmatch(line);need(m is not None,"resource")
            label=m[1];idx,n,h,p=map(int,m.groups()[1:])
            need(idx==len(res) and label==("baseline" if idx==0 else "after_cleanup" if idx==17 else "settled_cleanup" if idx==18 else "cycle") and h>0 and p>0,"resource_order")
            res.append((n,h,p))
        elif line=="C545D_CAP_CORE_PATH,match=1": core+=1
        elif line=="C545D_GIO_RESOURCE_DLL_PATH,match=1": gio+=1
        elif line.startswith("C545D_DISPLAY_CACHE,"):
            m=re.fullmatch(r"C545D_DISPLAY_CACHE,hits=(\d+),misses=(\d+),entries=(\d+)",line)
            need(m is not None,"cache_format");cache.append(tuple(map(int,m.groups())))
        elif line.startswith("C545D_WINRT_BRIDGE,"):
            m=re.fullmatch(r"C545D_WINRT_BRIDGE,scans=(\d+),injections=(\d+),evictions=(\d+),errors=(\d+),ready=1",line)
            need(m is not None and int(m[2])==0 and int(m[4])==0,"bridge");bridge.append(tuple(map(int,m.groups())))
        elif line.startswith("GIO_PROBE_DONE,"):
            need(re.fullmatch(fr"GIO_PROBE_DONE,cycles=16,notifications=\d+,reg_changes={arm}",line) is not None,"done")
            done+=1
    need(core==gio==done==1 and len(res)==19 and len(rows)==mode*114,"coverage")
    need(cache and bridge and cache[-1][1]>0 and 0<cache[-1][2]<=1024 and (not arm or cache[-1][0]>0),"cache_active")
    if mode:
        for root in range(6):
            v=rows[root::6];cols=list(zip(*v))
            fmt=lambda x:":".join(map(str,x))
            yield f"C545D_CAP_SMOKE_ROOT,root={root},first={fmt(v[0])},last={fmt(v[-1])},min={fmt(map(min,cols))},max={fmt(map(max,cols))}"
    n,h,p=res[0];nn,hh,pp=res[-1]
    yield f"C545D_CAP_SMOKE_RES,mode={mode},arm={arm},private_delta={pp-p},handle_delta={hh-h},notifications_delta={nn-n},cache_hits={cache[-1][0]},cache_misses={cache[-1][1]},cache_entries={cache[-1][2]}"
    yield f"C545D_CAP_SMOKE_AUDIT_PASS,mode={mode},arm={arm},samples=19,scope_rows={len(rows)},ownership_proven=0"
def main():
    p=argparse.ArgumentParser()
    p.add_argument("input",type=Path)
    p.add_argument("--mode",type=int,choices=(0,1),required=True)
    p.add_argument("--arm",type=int,choices=(0,1),required=True)
    a=p.parse_args()
    need(a.input.stat().st_size<=1_000_000,"size")
    for row in audit(a.input.read_text(encoding="utf-8-sig"),a.mode,a.arm):print(row)
if __name__=="__main__":main()
