#!/usr/bin/env python3
"""Independent published XML census arithmetic audit; not raw pointer tracking."""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_256_block_trend import STAMP
from audit_c545d_xml_lifetime_ci import fixture, report

P=r"(\d+(?::\d+){14})"
S=r"(\d+(?::\d+){9})"
D=r"(-?\d+(?::-?\d+){12})"
SCAN=re.compile(r"C545D_XML_SCAN,seq=(\d+),parser="+P+r",stream="+S+r",cumulative_residual="+D+r",window_residual="+D+r",coverage_gap=([01]),packages=(\d+)")
TOTAL=re.compile(r"C545D_XML_TOTAL,arm=([01]),parser="+P+r",stream="+S+r",residual="+D)
PASS=re.compile(r"C545D_XML_AUDIT_PASS,arm=([01]),scans=(\d+),residual_scans=(\d+),coverage_gaps=(\d+),close_failures=(\d+),reader_destruction_proven=0")
RESOURCE=re.compile(r"C545D_CAP_SMOKE_RES,mode=0,arm=([01]),private_delta=(-?\d+),handle_delta=(-?\d+),notifications_delta=(-?\d+),cache_hits=(\d+),cache_misses=(\d+),cache_entries=(\d+)")
INV="C545D_XML_SOURCE_INVENTORY,expected=5,actual=5,differences=0"
DUAL="C545D_CAP_DUAL_EXPORT_PASS,glib=1899,gio=2047,pdb=2"
FINAL="C545D_XML_COMPARE_PASS,arms=2,cycles=16,same_dll_pair=1,reader_destruction_proven=0,release_HOLD=1"
ENV="C545D_256_CHILD_ENV,cache=1,checked=23,bad=0"
MAX=2**31-1

def need(ok,why):
    if not ok: raise ValueError(why)

def vec(s): return tuple(map(int,s.split(":")))
def add(a,b): return tuple(x+y for x,y in zip(a,b))
# Combined vector indices: parser[0:15], stream[15:25].
# Independent conservation matrix, positive side minus negative side.
EQ=(((0,),(1,2)),((1,),(3,4)),((3,),(5,6)),((5,),(7,8)),
    ((5,),(9,)),((3,),(10,)),((7,),(11,12)),((4,),(13,14)),
    ((3,),(15,)),((4,),(24,)),((15,),(16,)),((17,),(18,)),((16,),(19,20)))
def residual(v):
    return tuple(sum(v[i] for i in a)-sum(v[i] for i in b) for a,b in EQ)

