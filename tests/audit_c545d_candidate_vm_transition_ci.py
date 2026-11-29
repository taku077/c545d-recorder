#!/usr/bin/env python3
"""Candidate-only endpoint VM transitions: no trim, no raw addresses, no owner claim."""
import argparse
from pathlib import Path
import audit_c545d_native_path_vm_ci as base
from audit_c545d_gio_vm_transition_ci import HELPER, POINT, WINDOW
INDICES=(0,1,64,128,192,224,256,257,258)
ARMS=((1,0),(1,1))
def need(x,m):
    if not x:raise ValueError(m)
def once(s,a,b):
    need(s.count(a)==1,"source_anchor:"+a)
    return s.replace(a,b,1)
def patch(s,header):
    need("c545d_cv_capture" not in s and "cv_snapshot" in header,"identity")
    a="int main(int argc, char **argv)\n{"
    s=once(s,a,header+"\n"+HELPER+"\n"+a)
    a='    c545d_stage("main",0);'
    s=once(s,a,a+"\n    c545d_cv_prepare();")
    for index,code in (("0","    if (!c545d_cv_capture(0)) return 42;"),
        ("i","            if ((i==1 || i==64 || i==128 || i==192 || i==224 || i==256) && !c545d_cv_capture((unsigned)i)) return 43;"),
        ("cycle_count+1","    if (!c545d_cv_capture((unsigned)cycle_count+1)) return 44;"),
        ("cycle_count+2","    if (!c545d_cv_capture((unsigned)cycle_count+2)) return 45;")):
        # Existing stages use spaces for cleanup expression.
        expr=index.replace("cycle_count+","cycle_count + ")
        a=f'c545d_stage("vm_end",{expr});'
        s=once(s,a,a+"\n"+code)
    return s
def evidence(raw):
    rows=[l for l in raw.splitlines() if l in base.base.IDENTITY or any(p.fullmatch(l) for p in (*base.base.PATTERNS,base.VM,POINT,WINDOW))]
    need(0<len(rows)<=7000,"evidence_bound")
    return rows
def audit(raw,arm):
    result=base.audit(raw,1,arm)
    expected=[]
    for k,i in enumerate(INDICES):
        expected.append(("p",i))
        if k:
            expected.append(("w",INDICES[k-1],i))
            if k>1:expected.append(("w",0,i))
    got=[];points={};windows={}
    for l in raw.splitlines():
        if l.startswith("C545D_VM_TRANS_POINT,"):
            m=POINT.fullmatch(l);need(m is not None,"point_format")
            i,n,p,r,mp,im=map(int,m.groups())
            need(0<n<=8192 and p>0 and i not in points,"point")
            points[i]=(p,r,mp,im);got.append(("p",i))
        elif l.startswith("C545D_VM_TRANS_WINDOW,"):
            m=WINDOW.fullmatch(l);need(m is not None,"window_format")
            a,b,*v=map(int,m.groups())
            need(a in points and b in points and (a,b) not in windows,"window")
            need(points[a][0]+sum(v[:2])==points[b][0]+sum(v[2:]),"byte_balance")
            windows[a,b]=tuple(v);got.append(("w",a,b))
    need(got==expected,"transition_coverage")
    # Snapshots are sequential: preserve differences rather than assert equality.
    gaps={i:points[i][0]-result["vm_points"][i][9] for i in INDICES}
    result.update(transition_points=points,transitions=windows,gaps=gaps)
    return result
def fmt(v):return ":".join(map(str,v))
def compare(rows):
    need([(x["route"],x["arm"]) for x in rows]==list(ARMS),"arms")
    for x in rows:
        for (a,b),v in x["transitions"].items():
            print(f'C545D_CANDIDATE_TRANS,arm={x["arm"]},start={a},end={b},values={fmt(v)},net={sum(v[:2])-sum(v[2:])}')
        for i,g in x["gaps"].items():
            print(f'C545D_CANDIDATE_TRANS_GAP,arm={x["arm"]},index={i},snapshot_minus_vm={g}')
    need(all(x["expected"] for x in rows),"workload")
    need(rows[0]["graph"]==rows[1]["graph"] and rows[1]["semantic"]==rows[0]["semantic"]*rows[1]["scans"],"semantic")
    for key in rows[0]["transitions"]:
        v=tuple(b-a for a,b in zip(rows[0]["transitions"][key],rows[1]["transitions"][key]))
        print(f"C545D_CANDIDATE_TRANS_CONTRAST,start={key[0]},end={key[1]},values={fmt(v)},net={sum(v[:2])-sum(v[2:])}")
    print("C545D_CANDIDATE_TRANS_PASS,arms=2,points=9,windows=15,byte_balance=1,addresses_logged=0,atomic_snapshot=0,ownership_proven=0,release_HOLD=1")
def fixture(arm):
    rows=base.fixture(1,arm).splitlines()
    for k,i in enumerate(INDICES):
        p=4096+k*4096*arm
        rows.append(f"C545D_VM_TRANS_POINT,index={i},regions=10,private={p},reserve=65536,mapped=8192,image=12288")
        if k:
            for a,n in [(INDICES[k-1],1)]+([(0,k)] if k>1 else []):
                rows.append(f"C545D_VM_TRANS_WINDOW,start={a},end={i},add_same_reserve={n*4096*arm},add_other=0,drop_same_reserve=0,drop_free=0,drop_other=0")
    return "\n".join(rows)
def selftest():
    rows=[audit(fixture(a),a) for a in (0,1)]
    compare(rows)
    raw=fixture(1)
    need(audit("\n".join(evidence(raw)),1)==rows[1],"replay")
    for bad in (raw.replace("regions=10,private=","regions=8193,private=",1),
                raw.replace("add_same_reserve=4096","add_same_reserve=0",1),
                raw.replace("start=0,end=1","start=1,end=1",1),
                raw.rsplit("\n",1)[0],raw+"\n"+raw.splitlines()[-1]):
        need(bad!=raw,"mutation")
        try:audit(bad,1)
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_CANDIDATE_TRANS_FIXTURE_PASS,positive=3,negative=5")
def main():
    p=argparse.ArgumentParser();p.add_argument("--selftest",action="store_true");p.add_argument("--patch",type=Path);p.add_argument("--evidence",type=Path);p.add_argument("--root",type=Path);a=p.parse_args()
    if a.selftest:selftest()
    elif a.patch:
        need(a.patch.name=="c545d_gio_preinit_probe.c","disposable")
        raw=a.patch.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
        s=raw.decode("utf-8").replace("\r\n","\n");header=Path(__file__).with_name("c545d_vm_transition_ci.h").read_text(encoding="utf-8")
        out=patch(s,header)
        try:patch(out,header)
        except ValueError:pass
        else:raise ValueError("duplicate accepted")
        a.patch.write_bytes(out.replace("\n",nl).encode("utf-8"))
        print("C545D_CANDIDATE_TRANS_SOURCE_PASS,points=9,trim=0,addresses_logged=0")
    elif a.evidence:
        need(a.evidence.stat().st_size<=2_000_000,"size")
        for l in evidence(a.evidence.read_text(encoding="utf-8-sig")):print(l)
    elif a.root:
        rows=[]
        for r,k in ARMS:
            f=a.root/f"out-{r}-{k}.txt";need(f.stat().st_size<=2_000_000,"size")
            rows.append(audit(f.read_text(encoding="utf-8-sig"),k))
        compare(rows)
    else:p.error("mode")
if __name__=="__main__":main()
