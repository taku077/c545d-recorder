#!/usr/bin/env python3
"""Independent audit of published AppInfo phase summaries, not allocation lineage."""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_256_block_trend import STAMP
from audit_c545d_rebuild_heap_phase_ci import fixture, audit as primary

NAMES=("entry","clear","collect","tables","capable","urls","exts","exeapps","classes","parser","uwp","post","cleanup")
V=r"(\d+:\d+:\d+)"
D=r"(-?\d+:-?\d+:-?\d+)"
MAP=re.compile(r"C545D_REBUILD_MAP,ordinal=(\d+),cycle=(\d+),workers_in_cycle=(\d+)")
POINT=re.compile(r"C545D_REBUILD_POINT,ordinal=(\d+),point=(\d+),phase=(\w+),values="+V+r",delta="+D)
NET=re.compile(r"C545D_REBUILD_NET,ordinal=(\d+),delta="+D+r",peak_allocated=(\d+),peak_committed=(\d+)")
OUT=re.compile(r"C545D_REBUILD_OUTSIDE,ordinal=(\d+),cycle=(\d+),pre="+D+r",inside="+D+r",post="+D+r",outer="+D+r",private_delta=(-?\d+)")
UNQ=re.compile(r"C545D_REBUILD_OUTSIDE_UNQUALIFIED,ordinal=(\d+),cycle=(\d+)")
OUTER=re.compile(r"C545D_REBUILD_OUTER_POINT,cycle=(\d+),values="+V)
INV="C545D_REBUILD_SOURCE_INVENTORY,expected=4,actual=4,differences=0"
DUAL="C545D_CAP_DUAL_EXPORT_PASS,glib=1899,gio=2047,pdb=2"
ENV="C545D_256_CHILD_ENV,cache=1,checked=23,bad=0"
FINAL="C545D_REBUILD_COMPARE_PASS,arms=2,cycles=16,same_dll_pair=1,ownership_proven=0,release_HOLD=1"
KEYS=(0,1,2,16,17,18)
def need(ok,why):
    if not ok: raise ValueError(why)
def vec(s): return tuple(map(int,s.split(":")))
def sub(x,y): return tuple(a-b for a,b in zip(x,y))
def fmt(v): return ":".join(map(str,v))
def valid(v): return 0<=v[0]<=v[1]<=v[2]<=2**64-1