def audit(raw):
    ids=set();arms={};a=None;done=False
    for line in raw.splitlines():
        m=STAMP.match(line)
        if not m: continue
        row=line[m.end():]
        if row in (INV,DUAL):
            need(row not in ids and a is None,"identity")
            ids.add(row)
        elif row.startswith("C545D_CAP_SMOKE_BEGIN,"):
            arm=len(arms)
            need(not done and arm<2 and ids=={INV,DUAL} and (a is None or a["resource_pass"]),"begin")
            need(row==f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={arm}","arm_order")
            a={"sum":(0,)*25,"rows":[],"state":0,"resource_pass":False}
            arms[arm]=a
        elif row.startswith("C545D_CAP_SMOKE_EXIT,"):
            need(a is not None and a["state"]==0 and re.fullmatch(fr"C545D_CAP_SMOKE_EXIT,mode=0,arm={arm},code=0,elapsed_ms=\d+",row),"exit")
            a["state"]=1
        elif row.startswith("C545D_256_CHILD_ENV,"):
            need(a is not None and a["state"]==1 and row==ENV,"env")
            a["state"]=2
        elif row.startswith("C545D_XML_SCAN,"):
            m=SCAN.fullmatch(row)
            need(a is not None and a["state"]==2 and m is not None,"scan")
            need(int(m[1])==len(a["rows"])+1 and len(a["rows"])<(18 if arm else 1),"scan_order")
            p,s,t,w=map(vec,m.groups()[1:5]); gap,n=map(int,m.groups()[5:])
            v=p+s
            a["sum"]=add(a["sum"],v)
            need(all(0<=x<=MAX for x in a["sum"]) and 0<=n<=MAX,"range")
            need(residual(v)==w and residual(a["sum"])==t,"conservation")
            need(gap==int(n<=0 or n!=p[0] or any(p[j]<=0 for j in (1,3,5,7))),"coverage_flag")
            a["rows"].append((int(any(t) or any(w)),gap,n))
        elif row.startswith("C545D_XML_TOTAL,"):
            m=TOTAL.fullmatch(row)
            need(a is not None and a["state"]==2 and m is not None and int(m[1])==arm and len(a["rows"])==(18 if arm else 1),"total")
            p,s,t=map(vec,m.groups()[1:])
            need(p+s==a["sum"] and t==residual(a["sum"]),"total_arithmetic")
            a["state"]=3
        elif row.startswith("C545D_XML_AUDIT_PASS,"):
            m=PASS.fullmatch(row)
            need(a is not None and a["state"]==3 and m is not None and int(m[1])==arm,"pass")
            v=a["sum"];rr=a["rows"]
            expected=(len(rr),sum(r[0] for r in rr),sum(r[1] for r in rr),v[14]+v[20])
            need(tuple(map(int,m.groups()[1:]))==expected,"pass_arithmetic")
            a["summary"]=expected
            a["state"]=4
        elif row.startswith("C545D_CAP_SMOKE_RES,"):
            m=RESOURCE.fullmatch(row)
            need(a is not None and a["state"]==4 and m is not None and int(m[1])==arm,"resource")
            hits,miss,entries=map(int,m.groups()[4:])
            need(hits+miss==sum(r[2] for r in a["rows"]) and miss>0 and 0<entries<=1024 and (not arm or hits>0),"cache_total")
            a["resource"]=tuple(map(int,m.groups()[1:4]))
            a["state"]=5
        elif row.startswith("C545D_CAP_SMOKE_AUDIT_PASS,"):
            need(a is not None and a["state"]==5 and row==f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={arm},samples=19,scope_rows=0,ownership_proven=0","resource_pass")
            a["resource_pass"]=True
            a["state"]=6
        elif row==FINAL:
            need(not done and len(arms)==2 and all(b["resource_pass"] for b in arms.values()),"final")
            done=True
    need(done,"completion")
    return arms

def summarize(raw):
    arms=audit(raw)
    for arm,a in arms.items():
        n,res,gaps,close=a["summary"];v=a["sum"]
        yield (f"C545D_XML_INDEPENDENT_ARM,arm={arm},scans={n},residual_scans={res},coverage_gaps={gaps},close_failures={close},"
               f"attempt={v[0]},open_fail={v[2]},reader_fail={v[6]},input_fail={v[8]},parse_fail={v[12]},"
               f"born={v[15]},final={v[16]},add={v[17]},release={v[18]},close_ok={v[19]},stat_default={v[21]},stat_noname={v[22]},stat_other={v[23]}")
        yield f"C545D_XML_INDEPENDENT_RESIDUAL,arm={arm},values="+":".join(map(str,residual(v)))
    yield "C545D_XML_INDEPENDENT_PASS,arms=2,metrics=25,equations=13,reader_destruction_proven=0"

def sample(anomaly=False,failures=False):
    rows=[INV,DUAL]
    for arm in (0,1):
        rows += [f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={arm}",f"C545D_CAP_SMOKE_EXIT,mode=0,arm={arm},code=0,elapsed_ms=1",ENV]
        rows += list(report(fixture(arm,anomaly and arm==1,failures),arm))
        rows += [f"C545D_CAP_SMOKE_RES,mode=0,arm={arm},private_delta=0,handle_delta=0,notifications_delta=0,cache_hits={34 if arm else 0},cache_misses=2,cache_entries=2",f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={arm},samples=19,scope_rows=0,ownership_proven=0"]
    rows.append(FINAL)
    return "\n".join("2026-01-01T00:00:00Z "+r for r in rows)

def selftest():
    raw=sample()
    need(len(list(summarize(raw)))==5,"balanced")
    need("residual_scans=2" in list(summarize(sample(True)))[2],"transient")
    need("open_fail=18" in list(summarize(sample(failures=True)))[2],"failure")
    need(list(summarize("\n".join("job\tstep\t"+r for r in raw.splitlines())))==list(summarize(raw)),"prefix")
    for bad in (raw.replace(INV,"",1),raw.replace(DUAL,"",1),raw.replace("seq=1,","seq=2,",1),
                raw.replace("window_residual=0:","window_residual=1:",1),raw.replace("cumulative_residual=0:","cumulative_residual=1:",1),
                raw.replace("coverage_gap=0","coverage_gap=1",1),raw.replace("residual_scans=0","residual_scans=1",1),
                raw.replace("cache_hits=34","cache_hits=33",1),raw.replace(FINAL,"",1)):
        try: audit(bad)
        except ValueError: continue
        raise ValueError("negative accepted")
    print("C545D_XML_INDEPENDENT_SELFTEST_PASS,positive=4,negative=9")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest:selftest()
    elif a.input:
        need(a.input.stat().st_size<=8_000_000,"size")
        for row in summarize(a.input.read_text(encoding="utf-8-sig")):print(row)
    else:p.error("mode")
if __name__=="__main__":main()
