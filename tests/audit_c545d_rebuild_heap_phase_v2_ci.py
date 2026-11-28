#!/usr/bin/env python3
"""Phase census v2: preserve valid internal samples even across outer boundaries."""
import argparse
import re
from pathlib import Path
from audit_c545d_rebuild_heap_phase_ci import (
    patch as patch1, ROW, HEAP, KEYS, NAMES, valid, diff, fmt, fixture as fixture1, need)
from audit_c545d_gio_16_cycle_ci import CLOCK, RESOURCE, WORKER, FREQ, PHASES

HQ=re.compile(r"C545D_REBUILD_OUTER_QPC,cycle=(\d+),begin=(\d+),end=(\d+)")
WORKER_NAMES=set(PHASES)|{"registry_callback","parser_begin","parser_end"}

def patch(s):
    s=patch1(s)
    a="    DWORD n, found, i, primary_count=0, errors=0;"
    b="    n=GetProcessHeaps(0,NULL);"
    c='    printf("C545D_256_HEAP,'
    for old,new in ((a,a+"\n    LARGE_INTEGER c545d_hbegin, c545d_hend;"),
                   (b,"    if(!QueryPerformanceCounter(&c545d_hbegin)) exit(25);\n"+b),
                   (c,"    if(!QueryPerformanceCounter(&c545d_hend)) exit(26);\n"+c)):
        need(s.count(old)==1,"child_qpc_anchor")
        s=s.replace(old,new,1)
    a="    if(errors) exit(24);"
    need(s.count(a)==1,"child_end_anchor")
    return s.replace(a,r'''    printf("C545D_REBUILD_OUTER_QPC,cycle=%d,begin=%lld,end=%lld\n",
        cycle,(long long)c545d_hbegin.QuadPart,(long long)c545d_hend.QuadPart);
    fflush(stdout);
'''+a,1)

def evidence(raw):
    # Only fixed numeric formats and known phase names, no arbitrary log text.
    allowed=(ROW,HEAP,HQ,CLOCK,RESOURCE,FREQ)
    rows=[]
    for line in raw.splitlines():
        m=WORKER.fullmatch(line)
        if any(rx.fullmatch(line) for rx in allowed) or (m and m[1] in WORKER_NAMES):
            rows.append(line)
    need(0<len(rows)<=400,"evidence_size")
    return rows

