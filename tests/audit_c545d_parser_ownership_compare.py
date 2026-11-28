#!/usr/bin/env python3
"""Independently audit published ownership summaries from the native CI log.
Not a pointer identity or OS-internal lifetime audit.
"""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_256_block_trend import STAMP
from audit_c545d_parser_ownership_ci import fixture, report

V = r"(\d+(?::\d+){14})"
D = r"(-?\d+(?::-?\d+){14})"
SCAN = re.compile(r"C545D_OWN_SCAN,seq=(\d+),acq="+V+r",rel="+V+r",failed="+V+r",delta="+D+r",raw_result=([01]),coverage_gap=([01]),hits_delta=(\d+),misses_delta=(\d+)")
SLOT = re.compile(r"C545D_OWN_SLOT,slot=(\d+),acq=(\d+),rel=(\d+),failed=(\d+),net=(-?\d+),min=(-?\d+),max=(-?\d+),nonzero_scans=(\d+)")
PASS = re.compile(r"C545D_OWN_AUDIT_PASS,arm=([01]),scans=(\d+),slots=15,mismatch_scans=(\d+),failed_outputs=(\d+),raw_failures=(\d+),coverage_gaps=(\d+),global_destruction_proven=0")
BEGIN = re.compile(r"C545D_CAP_SMOKE_BEGIN,mode=0,arm=([01])")
EXIT = re.compile(r"C545D_CAP_SMOKE_EXIT,mode=0,arm=([01]),code=0,elapsed_ms=\d+")
FINAL = "C545D_OWN_COMPARE_PASS,arms=2,cycles=16,same_dll_pair=1,global_destruction_proven=0,release_HOLD=1"
DUAL = "C545D_CAP_DUAL_EXPORT_PASS,glib=1899,gio=2047,pdb=2"
INV = "C545D_OWN_SOURCE_INVENTORY,expected=4,actual=4,differences=0"

def need(ok, msg):
    if not ok: raise ValueError(msg)

def vec(s): return tuple(map(int,s.split(":")))

