#!/usr/bin/env python3
"""Bounded AppInfo default-heap phase audit; phase association is not ownership."""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_16_cycle_ci import patch as patch16, parse as parse16, WORKER, PHASES
from audit_c545d_gio_256_commit_ci import REPLACEMENT, HEAP

NAMES=("entry","clear","collect","tables","capable","urls","exts","exeapps","classes","parser","uwp","post","cleanup")
ROW=re.compile(r"C545D_REBUILD_HEAP,ordinal=(\d+),point=(\d+),ok=1,allocated=(\d+),committed=(\d+),reserved=(\d+)")
MAX=2**64-1
KEYS=[("baseline",0)]+[("cycle",i) for i in (1,2,16)]+[("after_cleanup",17),("settled_cleanup",18)]

def need(ok,why):
    if not ok: raise ValueError(why)

def patch(s):
    s=patch16(s)
    a="static void report_heaps(const char *label, int cycle)"
    b="static void report_types(const char *label, int cycle)"
    need(s.count(a)==s.count(b)==1 and s.index(a)<s.index(b),"heap_anchor")
    old='    if (strcmp(label,"cycle")==0 && cycle!=1 && cycle!=16 && cycle!=32 && cycle!=64 && cycle!=128 && cycle!=192 && cycle!=224 && cycle!=256) return;'
    need(REPLACEMENT.count(old)==1,"sparse_anchor")
    h=REPLACEMENT.replace(old,'    if (strcmp(label,"cycle")==0 && cycle!=1 && cycle!=2 && cycle!=16) return;',1)
    return s[:s.index(a)]+h+"\n"+s[s.index(b):]

def diff(a,b): return tuple(y-x for x,y in zip(a,b))
def fmt(v): return ":".join(map(str,v))
def valid(v): return 0<=v[0]<=v[1]<=v[2]<=MAX

def audit(raw,arm):
    freq,clock,resource,counts,_=parse16(raw,"registry" if arm else "nochange")
    points={};heaps={};workers={}
    for row in raw.splitlines():
        if row.startswith("C545D_REBUILD_HEAP,"):
            m=ROW.fullmatch(row);need(m is not None,"phase_format")
            o,k,*v=map(int,m.groups())
            need(o in (1,2,3) and k==len(points.setdefault(o,[]))<13 and valid(v),"phase_order_range")
            points[o].append(tuple(v))
        elif row.startswith("C545D_256_HEAP,"):
            m=HEAP.fullmatch(row);need(m is not None,"heap_format")
            key=(m[1],int(m[2]));v=tuple(map(int,m.groups()[2:]))
            need(key not in heaps and valid(v[:3]) and valid(v[3:6]) and v[6]>0 and v[7]==0,"heap_valid")
            heaps[key]=v[:3]
        elif row.startswith("C545D_CI_APPINFO_QPC,"):
            m=WORKER.fullmatch(row)
            if m and m[1] in PHASES:
                workers.setdefault(int(m[2]),{})[m[1]]=int(m[3])
    need(list(points)==([1,2,3] if arm else [1]) and all(len(v)==13 for v in points.values()),"phase_coverage")
    need(list(heaps)==KEYS,"outer_heap_coverage")
    need(1 in workers and workers[1][PHASES[-1]]<=clock[0][0],"initial_worker_boundary")
    for o,v in points.items():
        need(o in workers,"missing_worker")
        t=workers[o]
        if o==1: cycle=0
        else:
            match=[i for i in range(1,17) if clock[i-1][0]<t[PHASES[0]]<=t[PHASES[-1]]<=clock[i][0]]
            need(len(match)==1,"rebuild_boundary")
            cycle=match[0]
        yield f"C545D_REBUILD_MAP,ordinal={o},cycle={cycle},workers_in_cycle={counts[cycle-1] if cycle else 0}"
        for k,p in enumerate(v):
            d=diff(v[k-1],p) if k else (0,0,0)
            yield f"C545D_REBUILD_POINT,ordinal={o},point={k},phase={NAMES[k]},values={fmt(p)},delta={fmt(d)}"
        net=diff(v[0],v[-1]);deltas=[diff(a,b) for a,b in zip(v,v[1:])]
        need(tuple(map(sum,zip(*deltas)))==net,"telescoping")
        yield f"C545D_REBUILD_NET,ordinal={o},delta={fmt(net)},peak_allocated={max(p[0] for p in v)},peak_committed={max(p[1] for p in v)}"
        if cycle in (1,2) and counts[cycle-1]==1:
            before=heaps[("baseline",0) if cycle==1 else ("cycle",1)]
            after=heaps[("cycle",cycle)]
            pre=diff(before,v[0]);post=diff(v[-1],after);outer=diff(before,after)
            need(tuple(x+y+z for x,y,z in zip(pre,net,post))==outer,"outer_telescoping")
            yield f"C545D_REBUILD_OUTSIDE,ordinal={o},cycle={cycle},pre={fmt(pre)},inside={fmt(net)},post={fmt(post)},outer={fmt(outer)},private_delta={resource[cycle][2]-resource[cycle-1][2]}"
        else:
            yield f"C545D_REBUILD_OUTSIDE_UNQUALIFIED,ordinal={o},cycle={cycle}"
    for k,v in heaps.items():
        yield f"C545D_REBUILD_OUTER_POINT,cycle={k[1]},values={fmt(v)}"
    yield f"C545D_REBUILD_AUDIT_PASS,arm={arm},ordinals={len(points)},points=13,outer_points=6,ownership_proven=0,atomic_snapshot=0"