def parse(raw,arm):
    points={};heaps={};brackets={};workers={};clocks={};res={};freq=None
    for line in raw.splitlines():
        if line.startswith("C545D_REBUILD_HEAP,"):
            m=ROW.fullmatch(line);need(m is not None,"phase_format")
            o,k,*v=map(int,m.groups())
            need(o in (1,2,3) and k==len(points.setdefault(o,[]))<13 and valid(v),"phase_order")
            points[o].append(tuple(v))
        elif line.startswith("C545D_256_HEAP,"):
            m=HEAP.fullmatch(line);need(m is not None,"heap_format")
            k=(m[1],int(m[2]));v=tuple(map(int,m.groups()[2:]))
            need(k not in heaps and valid(v[:3]) and valid(v[3:6]) and v[6]>0 and v[7]==0,"heap_valid")
            heaps[k]=v[:3]
        elif line.startswith("C545D_REBUILD_OUTER_QPC,"):
            m=HQ.fullmatch(line);need(m is not None,"heap_qpc")
            k,a,b=map(int,m.groups())
            need(k not in brackets and 0<a<=b,"heap_qpc_range")
            brackets[k]=(a,b)
        elif line.startswith("C545D_CI_ACTIVE_EPOCH,"):
            m=CLOCK.fullmatch(line);need(m is not None,"clock_format")
            k=(m[1],int(m[2]));v=tuple(map(int,m.groups()[2:]))
            need(k not in clocks and v[0]>0,"clock")
            clocks[k]=v
        elif line.startswith("GIO_PROBE,"):
            m=RESOURCE.fullmatch(line);need(m is not None,"resource_format")
            k=(m[1],int(m[2]));v=tuple(map(int,m.groups()[2:]))
            need(k not in res and v[1]>0 and v[2]>0,"resource")
            res[k]=v
        elif line.startswith("C545D_GIO_16_FREQ,"):
            m=FREQ.fullmatch(line);need(m is not None and freq is None and int(m[1])>0,"freq")
            freq=int(m[1])
        elif line.startswith("C545D_CI_APPINFO_QPC,"):
            m=WORKER.fullmatch(line);need(m is not None and m[1] in WORKER_NAMES and int(m[3])>0,"worker_format")
            if m[1] not in PHASES:continue
            o=int(m[2]);d=workers.setdefault(o,{})
            need(o>0 and m[1] not in d,"worker_duplicate")
            d[m[1]]=int(m[3])
    ks=[("baseline",0)]+[("cycle",i) for i in range(1,17)]
    need(freq and list(clocks)==ks and list(res)==ks+KEYS[-2:],"coverage")
    need(list(heaps)==KEYS and list(brackets)==[k[1] for k in KEYS],"heap_coverage")
    c=[clocks[k] for k in ks]
    need(all(b[0]>a[0] and b[1]>=a[1] and b[2]>=a[2] for a,b in zip(c,c[1:])),"clock_order")
    need(all(brackets[b][0]>brackets[a][1] for a,b in zip(brackets,list(brackets)[1:])),"heap_qpc_order")
    need(all(brackets[k[1]][1]<=c[k[1]][0] for k in KEYS[:-2]),"heap_before_checkpoint")
    need(list(workers)==list(range(1,len(workers)+1)),"worker_ordinals")
    for w in workers.values():
        need(set(w)==set(PHASES),"worker_incomplete")
        t=[w[p] for p in PHASES];need(t==sorted(t),"worker_order")
    need(list(points)==([1,2,3] if arm else [1]) and all(len(v)==13 for v in points.values()),"phase_coverage")
    need(all(o in workers for o in points),"phase_worker")
    return points,heaps,brackets,workers,c,res

def audit(raw,arm):
    points,heaps,hq,workers,c,res=parse(raw,arm)
    t=[v[0] for v in c]
    spans={o:(w[PHASES[0]],w[PHASES[1]],w[PHASES[-1]]) for o,w in workers.items()}
    counts=[sum(a<=t[i] and b>t[i-1] for a,b,_ in spans.values()) for i in range(1,17)]
    cross=sum(a<=q<b for a,_,b in spans.values() for q in t)
    yield f"C545D_REBUILD_V2_COVERAGE,arm={arm},workers={len(workers)},boundary_crossings={cross},uncovered_cycles={sum(n==0 for n in counts)},control_active_cycles={sum(n>0 for n in counts) if not arm else 0}"
    for o,v in points.items():
        a,b,finish=spans[o]
        # Map by scan completion, not post-notify completion. Explicit qualification below.
        matches=[i for i in range(1,17) if t[i-1]<b<=t[i]]
        cycle=matches[0] if matches else 0
        if o==1:cycle=0
        n=counts[cycle-1] if cycle else 0
        # A complete worker must lie strictly between the actual heap snapshots;
        # no other worker may intersect the same bracket. No inference from
        # checkpoint timestamps alone or partial worker spans.
        qualified=False
        if o>1 and cycle in (1,2):
            left=hq[cycle-1][1];right=hq[cycle][0]
            qualified=(left<a<=b<=finish<right and
                       all(other==o or end<=left or start>=right for other,(start,_,end) in spans.items()))
        yield f"C545D_REBUILD_V2_MAP,ordinal={o},cycle={cycle},workers_in_cycle={n},outside_qualified={int(qualified)}"
        for k,p in enumerate(v):
            yield f"C545D_REBUILD_POINT,ordinal={o},point={k},phase={NAMES[k]},values={fmt(p)},delta={fmt(diff(v[k-1],p) if k else (0,0,0))}"
        net=diff(v[0],v[-1])
        yield f"C545D_REBUILD_NET,ordinal={o},delta={fmt(net)},peak_allocated={max(p[0] for p in v)},peak_committed={max(p[1] for p in v)}"
        if qualified:
            before=heaps[("baseline",0) if cycle==1 else ("cycle",1)];after=heaps["cycle",cycle]
            pre=diff(before,v[0]);post=diff(v[-1],after);outer=diff(before,after)
            need(tuple(x+y+z for x,y,z in zip(pre,net,post))==outer,"telescoping")
            yield f"C545D_REBUILD_OUTSIDE,ordinal={o},cycle={cycle},pre={fmt(pre)},inside={fmt(net)},post={fmt(post)},outer={fmt(outer)},private_delta={res['cycle',cycle][2]-res['baseline' if cycle==1 else 'cycle',cycle-1][2]}"
        else:yield f"C545D_REBUILD_OUTSIDE_UNQUALIFIED,ordinal={o},cycle={cycle}"
    for k,v in heaps.items():
        yield f"C545D_REBUILD_OUTER_POINT,cycle={k[1]},values={fmt(v)}"
    yield f"C545D_REBUILD_V2_AUDIT_PASS,arm={arm},ordinals={len(points)},points=13,outer_points=6,ownership_proven=0,atomic_snapshot=0"