def audit(raw):
    arms={}; arm=None; done=False; identity=set()
    for line in raw.splitlines():
        stamp=STAMP.match(line)
        if not stamp: continue
        row=line[stamp.end():]
        if row in (DUAL,INV):
            need(row not in identity and not arms,"identity_order")
            identity.add(row)
        elif row.startswith("C545D_CAP_SMOKE_BEGIN,"):
            m=BEGIN.fullmatch(row)
            need(m is not None and not done and len(identity)==2,"begin")
            need(arm is None or arms[arm]["pass"] is not None,"previous_incomplete")
            arm=int(m[1]);need(arm==len(arms) and arm<2,"arm_order")
            arms[arm]={"scan":[],"slot":[],"pass":None,"exit":False,"env":False,"resource":False}
        elif row.startswith("C545D_CAP_SMOKE_EXIT,"):
            m=EXIT.fullmatch(row)
            need(m is not None and arm==int(m[1]) and not arms[arm]["exit"],"exit")
            arms[arm]["exit"]=True
        elif row.startswith("C545D_256_CHILD_ENV,"):
            need(arm is not None and arms[arm]["exit"] and not arms[arm]["env"] and row=="C545D_256_CHILD_ENV,cache=1,checked=23,bad=0","env")
            arms[arm]["env"]=True
        elif row.startswith(("C545D_OWN_SCAN,","C545D_OWN_SLOT,","C545D_OWN_AUDIT_PASS,")):
            need(arm is not None and arms[arm]["env"] and arms[arm]["pass"] is None,"scope")
            a=arms[arm]
            if row.startswith("C545D_OWN_SCAN,"):
                m=SCAN.fullmatch(row)
                need(m is not None and not a["slot"] and int(m[1])==len(a["scan"])+1,"scan_order")
                acq,rel,failed,delta=map(vec,m.groups()[1:5])
                need(all(x<=2**64-1 for v in (acq,rel,failed) for x in v),"range")
                need(delta==tuple(x-y for x,y in zip(acq,rel)),"scan_balance")
                ok,gap,h,miss=map(int,m.groups()[5:])
                coverage=(acq[:4]==(1,1,1,1) and acq[4]>0
                    and all(acq[j]==acq[4] for j in (5,6,7,8,9))
                    and h+miss==acq[4] and acq[12]<=miss
                    and all(acq[j]<=acq[4] for j in (10,11,13,14)))
                need(gap==int(not coverage),"coverage_flag")
                a["scan"].append((acq,rel,failed,delta,ok,gap,h,miss))
            elif row.startswith("C545D_OWN_SLOT,"):
                m=SLOT.fullmatch(row)
                need(m is not None and len(a["scan"])==(18 if arm else 1) and int(m[1])==len(a["slot"])<15,"slot_order")
                j=int(m[1]); av,rv,fv,dv=([s[k][j] for s in a["scan"]] for k in range(4))
                expected=(sum(av),sum(rv),sum(fv),sum(dv),min(dv),max(dv),sum(x!=0 for x in dv))
                need(tuple(map(int,m.groups()[1:]))==expected,"slot_balance")
                a["slot"].append(expected)
            else:
                m=PASS.fullmatch(row)
                need(m is not None and int(m[1])==arm and len(a["slot"])==15,"audit_pass")
                ss=a["scan"]
                expected=(len(ss),sum(any(s[3]) for s in ss),sum(sum(s[2]) for s in ss),sum(s[4]==0 for s in ss),sum(s[5] for s in ss))
                need(tuple(map(int,m.groups()[1:]))==expected,"pass_balance")
                a["pass"]=expected
        elif row.startswith("C545D_CAP_SMOKE_AUDIT_PASS,"):
            need(arm is not None and arms[arm]["pass"] is not None and not arms[arm]["resource"] and row==f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={arm},samples=19,scope_rows=0,ownership_proven=0","resource")
            arms[arm]["resource"]=True
        elif row==FINAL:
            need(not done and set(arms)=={0,1} and all(a["resource"] for a in arms.values()),"completion")
            done=True
    need(done and all(a["pass"] is not None for a in arms.values()),"missing_completion")
    return arms

def summarize(raw):
    arms=audit(raw)
    for arm,a in arms.items():
        n,mis,failed,rawfail,gaps=a["pass"]
        yield f"C545D_OWN_INDEPENDENT_ARM,arm={arm},scans={n},mismatch_scans={mis},failed_outputs={failed},raw_failures={rawfail},coverage_gaps={gaps}"
        for j,s in enumerate(a["slot"]):
            yield f"C545D_OWN_INDEPENDENT_SLOT,arm={arm},slot={j},net={s[3]},min={s[4]},max={s[5]},nonzero_scans={s[6]}"
    yield "C545D_OWN_INDEPENDENT_PASS,arms=2,slots=15,global_destruction_proven=0"

def sample(anomaly=False):
    rows=[INV,DUAL]
    for arm in (0,1):
        rows += [f"C545D_CAP_SMOKE_BEGIN,mode=0,arm={arm}",f"C545D_CAP_SMOKE_EXIT,mode=0,arm={arm},code=0,elapsed_ms=1","C545D_256_CHILD_ENV,cache=1,checked=23,bad=0"]
        rows += list(report(fixture(arm,anomaly and arm==1),arm))
        rows += [f"C545D_CAP_SMOKE_AUDIT_PASS,mode=0,arm={arm},samples=19,scope_rows=0,ownership_proven=0"]
    rows.append(FINAL)
    return "\n".join("2026-01-01T00:00:00Z "+r for r in rows)

def selftest():
    raw=sample()
    need(len(list(summarize(raw)))==33,"positive")
    need(any("arm=1,slot=4,net=0,min=-1,max=1,nonzero_scans=2" in r for r in summarize(sample(True))),"anomaly")
    prefix="\n".join("job\tstep\t"+r for r in raw.splitlines())
    need(list(summarize(prefix))==list(summarize(raw)),"gh_prefix")
    for bad in (raw.replace(INV,"",1),raw.replace(DUAL,"",1),
                raw.replace("seq=1,","seq=2,",1),
                raw.replace("delta=0:0:","delta=1:0:",1),
                raw.replace("coverage_gap=0","coverage_gap=1",1),
                raw.replace("net=0,min=0","net=1,min=0",1),
                raw.replace("mismatch_scans=0","mismatch_scans=1",1),
                raw.replace(FINAL,"",1)):
        try: audit(bad)
        except ValueError: continue
        raise ValueError("negative accepted")
    print("C545D_OWN_INDEPENDENT_SELFTEST_PASS,positive=3,negative=8")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.input:
        need(a.input.stat().st_size<=8_000_000,"size")
        for row in summarize(a.input.read_text(encoding="utf-8-sig")): print(row)
    else: p.error("mode")
if __name__=="__main__": main()
