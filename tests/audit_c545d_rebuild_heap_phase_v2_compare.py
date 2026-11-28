#!/usr/bin/env python3
"""Independent raw-evidence replay for phase V2, with conservative QPC margin."""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_256_block_trend import STAMP
from audit_c545d_rebuild_heap_phase_v2_ci import fixture, audit as primary, evidence

NAMES=("entry","clear","collect","tables","capable","urls","exts","exeapps","classes","parser","uwp","post","cleanup")
KEYS=(0,1,2,16,17,18)
PHASES=("worker_begin","worker_scan_end","worker_unlocked","worker_after_notify")
INV="C545D_REBUILD_SOURCE_INVENTORY,expected=4,actual=4,differences=0"
DUAL="C545D_CAP_DUAL_EXPORT_PASS,glib=1899,gio=2047,pdb=2"
ENV="C545D_256_CHILD_ENV,cache=1,checked=23,bad=0"
FINAL="C545D_REBUILD_V2_COMPARE_PASS,arms=2,cycles=16,same_dll_pair=1,ownership_proven=0,release_HOLD=1"
def need(x,msg):
    if not x: raise ValueError(msg)
def vec(x):return ":".join(map(str,x))
def delta(a,b):return tuple(y-x for x,y in zip(a,b))
def valid(v):return 0<=v[0]<=v[1]<=v[2]<=2**64-1
def fields(row,names):
    a=row.split(",")[1:]
    need(len(a)==len(names),"field_count")
    out=[]
    for x,k in zip(a,names):
        need(x.startswith(k+"="),"field_name")
        n=x[len(k)+1:]
        need(re.fullmatch(r"\d+",n) is not None,"field_number")
        out.append(int(n))
    return out