def audit(raw):
    ids=set(); arms={}; a=None; done=False
    for line in raw.splitlines():
        m=STAMP.match(line)
        if not m: continue
        row=line[m.end():]
        if row in (INV,DUAL):
            need(a is None and row not in ids,"identity")
            ids.add(row)
        elif row.startswith("C545D_CAP_SMOKE_BEGIN,"):
            arm=len(arms)
            need(not done and arm<2 and ids=={INV,DUAL} and (a is None or a["state"]==5),"begin")
            need(row==f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={arm}","arm_order")
            a={"state":0,"maps":[],"outer":{}}
            arms[arm]=a
        elif row.startswith("C545D_CAP_SMOKE_EXIT,"):
            need(a is not None and a["state"]==0 and re.fullmatch(fr"C545D_CAP_SMOKE_EXIT,mode=0,arm={arm},code=0,elapsed_ms=\d+",row),"exit")
            a["state"]=1
        elif row.startswith("C545D_256_CHILD_ENV,"):
            need(a is not None and a["state"]==1 and row==ENV,"env")
            a["state"]=2
        elif row.startswith("C545D_REBUILD_MAP,"):
            m=MAP.fullmatch(row)
            need(a is not None and a["state"]==2 and not a["outer"] and m is not None,"map")
            o,c,w=map(int,m.groups())
            ms=a["maps"]
            need(o==len(ms)+1 and o<=(3 if arm else 1) and (not ms or ms[-1]["closed"]),"ordinal")
            need((c==w==0) if o==1 else (1<=c<=16 and w>=1 and c>=ms[-1]["cycle"]),"cycle")
            ms.append({"ordinal":o,"cycle":c,"workers":w,"points":[],"net":None,"closed":False,"outside":None})
        elif row.startswith(("C545D_REBUILD_POINT,","C545D_REBUILD_NET,","C545D_REBUILD_OUTSIDE,","C545D_REBUILD_OUTSIDE_UNQUALIFIED,")):
            need(a is not None and a["state"]==2 and a["maps"] and not a["outer"],"scope")
            b=a["maps"][-1];o=b["ordinal"];p=b["points"]
            need(not b["closed"],"closed")
            if row.startswith("C545D_REBUILD_POINT,"):
                m=POINT.fullmatch(row)
                need(m is not None and b["net"] is None and int(m[1])==o and int(m[2])==len(p)<13,"point")
                v,d=vec(m[4]),vec(m[5])
                need(m[3]==NAMES[len(p)] and valid(v) and d==(sub(v,p[-1]) if p else (0,0,0)),"point_arithmetic")
                p.append(v)
            elif row.startswith("C545D_REBUILD_NET,"):
                m=NET.fullmatch(row)
                need(m is not None and int(m[1])==o and len(p)==13 and b["net"] is None,"net")
                n=sub(p[-1],p[0])
                need(vec(m[2])==n and int(m[3])==max(v[0] for v in p) and int(m[4])==max(v[1] for v in p),"net_arithmetic")
                b["net"]=n
            else:
                need(b["net"] is not None,"missing_net")
                qualified=b["cycle"] in (1,2) and b["workers"]==1
                if qualified:
                    m=OUT.fullmatch(row)
                    need(m is not None and int(m[1])==o and int(m[2])==b["cycle"],"outside")
                    pre,inside,post,outer=map(vec,m.groups()[2:6])
                    need(inside==b["net"] and tuple(x+y+z for x,y,z in zip(pre,inside,post))==outer,"outside_arithmetic")
                    b["outside"]=(pre,inside,post,outer,int(m[7]))
                else:
                    m=UNQ.fullmatch(row)
                    need(m is not None and (int(m[1]),int(m[2]))==(o,b["cycle"]),"unqualified")
                b["closed"]=True
        elif row.startswith("C545D_REBUILD_OUTER_POINT,"):
            m=OUTER.fullmatch(row)
            need(a is not None and a["state"]==2 and m is not None and len(a["maps"])==(3 if arm else 1) and all(b["closed"] for b in a["maps"]),"outer_scope")
            h=a["outer"];i=int(m[1]);v=vec(m[2])
            need(len(h)<6 and i==KEYS[len(h)] and valid(v),"outer_point")
            h[i]=v
        elif row.startswith("C545D_REBUILD_AUDIT_PASS,"):
            need(a is not None and a["state"]==2 and len(a["outer"])==6 and row==f"C545D_REBUILD_AUDIT_PASS,arm={arm},ordinals={3 if arm else 1},points=13,outer_points=6,ownership_proven=0,atomic_snapshot=0","pass")
            for b in a["maps"]:
                if b["outside"] is not None:
                    c=b["cycle"];h=a["outer"];p=b["points"]
                    need(b["outside"][:4]==(sub(p[0],h[c-1]),sub(p[-1],p[0]),sub(h[c],p[-1]),sub(h[c],h[c-1])),"outside_endpoints")
            a["state"]=3
        elif row.startswith("C545D_CAP_SMOKE_RES,"):
            m=re.fullmatch(fr"C545D_CAP_SMOKE_RES,mode=0,arm={arm},private_delta=-?\d+,handle_delta=-?\d+,notifications_delta=-?\d+,cache_hits=(\d+),cache_misses=(\d+),cache_entries=(\d+)",row)
            need(a is not None and a["state"]==3 and m is not None and int(m[2])>0 and 0<int(m[3])<=1024 and (not arm or int(m[1])>0),"resource")
            a["state"]=4
        elif row.startswith("C545D_CAP_SMOKE_AUDIT_PASS,"):
            need(a is not None and a["state"]==4 and row==f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={arm},samples=19,scope_rows=0,ownership_proven=0","resource_pass")
            a["state"]=5
        elif row==FINAL:
            need(not done and len(arms)==2 and all(b["state"]==5 for b in arms.values()),"final")
            done=True
    need(done,"completion")
    return arms

def summarize(raw):
    arms=audit(raw)
    for arm,a in arms.items():
        for b in a["maps"]:
            p=b["points"];ds=[sub(y,x) for x,y in zip(p,p[1:])]
            positive=sum(max(0,d[1]) for d in ds)
            negative=sum(min(0,d[1]) for d in ds)
            yield f"C545D_REBUILD_INDEPENDENT,arm={arm},ordinal={b['ordinal']},cycle={b['cycle']},net={fmt(b['net'])},commit_positive={positive},commit_negative={negative},sampled_peak_allocated={max(v[0] for v in p)},outside_qualified={int(b['outside'] is not None)}"
            for i,d in enumerate(ds,1):
                yield f"C545D_REBUILD_INDEPENDENT_PHASE,arm={arm},ordinal={b['ordinal']},phase={NAMES[i]},delta={fmt(d)}"
            if b["outside"]:
                pre,inside,post,outer,private=b["outside"]
                yield f"C545D_REBUILD_INDEPENDENT_OUTSIDE,arm={arm},ordinal={b['ordinal']},pre={fmt(pre)},inside={fmt(inside)},post={fmt(post)},outer={fmt(outer)},private_delta={private}"
    yield "C545D_REBUILD_INDEPENDENT_PASS,arms=2,ordinals=4,points=13,ownership_proven=0,atomic_snapshot=0"

def sample():
    rows=[INV,DUAL]
    for arm in (0,1):
        rows += [f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={arm}",f"C545D_CAP_SMOKE_EXIT,mode=0,arm={arm},code=0,elapsed_ms=1",ENV]
        rows += list(primary(fixture(arm),arm))
        rows += [f"C545D_CAP_SMOKE_RES,mode=0,arm={arm},private_delta=0,handle_delta=0,notifications_delta=0,cache_hits={32*arm},cache_misses=32,cache_entries=32",f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={arm},samples=19,scope_rows=0,ownership_proven=0"]
    rows.append(FINAL)
    return "\n".join("2026-01-01T00:00:00Z "+r for r in rows)

def selftest():
    raw=sample();out=list(summarize(raw))
    need(len(out)==55,"row_count")
    need(sum("commit_positive=48,commit_negative=0" in r for r in out)==4,"growth")
    need(list(summarize("\n".join("job\tstep\t"+r for r in raw.splitlines())))==out,"prefix")
    for index,bad in enumerate((raw.replace(INV,"",1),raw.replace(DUAL,"",1),raw.replace("point=0,phase=entry","point=1,phase=entry",1),raw.replace("delta=0:0:0","delta=1:0:0",1),raw.replace("peak_allocated=101","peak_allocated=102",1),raw.replace("pre=0:0:0,inside=","pre=0:1:0,inside=",1),"cycle=1,values=101:200:400".join(raw.rsplit("cycle=1,values=100:200:400",1)),raw.replace(FINAL,"",1)),1):
        need(bad!=raw,f"fixture {index} unchanged")
        try: audit(bad)
        except ValueError: continue
        raise ValueError(f"negative fixture {index} accepted")
    print("C545D_REBUILD_INDEPENDENT_SELFTEST_PASS,positive=3,negative=8")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest:selftest()
    elif a.input:
        need(a.input.stat().st_size<=8_000_000,"size")
        for r in summarize(a.input.read_text(encoding="utf-8-sig")):print(r)
    else:p.error("mode")
if __name__=="__main__":main()
