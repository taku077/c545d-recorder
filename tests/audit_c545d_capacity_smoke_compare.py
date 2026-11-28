#!/usr/bin/env python3
"""Independent offline validation of published four-arm smoke summaries.
A fixed-order single child per arm cannot establish negligible overhead.
Capacity is edge-weighted nominal backing bytes, not unique allocations.
"""
import argparse
import re
from pathlib import Path
from audit_c545d_capacity_smoke_ci import audit as raw_audit

from audit_c545d_gio_256_block_trend import STAMP
BEGIN=re.compile(r"C545D_CAP_SMOKE_BEGIN,mode=([01]),arm=([01])")
EXIT=re.compile(r"C545D_CAP_SMOKE_EXIT,mode=([01]),arm=([01]),code=0,elapsed_ms=(\d+)")
V=r"(\d+(?::\d+){5})"
ROOT=re.compile(r"C545D_CAP_SMOKE_ROOT,root=(\d+),first="+V+r",last="+V+r",min="+V+r",max="+V)
RES=re.compile(r"C545D_CAP_SMOKE_RES,mode=([01]),arm=([01]),private_delta=(-?\d+),handle_delta=(-?\d+),notifications_delta=(-?\d+),cache_hits=(\d+),cache_misses=(\d+),cache_entries=(\d+)")
PASS=re.compile(r"C545D_CAP_SMOKE_AUDIT_PASS,mode=([01]),arm=([01]),samples=19,scope_rows=(\d+),ownership_proven=0")
FINAL="C545D_CAP_SMOKE_COMPARE_PASS,arms=4,cycles=16,same_dll_pair=1,ownership_proven=0,release_HOLD=1"
DUAL="C545D_CAP_DUAL_EXPORT_PASS,glib=1899,gio=2047,pdb=2"
ARMS=((0,0),(0,1),(1,0),(1,1))
def need(ok,why):
    if not ok: raise ValueError(why)
def vec(s):return tuple(map(int,s.split(":")))
def fmt(v):return ":".join(map(str,v))
def sub(a,b):return tuple(x-y for x,y in zip(a,b))
def shape(v,root):
    h,a,hb,ab,hn,pl=v
    return h>=1 and h+a<=4096 and hb>=64*h and hb%4==0 and ab%8==0 and pl<=ab//8 and (root not in (0,1) or a==ab==pl==0) and (root!=5 or h==1)
def parse(raw):
    data={}; active=None; final=0; dual=0
    for line in raw.splitlines():
        st=STAMP.match(line)
        if not st: continue
        row=line[st.end():]
        if row==DUAL:
            need(not dual and not data and active is None,"dual");dual=1
        elif row.startswith("C545D_CAP_SMOKE_BEGIN,"):
            m=BEGIN.fullmatch(row);need(m is not None and dual and not final and active is None,"begin")
            active=tuple(map(int,m.groups()));need(len(data)<4 and active==ARMS[len(data)],"arm_order")
            data[active]={"root":[]}
        elif row.startswith("C545D_CAP_SMOKE_EXIT,"):
            m=EXIT.fullmatch(row);need(m is not None and active==tuple(map(int,m.groups()[:2])),"exit")
            d=data[active];need("ms" not in d and int(m[3])>0,"elapsed");d["ms"]=int(m[3])
        elif row.startswith("C545D_CAP_SMOKE_ROOT,"):
            m=ROOT.fullmatch(row);need(m is not None and active is not None and active[0]==1,"root_scope")
            d=data[active];root=int(m[1]);need("ms" in d and "res" not in d and root==len(d["root"]) and root<6,"root_order")
            a,b,lo,hi=map(vec,m.groups()[1:])
            need(shape(a,root) and shape(b,root),"endpoint_shape")
            need(all(0<=l<=min(x,y)<=max(x,y)<=h for x,y,l,h in zip(a,b,lo,hi)),"extrema")
            d["root"].append((a,b,lo,hi))
        elif row.startswith("C545D_CAP_SMOKE_RES,"):
            m=RES.fullmatch(row);need(m is not None and active==tuple(map(int,m.groups()[:2])),"res_scope")
            d=data[active];v=tuple(map(int,m.groups()[2:]))
            need("ms" in d and "res" not in d and len(d["root"])==6*active[0],"res_order")
            need(v[4]>0 and 0<v[5]<=1024 and (not active[1] or v[3]>0),"cache");d["res"]=v
        elif row.startswith("C545D_CAP_SMOKE_AUDIT_PASS,"):
            m=PASS.fullmatch(row);need(m is not None and active==tuple(map(int,m.groups()[:2])),"pass_scope")
            need("res" in data[active] and int(m[3])==114*active[0],"pass");active=None
        elif row.startswith("C545D_CAP_SMOKE_COMPARE_PASS,"):
            need(row==FINAL and active is None and len(data)==4 and not final,"final");final=1
    need(dual==final==1 and active is None and tuple(data)==ARMS,"coverage")
    return data