def replay(rows,arm):
    h={};q={};p={};w={};c={};res={};freq=0
    for row in rows:
        tag,*v=row.split(",")
        if tag=="C545D_REBUILD_HEAP":
            o,i,ok,*xyz=fields(row,("ordinal","point","ok","allocated","committed","reserved"))
            d=p.setdefault(o,[])
            need(ok==1 and i==len(d)<13 and valid(xyz),"phase")
            d.append(tuple(xyz))
        elif tag=="C545D_256_HEAP":
            need(len(v)==10 and all(x.isdecimal() for x in v[1:]),"heap_format")
            k,*x=map(int,v[1:])
            need(k not in h and valid(x[:3]) and valid(x[3:6]) and x[6]>0 and x[7]==0,"heap")
            # v: label,cycle,6 byte counters,heap count,error count
            need(v[0]==("baseline" if k==0 else "after_cleanup" if k==17 else "settled_cleanup" if k==18 else "cycle"),"heap_label")
            h[k]=tuple(x[:3])
        elif tag=="C545D_REBUILD_OUTER_QPC":
            k,a,b=fields(row,("cycle","begin","end"))
            need(k not in q and 0<a<=b,"qpc")
            q[k]=(a,b)
        elif tag=="C545D_CI_APPINFO_QPC":
            need(len(v)==3 and v[0].startswith("phase="),"worker_format")
            phase=v[0][6:]
            o,t=fields(tag+","+",".join(v[1:]),("ordinal","qpc"))
            need(t>0 and phase in set(PHASES)|{"parser_begin","parser_end","registry_callback"},"worker_phase")
            if phase in PHASES:
                d=w.setdefault(o,{})
                need(o>0 and phase not in d,"worker_duplicate")
                d[phase]=t
        elif tag in ("C545D_CI_ACTIVE_EPOCH","GIO_PROBE"):
            need(len(v)==5 and all(x.isdecimal() for x in v[1:]),"resource_format")
            k,*x=map(int,v[1:])
            d=c if tag=="C545D_CI_ACTIVE_EPOCH" else res
            need(k not in d and v[0]==("baseline" if k==0 else "after_cleanup" if k==17 else "settled_cleanup" if k==18 else "cycle"),"resource_key")
            d[k]=tuple(x)
        elif tag=="C545D_GIO_16_FREQ":
            need(freq==0,"frequency_duplicate")
            freq=fields(row,("hz",))[0]
        else:raise ValueError("unexpected evidence")
    need(freq>0 and tuple(h)==tuple(q)==KEYS and list(c)==list(range(17)) and list(res)==list(range(19)),"coverage")
    need(all(v[1]>0 and v[2]>0 for v in res.values()),"resource_range")
    need(all(c[i][0]>c[i-1][0] and c[i][1]>=c[i-1][1] and c[i][2]>=c[i-1][2] for i in range(1,17)),"clock_order")
    need(all(q[b][0]>q[a][1] for a,b in zip(KEYS,KEYS[1:])) and all(q[i][1]<=c[i][0] for i in KEYS[:4]),"heap_order")
    need(list(w)==list(range(1,len(w)+1)) and list(p)==([1,2,3] if arm else [1]),"ordinals")
    spans={}
    for o,d in w.items():
        need(set(d)==set(PHASES),"worker_coverage")
        x=tuple(d[k] for k in PHASES)
        need(tuple(sorted(x))==x,"worker_order")
        spans[o]=x[0],x[1],x[-1]
    need(all(o in spans and len(v)==13 for o,v in p.items()),"phase_coverage")
    counts=[]
    for i in range(1,17):
        counts.append(sum(not (b<=c[i-1][0] or a>c[i][0]) for a,b,_ in spans.values()))
    cross=sum(1 for a,_,b in spans.values() for v in c.values() if a<=v[0]<b)
    out=[f"C545D_REBUILD_V2_COVERAGE,arm={arm},workers={len(w)},boundary_crossings={cross},uncovered_cycles={counts.count(0)},control_active_cycles={sum(x>0 for x in counts) if not arm else 0}"]
    safe=[]
    for o,v in p.items():
        start,scan,finish=spans[o]
        cycle=next((i for i in range(1,17) if c[i-1][0]<scan<=c[i][0]),0) if o!=1 else 0
        n=counts[cycle-1] if cycle else 0
        qual=robust=False
        if cycle in (1,2):
            left=q[cycle-1][1];right=q[cycle][0]
            margins=[start-left,right-finish]
            others=[max(left-end,begin-right) for k,(begin,_,end) in spans.items() if k!=o]
            qual=min(margins)>0 and all(x>=0 for x in others)
            robust=qual and min(margins+others)>1
        out.append(f"C545D_REBUILD_V2_MAP,ordinal={o},cycle={cycle},workers_in_cycle={n},outside_qualified={int(qual)}")
        for k,x in enumerate(v):
            d=delta(v[k-1],x) if k else (0,0,0)
            out.append(f"C545D_REBUILD_POINT,ordinal={o},point={k},phase={NAMES[k]},values={vec(x)},delta={vec(d)}")
        net=delta(v[0],v[-1])
        out.append(f"C545D_REBUILD_NET,ordinal={o},delta={vec(net)},peak_allocated={max(x[0] for x in v)},peak_committed={max(x[1] for x in v)}")
        if qual:
            pre=delta(h[cycle-1],v[0]);post=delta(v[-1],h[cycle]);outer=delta(h[cycle-1],h[cycle])
            out.append(f"C545D_REBUILD_OUTSIDE,ordinal={o},cycle={cycle},pre={vec(pre)},inside={vec(net)},post={vec(post)},outer={vec(outer)},private_delta={res[cycle][2]-res[cycle-1][2]}")
        else:out.append(f"C545D_REBUILD_OUTSIDE_UNQUALIFIED,ordinal={o},cycle={cycle}")
        safe.append(f"C545D_REBUILD_V2_INDEPENDENT,arm={arm},ordinal={o},cycle={cycle},net={vec(net)},outside_qualified={int(qual)},qpc_margin_gt1={int(robust)}")
    for i in KEYS:out.append(f"C545D_REBUILD_OUTER_POINT,cycle={i},values={vec(h[i])}")
    out.append(f"C545D_REBUILD_V2_AUDIT_PASS,arm={arm},ordinals={len(p)},points=13,outer_points=6,ownership_proven=0,atomic_snapshot=0")
    return out,safe