def fixture(arm=1):
    raw=fixture1(arm)
    rows=[]
    for line in raw.splitlines():
        rows.append(line)
        m=HEAP.fullmatch(line)
        if m:
            i=int(m[2]);q=1000+100*i-20
            rows.append(f"C545D_REBUILD_OUTER_QPC,cycle={i},begin={q},end={q+5}")
    return "\n".join(rows)

def selftest():
    raw=fixture()
    a=list(audit(raw,1))
    need(len(a)==56 and sum("C545D_REBUILD_OUTSIDE," in s for s in a)==2,"registry")
    need(len(list(audit(fixture(0),0)))==24,"control")
    crossing=raw.replace("phase=worker_after_notify,ordinal=2,qpc=1013","phase=worker_after_notify,ordinal=2,qpc=1105",1)
    need(crossing!=raw,"fixture_mutation")
    b=list(audit(crossing,1))
    need("boundary_crossings=1" in b[0] and any("ordinal=2,cycle=1,workers_in_cycle=1,outside_qualified=0" in x for x in b),"crossing_preserved")
    need(sum("C545D_REBUILD_POINT," in x for x in b)==39,"internal_preserved")
    need(list(audit("\n".join(evidence(raw)),1))==a,"numeric_replay")
    for bad in (raw.replace("point=0,ok=1","point=1,ok=1",1),raw.replace("begin=980,end=985","begin=986,end=985",1),
                raw.replace("begin=980,end=985","begin=1001,end=1002",1),
                raw.replace("phase=worker_after_notify,ordinal=2","phase=worker_begin,ordinal=2",1),
                raw.rsplit("\n",1)[0],raw.replace("allocated=100,committed=200","allocated=300,committed=200",1)):
        need(bad!=raw,"negative_mutation")
        try:list(audit(bad,1))
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_REBUILD_V2_SELFTEST_PASS,positive=4,negative=6")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--patch",type=Path)
    p.add_argument("--input",type=Path)
    p.add_argument("--arm",type=int,choices=(0,1))
    p.add_argument("--evidence",action="store_true")
    a=p.parse_args()
    if a.selftest:selftest()
    elif a.patch:
        need(a.patch.name=="c545d_gio_preinit_probe.c","disposable")
        raw=a.patch.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
        a.patch.write_bytes(patch(raw.decode("utf-8").replace("\r\n","\n")).replace("\n",nl).encode("utf-8"))
        print("C545D_REBUILD_V2_CHILD_PATCH_PASS,heapwalk=0,cycles=16")
    elif a.input:
        need(a.input.stat().st_size<=1_000_000,"size")
        raw=a.input.read_text(encoding="utf-8-sig")
        if a.evidence:
            for row in evidence(raw):print(row)
        else:
            need(a.arm is not None,"arm")
            for row in audit(raw,a.arm):print(row)
    else:p.error("mode")
if __name__=="__main__":main()