def report(raw):
    d=parse(raw)
    for mode in (0,1):
        ctl,reg=(d[mode,arm] for arm in (0,1))
        yield f"C545D_CAP_SMOKE_CONTRAST,mode={mode},metric_order=private:handles:notifications:elapsed_ms,adjusted={fmt(sub(reg['res'][:3]+(reg['ms'],),ctl['res'][:3]+(ctl['ms'],)))}"
    for arm in (0,1):
        off,on=d[0,arm],d[1,arm]
        yield f"C545D_CAP_SMOKE_MODE_DELTA,arm={arm},metric_order=private:handles:notifications:elapsed_ms,on_minus_off={fmt(sub(on['res'][:3]+(on['ms'],),off['res'][:3]+(off['ms'],)))}"
        for root,(a,b,lo,hi) in enumerate(on["root"]):
            yield f"C545D_CAP_SMOKE_SPAN,arm={arm},root={root},metric_order=hashes:arrays:hash_bytes:array_bytes:hash_nodes:ptr_len,delta={fmt(sub(b,a))},span={fmt(sub(hi,lo))}"
    yield "C545D_CAP_SMOKE_OFFLINE_PASS,arms=4,roots_per_enabled_arm=6,repeatability_proven=0,ownership_proven=0"
def fixture(mode,arm,grow=False):
    rows=["C545D_CAP_CORE_PATH,match=1","C545D_GIO_RESOURCE_DLL_PATH,match=1"]
    for i in range(19):
        if mode:
            for root in range(6):
                hb=128 if grow and root==0 and i==18 else 64
                rows.append(f"C545D_CAP_GRAPH,seq={i+1},root={root},hashes=1,arrays=0,hash_bytes={hb},array_bytes=0,hash_nodes=1,ptr_len=0")
        label="baseline" if i==0 else "after_cleanup" if i==17 else "settled_cleanup" if i==18 else "cycle"
        rows.append(f"GIO_PROBE,{label},{i},0,100,{10000+i*arm}")
    rows += [f"C545D_DISPLAY_CACHE,hits={arm},misses=32,entries=32","C545D_WINRT_BRIDGE,scans=1,injections=0,evictions=0,errors=0,ready=1",f"GIO_PROBE_DONE,cycles=16,notifications=0,reg_changes={arm}"]
    return "\n".join(rows)
def sample(grow=False):
    rows=[DUAL]
    for mode,arm in ARMS:
        rows += [f"C545D_CAP_SMOKE_BEGIN,mode={mode},arm={arm}",f"C545D_CAP_SMOKE_EXIT,mode={mode},arm={arm},code=0,elapsed_ms=20000"]
        rows.extend(raw_audit(fixture(mode,arm,grow),mode,arm))
    rows.append(FINAL)
    return "\n".join("2026-01-01T00:00:00Z "+x for x in rows)
def reject(fn,bad):
    try:fn(bad)
    except ValueError:return
    raise ValueError("negative_accepted")
def selftest():
    raw=fixture(1,1)
    need(len(list(raw_audit(raw,1,1)))==8,"native_fixture")
    for mode,arm in ARMS:need(len(list(raw_audit(fixture(mode,arm),mode,arm)))==2+6*mode,"raw_arm")
    for bad in (raw.replace("seq=1,root=1","seq=1,root=0",1),raw.replace("hash_bytes=64","hash_bytes=1",1),raw.replace("match=1","match=0",1),raw.replace("cycles=16","cycles=64",1),raw.replace("errors=0","errors=1",1),raw.replace("GIO_PROBE,cycle,1,","GIO_PROBE,cycle,0,",1)):
        reject(lambda x:list(raw_audit(x,1,1)),bad)
    need(len(list(report(sample())))==17,"offline_fixture")
    prefixed="\n".join("capacity-smoke\tQualify four short matched capacity modes in actual GIO\t"+x for x in sample().splitlines())
    need(list(report(prefixed))==list(report(sample())),"gh_cli_prefix")
    need(any("span=0:0:64:0:0:0" in x for x in report(sample(True))),"growth")
    for bad in (sample().replace(DUAL,"",1),sample().replace("mode=0,arm=0,code=0","mode=0,arm=0,code=1",1),sample().replace("scope_rows=114","scope_rows=113",1),sample().replace("root=0,first=","root=1,first=",1),sample().replace("max=1:0:64:0:1:0","max=1:0:0:0:1:0",1),sample().replace(FINAL,"")):
        reject(parse,bad)
    print("C545D_CAP_SMOKE_SELFTEST_PASS,raw_arms=4,raw_negative=6,offline_positive=3,offline_negative=6")
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest:selftest()
    elif a.input:
        need(a.input.stat().st_size<=8_000_000,"size")
        for row in report(a.input.read_text(encoding="utf-8-sig")):print(row)
    else:p.error("mode required")
if __name__=="__main__":main()