def audit_log(raw):
    ids=set();arms=[];a=None;done=False
    for line in raw.splitlines():
        m=STAMP.match(line)
        if not m:continue
        row=line[m.end():]
        if row in (INV,DUAL):
            need(a is None and row not in ids,"identity");ids.add(row)
        elif row.startswith("C545D_CAP_SMOKE_BEGIN,"):
            i=len(arms);need(not done and i<2 and ids=={INV,DUAL} and (a is None or a["state"]==7),"arm")
            need(row==f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={i}","arm_order")
            a={"state":0,"rows":[],"summary":[]};arms.append(a)
        elif row.startswith("C545D_CAP_SMOKE_EXIT,"):
            need(a is not None and a["state"]==0 and re.fullmatch(fr"C545D_CAP_SMOKE_EXIT,mode=0,arm={i},code=0,elapsed_ms=\d+",row),"exit");a["state"]=1
        elif row.startswith("C545D_256_CHILD_ENV,"):
            need(a is not None and a["state"]==1 and row==ENV,"env");a["state"]=2
        elif row.startswith("C545D_REBUILD_V2_EVIDENCE_BEGIN,"):
            need(a is not None and a["state"]==2,"evidence_begin")
            j,n=fields(row,("arm","rows"));need(j==i and 0<n<=400,"evidence_count");a["n"]=n;a["state"]=3
        elif row.startswith("C545D_REBUILD_V2_EVIDENCE_END,"):
            need(a is not None and a["state"]==3 and row==f"C545D_REBUILD_V2_EVIDENCE_END,arm={i}" and len(a["rows"])==a["n"],"evidence_end")
            a["expected"],a["safe"]=replay(a["rows"],i);a["state"]=4
        elif a is not None and a["state"]==3:
            need(len(a["rows"])<a["n"],"evidence_overflow");a["rows"].append(row)
        elif row.startswith(("C545D_REBUILD_V2_COVERAGE,","C545D_REBUILD_V2_MAP,","C545D_REBUILD_POINT,","C545D_REBUILD_NET,","C545D_REBUILD_OUTSIDE,","C545D_REBUILD_OUTSIDE_UNQUALIFIED,","C545D_REBUILD_OUTER_POINT,","C545D_REBUILD_V2_AUDIT_PASS,")):
            need(a is not None and a["state"]==4,"summary_state");a["summary"].append(row)
            if row.startswith("C545D_REBUILD_V2_AUDIT_PASS,"):
                need(a["summary"]==a["expected"],"summary_mismatch");a["state"]=5
        elif row.startswith("C545D_CAP_SMOKE_RES,"):
            need(a is not None and a["state"]==5 and re.fullmatch(fr"C545D_CAP_SMOKE_RES,mode=0,arm={i},private_delta=-?\d+,handle_delta=-?\d+,notifications_delta=-?\d+,cache_hits=\d+,cache_misses=\d+,cache_entries=\d+",row),"resource");a["state"]=6
        elif row.startswith("C545D_CAP_SMOKE_AUDIT_PASS,"):
            need(a is not None and a["state"]==6 and row==f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={i},samples=19,scope_rows=0,ownership_proven=0","resource_pass");a["state"]=7
        elif row==FINAL:
            need(not done and len(arms)==2 and all(b["state"]==7 for b in arms),"final");done=True
    need(done,"completion")
    return [x for a in arms for x in a["safe"]]+["C545D_REBUILD_V2_INDEPENDENT_PASS,arms=2,ordinals=4,points=13,raw_replay=1,ownership_proven=0"]

def sample():
    rows=[INV,DUAL]
    for i in (0,1):
        raw=fixture(i);ev=evidence(raw)
        rows += [f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={i}",f"C545D_CAP_SMOKE_EXIT,mode=0,arm={i},code=0,elapsed_ms=1",ENV,f"C545D_REBUILD_V2_EVIDENCE_BEGIN,arm={i},rows={len(ev)}"]+ev+[f"C545D_REBUILD_V2_EVIDENCE_END,arm={i}"]+list(primary(raw,i))
        rows += [f"C545D_CAP_SMOKE_RES,mode=0,arm={i},private_delta=0,handle_delta=0,notifications_delta=0,cache_hits={i},cache_misses=32,cache_entries=32",f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={i},samples=19,scope_rows=0,ownership_proven=0"]
    return "\n".join("2026-01-01T00:00:00Z "+r for r in rows+[FINAL])

def selftest():
    raw=sample();out=audit_log(raw)
    need(len(out)==5 and sum("qpc_margin_gt1=1" in x for x in out)==2,"positive")
    need(audit_log("\n".join("job\tstep\t"+r for r in raw.splitlines()))==out,"prefix")
    x=fixture(1).replace("phase=worker_after_notify,ordinal=2,qpc=1013","phase=worker_after_notify,ordinal=2,qpc=1105",1)
    a,b=replay(evidence(x),1);need(a==list(primary(x,1)) and "boundary_crossings=1" in a[0],"crossing")
    x=fixture(1).replace("begin=1080,end=1085","begin=1014,end=1015",1)
    a,b=replay(evidence(x),1);need(a==list(primary(x,1)) and any("ordinal=2,cycle=1" in s and "outside_qualified=1,qpc_margin_gt1=0" in s for s in b),"one_tick")
    for bad in (raw.replace(INV,"",1),raw.replace("ok=1,allocated=100","ok=1,allocated=102",1),raw.replace("delta=0:0:0","delta=1:0:0",1),raw.replace("rows=","rows=9",1),raw.replace(FINAL,"",1),raw.replace("begin=980,end=985","begin=986,end=985",1)):
        need(bad!=raw,"mutation")
        try:audit_log(bad)
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_REBUILD_V2_INDEPENDENT_SELFTEST_PASS,positive=4,negative=6")

def main():
    p=argparse.ArgumentParser();p.add_argument("--selftest",action="store_true");p.add_argument("--input",type=Path);a=p.parse_args()
    if a.selftest:selftest()
    elif a.input:
        need(a.input.stat().st_size<=8_000_000,"size")
        for row in audit_log(a.input.read_text(encoding="utf-8-sig")):print(row)
    else:p.error("mode")
if __name__=="__main__":main()
