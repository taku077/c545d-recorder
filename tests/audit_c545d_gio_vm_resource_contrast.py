#!/usr/bin/env python3
"""Offline audit of completed VM-transition job's numeric summaries.
PrivateUsage minus MEM_PRIVATE is an arithmetic gap, not a COW byte count.
Endpoint state transitions are not allocation identities or churn counts.
"""
import argparse
from pathlib import Path
from audit_c545d_gio_256_block_trend import (
    STAMP, BEGIN, PASS, FINAL, parse as resource_parse, fixture as resource_fixture, need,
)
from audit_c545d_gio_vm_transition_ci import (
    INDICES, POINT, WINDOW, audit as vm_audit,
)
from audit_c545d_gio_heap_reclaim_ci import (
    POINT as RECLAIM, API, audit as reclaim_audit,
)
VM_MARK="C545D_VM_TRANS_AUDIT_PASS,points=9,windows=15,byte_balance=1,addresses_logged=0,allocation_identity_proven=0"
R_MARK="C545D_RECLAIM_AUDIT_PASS,points=4,api_calls=1,atomic_snapshot=0,ownership_proven=0,production_trim=0"
PREFIXES=("C545D_VM_TRANS_POINT,","C545D_VM_TRANS_WINDOW,","C545D_RECLAIM_POINT,","C545D_RECLAIM_API,","C545D_RECLAIM_WINDOW,")
def audit(raw):
    resources=resource_parse(raw,"VM_TRANS")
    data={}
    arm=None
    for line in raw.splitlines():
        m=STAMP.match(line)
        if not m: continue
        row=line[m.end():]
        begin=BEGIN.fullmatch(row)
        if begin:
            arm=begin[3]; data[arm]=[]
        elif PASS.fullmatch(row):
            arm=None
        elif row.startswith(PREFIXES) or row in (VM_MARK,R_MARK):
            need(arm in data,"scope")
            data[arm].append(row)
    need(set(data)=={"nochange","registry"},"arms")
    out={}
    for arm,rows in data.items():
        vm=[x for x in rows if x.startswith(PREFIXES[:2])]
        need(rows.count(VM_MARK)==1 and rows.count(R_MARK)==1,"markers")
        need(vm_audit("\n".join(vm))==vm+[VM_MARK],"vm_balance")
        reclaim=[x for x in rows if x.startswith(PREFIXES[2:])]
        rp=[x for x in reclaim if x.startswith(PREFIXES[2])]
        need(len(rp)==4,"reclaim_coverage")
        # Native published summary has API after all four points.
        reconstructed=rp[:2]+[API]+rp[2:]
        need(list(reclaim_audit("\n".join(reconstructed)))==reclaim+[R_MARK],"reclaim_balance")
        points={int(m[1]):tuple(map(int,m.groups()[1:])) for x in vm if (m:=POINT.fullmatch(x))}
        windows={(int(m[1]),int(m[2])):tuple(map(int,m.groups()[2:])) for x in vm if (m:=WINDOW.fullmatch(x))}
        ordinary={v[0]:v for v in resources[("event-cache",arm)][1]}
        rr={258+int(m[1]):tuple(map(int,m.groups()[1:])) for x in rp if (m:=RECLAIM.fullmatch(x))}
        private={i:(ordinary[i][1] if i<258 else rr[i][0]) for i in INDICES}
        out[arm]=(points,windows,private,ordinary,rr)
    return out

def summarize(raw):
    out=audit(raw)
    for a,b in ((0,1),(1,64),(64,192),(192,256),(256,258),(258,259),(259,260),(260,261),(0,261)):
        results={}
        for arm,(p,w,pr,ordinary,rr) in out.items():
            private=pr[b]-pr[a]
            vm=p[b][1]-p[a][1]
            v=w[a,b]
            allocated=lambda i: ordinary[i][3]+ordinary[i][6] if i<258 else rr[i][1]
            results[arm]=(private,vm,private-vm,allocated(b)-allocated(a),*v)
        reg,ctl=results["registry"],results["nochange"]
        fmt=lambda v:":".join(map(str,v))
        yield f"C545D_VM_RESOURCE_CONTRAST,start={a},end={b},metric_order=private:mem_private:gap:allocated:add_same:add_other:drop_reserve:drop_free:drop_other,registry={fmt(reg)},control={fmt(ctl)},adjusted={fmt(tuple(x-y for x,y in zip(reg,ctl)))},atomic_snapshot=0"
    yield "C545D_VM_RESOURCE_AUDIT_PASS,arms=2,windows=9,ownership_proven=0"

def sample():
    stamp="2026-01-01T00:00:00Z "
    v=[]
    for k,i in enumerate(INDICES):
        v.append(f"C545D_VM_TRANS_POINT,index={i},regions=100,private={1000+k},reserve=1000,mapped=100,image=100")
        if k:
            for a,n in [(INDICES[k-1],1)]+([(0,k)] if k>1 else []):
                v.append(f"C545D_VM_TRANS_WINDOW,start={a},end={i},add_same_reserve={n},add_other=0,drop_same_reserve=0,drop_free=0,drop_other=0")
    rp=[f"C545D_RECLAIM_POINT,index={i},private={10258+i},allocated=110,committed=500,reserved=1030,heaps=2,handles=1,heap_mode=2" for i in range(4)]
    summary=list(reclaim_audit("\n".join(rp[:2]+[API]+rp[2:])))+v+[VM_MARK]
    rows=[];keep=False
    for line in resource_fixture().splitlines():
        row=line[len(stamp):]
        m=BEGIN.fullmatch(row)
        if m: keep=m[2]=="event-cache"
        if row==FINAL["256"]: rows.append(stamp+FINAL["VM_TRANS"])
        elif keep:
            if m: row=row.replace("C545D_256_BEGIN","C545D_VM_TRANS_BEGIN")
            if PASS.fullmatch(row):
                rows.extend(stamp+x for x in summary)
                row=row.replace("C545D_256_ARM_PASS","C545D_VM_TRANS_ARM_PASS")
            rows.append(stamp+row)
    return "\n".join(rows)
def selftest():
    raw=sample()
    need(len(list(summarize(raw)))==10,"positive")
    for bad in (raw.replace(VM_MARK,"",1),raw.replace(R_MARK,"",1),
                raw.replace("add_same_reserve=1,","add_same_reserve=2,",1),
                raw.replace("private_delta=1,","private_delta=2,",1),
                raw.replace(FINAL["VM_TRANS"],"")):
        try: audit(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_VM_RESOURCE_SELFTEST_PASS,positive=1,negative=5")
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.input:
        need(a.input.stat().st_size<=8_000_000,"size")
        for row in summarize(a.input.read_text(encoding="utf-8-sig")): print(row)
    else: p.error("mode required")
if __name__=="__main__": main()