def fixture(arm=1):
    rows=["C545D_GIO_16_FREQ,hz=1000"]
    for i in range(17):
        k="cycle" if i else "baseline"
        rows += [f"C545D_CI_ACTIVE_EPOCH,{k},{i},{1000+i*100},{i},{i}",f"GIO_PROBE,{k},{i},0,20,4096"]
        if i==0 or arm:
            o=i+1
            q=900+100*i
            rows += [f"C545D_CI_APPINFO_QPC,phase={p},ordinal={o},qpc={q+j+10}" for j,p in enumerate(PHASES)]
            if o<=3:
                rows += [f"C545D_REBUILD_HEAP,ordinal={o},point={j},ok=1,allocated={100+j%2},committed={200+j*4},reserved=400" for j in range(13)]
    for k,i in KEYS[-2:]:
        rows.append(f"GIO_PROBE,{k},{i},0,20,4096")
    rows += [f"C545D_256_HEAP,{k},{i},100,200,400,50,100,200,2,0" for k,i in KEYS]
    return "\n".join(rows)

def selftest():
    raw=fixture()
    a=list(audit(raw,1))
    need(len(a)==55 and sum("C545D_REBUILD_OUTSIDE," in r for r in a)==2,"registry")
    need(len(list(audit(fixture(0),0)))==23,"control")
    need(any("pre=0:0:0,inside=0:48:0,post=0:-48:0,outer=0:0:0" in r for r in a),"signed")
    for bad in (raw.replace("point=0,ok=1","point=1,ok=1",1),raw.replace("ok=1,allocated=100","ok=0,allocated=100",1),
                raw.replace("allocated=100,committed=200","allocated=300,committed=200",1),
                raw.replace("ordinal=3,point=12","ordinal=4,point=12",1),
                raw.rsplit("\n",1)[0],raw+"\n"+raw.splitlines()[-1],
                raw.replace("ordinal=1,qpc=910","ordinal=1,qpc=1010",1)):
        try: list(audit(bad,1))
        except ValueError: continue
        raise ValueError("negative accepted")
    print("C545D_REBUILD_AUDIT_SELFTEST_PASS,positive=3,negative=7")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--patch",type=Path)
    p.add_argument("--input",type=Path)
    p.add_argument("--arm",type=int,choices=(0,1))
    a=p.parse_args()
    if a.selftest:selftest()
    elif a.patch:
        need(a.patch.name=="c545d_gio_preinit_probe.c","disposable")
        raw=a.patch.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
        a.patch.write_bytes(patch(raw.decode("utf-8").replace("\r\n","\n")).replace("\n",nl).encode("utf-8"))
        print("C545D_REBUILD_CHILD_PATCH_PASS,heapwalk=0,cycles=16")
    elif a.input is not None and a.arm is not None:
        need(a.input.stat().st_size<=1_000_000,"size")
        for row in audit(a.input.read_text(encoding="utf-8-sig"),a.arm): print(row)
    else:p.error("mode")
if __name__=="__main__":main()
