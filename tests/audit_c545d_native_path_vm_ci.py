#!/usr/bin/env python3
"""Matched path candidate VM census, without heap trimming or ownership claims."""
import argparse
from pathlib import Path
import audit_c545d_native_path_256_ci as base
from audit_c545d_gio_256_commit_ci import VM, HEAP, KEYS
N=base.N
WINDOWS=((0,1),(1,16),(16,32),(32,64),(64,128),(128,192),(192,224),
         (224,256),(64,256),(192,256),(0,256),(256,257),(257,258),(256,258),(0,258))
NAMES=("private","handles","default_alloc","default_commit","default_reserve",
       "other_alloc","other_commit","other_reserve","heap_count",
       "vm_private","vm_mapped","vm_image","vm_regions",
       "private_minus_vm_private","private_minus_heap_commit")
def need(ok,msg):
    if not ok:raise ValueError(msg)
def evidence(raw):
    rows=[l for l in raw.splitlines() if l in base.IDENTITY or any(p.fullmatch(l) for p in (*base.PATTERNS,VM))]
    need(0<len(rows)<=7000,"evidence_bound")
    return rows
def audit(raw,route,arm):
    out=base.audit(raw,route,arm)
    vm={};heap={};resources={}
    for l in raw.splitlines():
        for prefix,rx,table in (("GIO_VM,",VM,vm),("C545D_256_HEAP,",HEAP,heap),("GIO_PROBE,",base.RESOURCE,resources)):
            if not l.startswith(prefix):continue
            m=rx.fullmatch(l);need(m is not None,"numeric_format")
            label,k,*v=m.groups();key=(label,int(k))
            need(key not in table,"duplicate")
            table[key]=tuple(map(int,v))
    allkeys=[("baseline",0)]+[("cycle",i) for i in range(1,N+1)]+KEYS[-2:]
    need(list(vm)==list(resources)==allkeys and list(heap)==KEYS,"coverage")
    need(all(p>0 and m>=0 and im>0 and nr>0 and err==0 for p,m,im,nr,err in vm.values()),"vm_invalid")
    points={}
    for k in KEYS:
        _,handles,private=resources[k]
        a,c,r,oa,oc,orr,hc,_=heap[k]
        vp,mp,ip,nr,_=vm[k]
        points[k[1]]=(private,handles,a,c,r,oa,oc,orr,hc,vp,mp,ip,nr,private-vp,private-c-oc)
    def d(a,b):return tuple(y-x for x,y in zip(points[a],points[b]))
    out["vm_windows"]={f"{a}-{b}":d(a,b) for a,b in WINDOWS}
    out["vm_points"]=points
    return out
def fmt(x):return ":".join(map(str,x))
def compare(rows):
    # Preserve valid raw summaries even when comparison workload is rejected.
    for x in rows:
        for key,values in x["vm_windows"].items():
            print(f'C545D_ROUTE_VM_WINDOW,route={x["route"]},arm={x["arm"]},window={key},delta={fmt(values)}')
    base.compare(rows)
    for key in ("64-256","192-256","256-258","0-258"):
        orig=tuple(b-a for a,b in zip(rows[0]["vm_windows"][key],rows[1]["vm_windows"][key]))
        native=tuple(b-a for a,b in zip(rows[2]["vm_windows"][key],rows[3]["vm_windows"][key]))
        print(f"C545D_ROUTE_VM_CONTRAST,window={key},original={fmt(orig)},native={fmt(native)},difference={fmt(tuple(b-a for a,b in zip(orig,native)))}")
    print("C545D_ROUTE_VM_COMPARE_PASS,arms=4,cycles=256,vm_points=259,heap_points=11,atomic_snapshot=0,ownership_proven=0,release_HOLD=1")
def fixture(r,a):
    rows=base.fixture(r,a).splitlines()
    for i in range(N+3):
        label="baseline" if i==0 else "after_cleanup" if i==N+1 else "settled_cleanup" if i==N+2 else "cycle"
        rows.append(f"GIO_VM,{label},{i},{4096+4096*int(i>0 and a)},8192,12288,10,0")
    return "\n".join(rows)
def selftest():
    rows=[audit(fixture(r,a),r,a) for r,a in base.ARMS]
    need(rows[1]["vm_windows"]["0-258"][9]==4096 and rows[1]["vm_windows"]["0-258"][13]==-4096,"signed_delta")
    compare(rows)
    raw=fixture(1,1)
    need(audit("\n".join(evidence(raw)),1,1)==rows[3],"replay")
    for bad in (raw.replace("GIO_VM,baseline,0,4096,8192,12288,10,0","GIO_VM,baseline,0,4096,8192,12288,10,1",1),
                raw.replace("GIO_VM,cycle,1,","GIO_VM,cycle,2,",1),
                raw.rsplit("\n",1)[0],raw+"\n"+raw.splitlines()[-1],
                raw.replace("GIO_VM,baseline,0,4096","GIO_VM,baseline,0,0",1),
                raw.replace("GIO_VM,cycle,1,8192","GIO_VM,cycle,1,-8192",1)):
        need(bad!=raw,"mutation")
        try:audit(bad,1,1)
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_ROUTE_VM_FIXTURE_PASS,positive=5,negative=6")
def main():
    p=argparse.ArgumentParser();p.add_argument("--selftest",action="store_true");p.add_argument("--evidence",type=Path);p.add_argument("--root",type=Path);a=p.parse_args()
    if a.selftest:selftest()
    elif a.evidence:
        need(a.evidence.stat().st_size<=2_000_000,"size")
        for l in evidence(a.evidence.read_text(encoding="utf-8-sig")):print(l)
    elif a.root:
        rows=[]
        for r,k in base.ARMS:
            f=a.root/f"out-{r}-{k}.txt";need(f.stat().st_size<=2_000_000,"size")
            rows.append(audit(f.read_text(encoding="utf-8-sig"),r,k))
        print("C545D_ROUTE_VM_FIELDS,"+",".join(NAMES))
        compare(rows)
    else:p.error("mode")
if __name__=="__main__":main()
