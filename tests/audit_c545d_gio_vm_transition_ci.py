#!/usr/bin/env python3
"""CI-only bounded phase/VM census for already guarded reclaim workload.
Compare address-state endpoints, not individual allocation lifetimes.
"""
import argparse
import re
from pathlib import Path

INDICES=(0,1,64,192,256,258,259,260,261)
POINT=re.compile(r"C545D_VM_TRANS_POINT,index=(\d+),regions=(\d+),private=(\d+),reserve=(\d+),mapped=(\d+),image=(\d+)")
WINDOW=re.compile(r"C545D_VM_TRANS_WINDOW,start=(\d+),end=(\d+),add_same_reserve=(\d+),add_other=(\d+),drop_same_reserve=(\d+),drop_free=(\d+),drop_other=(\d+)")
HELPER=r'''
static CVSnapshot c545d_cv[3];
static unsigned c545d_cv_last, c545d_cv_prev;
static int c545d_cv_started;
static void c545d_cv_prepare(void)
{
    volatile unsigned char *p=(volatile unsigned char *)c545d_cv;
    size_t i;
    /* Fault all instrumentation storage before baseline/GIO work. */
    for(i=0;i<sizeof(c545d_cv);i++) p[i]=0;
}
static int c545d_cv_capture(unsigned index)
{
    unsigned slot;
    if(!c545d_cv_started) {
        if(index!=0 || !cv_snapshot(&c545d_cv[0])) return 0;
        c545d_cv_started=1; c545d_cv_prev=0;
        cv_print_point(0,&c545d_cv[0]); fflush(stdout);
        return 1;
    }
    if(index<=c545d_cv_last) return 0;
    slot=c545d_cv_prev==1?2:1;
    if(!cv_snapshot(&c545d_cv[slot])) return 0;
    cv_print_point(index,&c545d_cv[slot]);
    if(!cv_print_delta(c545d_cv_last,index,&c545d_cv[c545d_cv_prev],&c545d_cv[slot])) return 0;
    if(c545d_cv_last!=0 && !cv_print_delta(0,index,&c545d_cv[0],&c545d_cv[slot])) return 0;
    c545d_cv_last=index; c545d_cv_prev=slot; fflush(stdout);
    return 1;
}
'''
def need(ok,reason):
    if not ok: raise ValueError(reason)
def once(s,a,b):
    need(s.count(a)==1,"anchor")
    return s.replace(a,b,1)
def patch(s,header):
    need("c545d_cv_capture" not in s and "cv_snapshot" in header,"identity")
    a="static int c545d_reclaim_snapshot(int index)\n{"
    s=once(s,a,header+"\n"+HELPER+"\n"+a+"\n    if (!c545d_cv_capture((unsigned)index+258)) return 0;")
    a='    c545d_stage("main",0);'
    s=once(s,a,a+"\n    c545d_cv_prepare();")
    a='    c545d_stage("vm_end",0);'
    s=once(s,a,a+"\n    if (!c545d_cv_capture(0)) return 42;")
    a='            c545d_stage("vm_end",i);'
    s=once(s,a,a+"\n            if ((i==1 || i==64 || i==192 || i==256) && !c545d_cv_capture((unsigned)i)) return 43;")
    return s

def audit(raw):
    points={}; expected=[]; rows=[]
    for k,i in enumerate(INDICES):
        expected.append(("p",i))
        if k:
            expected.append(("w",INDICES[k-1],i))
            if k>1: expected.append(("w",0,i))
    for line in raw.splitlines():
        if line.startswith("C545D_VM_TRANS_POINT,"):
            m=POINT.fullmatch(line); need(m is not None,"point_format")
            i,n,private,reserve,mapped,image=map(int,m.groups())
            need(len(rows)<len(expected) and expected[len(rows)]==("p",i),"point_order")
            need(0<n<=8192,"region_cap")
            points[i]=private; rows.append(line)
        elif line.startswith("C545D_VM_TRANS_WINDOW,"):
            m=WINDOW.fullmatch(line); need(m is not None,"window_format")
            a,b,add_same,add_other,drop_reserve,drop_free,drop_other=map(int,m.groups())
            need(len(rows)<len(expected) and expected[len(rows)]==("w",a,b),"window_order")
            need(points[a]+add_same+add_other==points[b]+drop_reserve+drop_free+drop_other,"byte_balance")
            rows.append(line)
    need(len(rows)==len(expected)==24,"coverage")
    return rows+["C545D_VM_TRANS_AUDIT_PASS,points=9,windows=15,byte_balance=1,addresses_logged=0,allocation_identity_proven=0"]

def selftest():
    rows=[]
    for k,i in enumerate(INDICES):
        rows.append(f"C545D_VM_TRANS_POINT,index={i},regions=100,private={100+k},reserve=1000,mapped=100,image=100")
        if k:
            for a,n in [(INDICES[k-1],1)]+([(0,k)] if k>1 else []):
                rows.append(f"C545D_VM_TRANS_WINDOW,start={a},end={i},add_same_reserve={n},add_other=0,drop_same_reserve=0,drop_free=0,drop_other=0")
    raw="\n".join(rows)
    need(len(audit(raw))==25,"positive")
    for bad in (raw.replace("private=101","private=102",1),raw.replace("regions=100","regions=8193",1),raw.replace("start=0,end=1","start=1,end=1",1),"\n".join(rows[:-1])):
        try: audit(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_VM_TRANS_SELFTEST_PASS,positive=1,negative=4")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--patch",type=Path)
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.patch:
        need(a.patch.name=="c545d_gio_preinit_probe.c","disposable_only")
        raw=a.patch.read_bytes()
        nl="\r\n" if b"\r\n" in raw else "\n"
        header=Path(__file__).with_name("c545d_vm_transition_ci.h").read_text(encoding="utf-8")
        s=patch(raw.decode("utf-8").replace("\r\n","\n"),header)
        a.patch.write_bytes(s.replace("\n",nl).encode("utf-8"))
        print("C545D_VM_TRANS_PATCH_PASS,disposable_only=1,raw_addresses=0")
    elif a.input:
        need(a.input.stat().st_size<=1000000,"size")
        for row in audit(a.input.read_text(encoding="utf-8-sig")): print(row)
    else: p.error("mode required")
if __name__=="__main__": main()
