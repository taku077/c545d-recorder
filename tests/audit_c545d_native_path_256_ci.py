#!/usr/bin/env python3
"""Four-arm 256-cycle candidate trend; preserve evidence even on unequal workload."""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_16_cycle_ci import CLOCK, RESOURCE, WORKER, FREQ, PHASES
from audit_c545d_gio_256_commit_ci import HEAP, KEYS
N=256
from audit_c545d_uwp_heap_phase_ci import CACHE, BRIDGE, need

ROUTE=re.compile(r"C545D_ROUTE_SCAN,seen=(\d+),original=(\d+),success=(\d+),fallback=(\d+),match=(\d+),mismatch=(\d+),parse_ok=(\d+),parse_fail=(\d+),callbacks=(\d+),result=([01])")
GRAPH=re.compile(r"C545D_ROUTE_GRAPH,count=(\d+),sha256=([0-9a-f]{64})")
ENV=re.compile(r"C545D_ROUTE_ENV,route=([0-3]),cache=1,checked=24,bad=0")
DONE=re.compile(r"GIO_PROBE_DONE,cycles=256,notifications=(\d+),reg_changes=([01])")
IDENTITY=("C545D_CAP_CORE_PATH,match=1","C545D_GIO_RESOURCE_DLL_PATH,match=1")
ARMS=((0,0),(0,1),(1,0),(1,1))
PATTERNS=(ROUTE,GRAPH,ENV,DONE,CLOCK,RESOURCE,WORKER,FREQ,CACHE,BRIDGE,HEAP)
def evidence(raw):
    rows=[l for l in raw.splitlines() if l in IDENTITY or any(p.fullmatch(l) for p in PATTERNS)]
    need(0<len(rows)<=6000,"evidence_bound")
    return rows
def audit(raw,route,arm):
    need((route,arm) in ARMS,"arm")
    need(all(raw.splitlines().count(x)==1 for x in IDENTITY),"loaded_dll_identity")
    groups={p:[] for p in PATTERNS}
    for l in raw.splitlines():
        for p in PATTERNS:
            if m:=p.fullmatch(l):
                groups[p].append(m.groups())
                break
    need(groups[ENV]==[(str(route),)] and len(groups[GRAPH])==1 and int(groups[GRAPH][0][0])>0,"env_graph")
    rs=[tuple(map(int,x)) for x in groups[ROUTE]]
    ca=[tuple(map(int,x)) for x in groups[CACHE]]
    br=[tuple(map(int,x)) for x in groups[BRIDGE]]
    n=len(rs)
    need(0<n<=N+32 and len(ca)==len(br)==n,"scan_coverage")
    prev=(0,0)
    semantic=[]
    for i,(v,c,b) in enumerate(zip(rs,ca,br),1):
        seen,original,success,fallback,match,mismatch,ok,fail,callbacks,result=v
        need(0<seen<=512 and ok==seen and fail==0 and callbacks>0 and result==1,"manifest")
        target=((seen,0,0,0,0),(0,seen,0,0,0),(seen,seen,0,seen,0),(seen,0,seen,0,0))[route]
        need(v[1:6]==target,"route")
        need(b==(i,0,0,0,1) and c[0]>=prev[0] and c[1]>=prev[1] and c[0]+c[1]-sum(prev)==seen and 0<c[2]<=1024,"cache_bridge")
        prev=c[:2];semantic.append((seen,ok,fail,callbacks))
    ck=groups[CLOCK];rv=groups[RESOURCE]
    need(len(ck)==N+1 and len(rv)==N+3 and len(groups[FREQ])==1,"resource_clock")
    freq=int(groups[FREQ][0][0]);need(freq>0,"freq")
    clocks=[];samples=[]
    for i,(label,k,q,kern,user) in enumerate(ck):
        need(int(k)==i and label==("baseline" if not i else "cycle"),"clock_order")
        clocks.append(tuple(map(int,(q,kern,user))))
    for i,(label,k,notice,h,p) in enumerate(rv):
        need(int(k)==i and label==("baseline" if i==0 else "after_cleanup" if i==N+1 else "settled_cleanup" if i==N+2 else "cycle") and int(h)>0 and int(p)>0,"resource_order");samples.append(tuple(map(int,(notice,h,p))))
    need(all(b[0]>a[0] and b[1]>=a[1] and b[2]>=a[2] for a,b in zip(clocks,clocks[1:])),"clock_monotonic")
    need(all(b[0]>=a[0] for a,b in zip(samples,samples[1:])),"notifications")
    workers={}
    for phase,o,q in groups[WORKER]:
        if phase in ("parser_begin","parser_end","registry_callback"):continue
        need(phase in PHASES and int(o)>0 and int(q)>0,"worker_phase")
        w=workers.setdefault(int(o),{});need(phase not in w,"worker_duplicate");w[phase]=int(q)
    need(list(workers)==list(range(1,len(workers)+1)) and len(workers)==n,"worker_scan_count")
    spans=[]
    for w in workers.values():
        need(set(w)==set(PHASES),"worker_incomplete")
        t=[w[p] for p in PHASES];need(t==sorted(t),"worker_order");spans.append(t)
    q=[x[0] for x in clocks]
    counts=[sum(q[i-1]<t[1]<=q[i] for t in spans) for i in range(1,N+1)]
    before=sum(t[1]<=q[0] for t in spans);after=sum(t[1]>q[-1] for t in spans)
    cross=sum(t[0]<=x<t[-1] for t in spans for x in q)
    need(before==1 and sum(counts)+before+after==n,"scan_mapping")
    # Report deviations without turning mismatched workload into a comparison.
    expected=(n==N+2 and counts==[1]*N and after==1) if arm else (n==1 and not any(counts) and after==0)
    need(len(groups[DONE])==1 and int(groups[DONE][0][1])==arm and int(groups[DONE][0][0])==samples[-1][0],"done")
    heap={}
    for label,i,*values in groups[HEAP]:
        k=(label,int(i));v=tuple(map(int,values))
        need(k not in heap and 0<=v[0]<=v[1]<=v[2] and 0<=v[3]<=v[4]<=v[5] and v[6]>0 and v[7]==0,"heap_valid")
        heap[k]=v
    need(list(heap)==KEYS,"heap_coverage")
    def at(i):return heap[("baseline" if i==0 else "settled_cleanup" if i==N+2 else "cycle",i)]
    windows=[]
    for a,b in ((0,1),(1,16),(16,32),(32,64),(64,128),(128,192),(192,224),(224,256),(192,256),(0,256),(0,258)):
        windows.append((a,b,samples[b][2]-samples[a][2],at(b)[1]-at(a)[1],at(b)[0]-at(a)[0],samples[b][1]-samples[a][1]))
    return dict(route=route,arm=arm,windows=windows,baseline=samples[0][2],settled=samples[-1][2],scans=n,counts=counts,before=before,after=after,cross=cross,expected=expected,semantic=semantic,
        graph=groups[GRAPH][0],private=samples[-1][2]-samples[0][2],first=samples[1][2]-samples[0][2],
        active=samples[N][2]-samples[0][2],handles=samples[-1][1]-samples[0][1],
        cpu=sum(clocks[-1][1:])-sum(clocks[0][1:]),freq=freq,ticks=q[-1]-q[0])

def compare(rows):
    need([(x["route"],x["arm"]) for x in rows]==list(ARMS),"arm_order")
    for x in rows:
        fmt=lambda v:":".join(map(str,v))
        print(f'C545D_ROUTE_RESULT,route={x["route"]},arm={x["arm"]},scans={x["scans"]},counts={fmt(x["counts"])},before={x["before"]},after={x["after"]},cross={x["cross"]},expected={int(x["expected"])},private={x["private"]},first={x["first"]},active={x["active"]},handles={x["handles"]},cpu100ns={x["cpu"]},ticks={x["ticks"]},hz={x["freq"]}')
        for a,b,p,c,h,k in x["windows"]:
            print(f'C545D_ROUTE256_WINDOW,route={x["route"]},arm={x["arm"]},start={a},end={b},private_delta={p},default_committed_delta={c},default_allocated_delta={h},handles_delta={k}')
        print(f'C545D_ROUTE256_ABSOLUTE,route={x["route"]},arm={x["arm"]},baseline={x["baseline"]},settled={x["settled"]}')
    need(all(x["graph"]==rows[0]["graph"] for x in rows),"public_graph_parity")
    need(all(x["semantic"]==[rows[0]["semantic"][0]]*x["scans"] for x in rows),"manifest_callback_parity")
    need(all(x["expected"] for x in rows),"unexpected_scan_workload")
    need(rows[1]["counts"]==rows[3]["counts"],"unmatched_workload")
    for metric in ("private","first","active","handles","cpu"):
        orig=rows[1][metric]-rows[0][metric];native=rows[3][metric]-rows[2][metric]
        print(f"C545D_ROUTE_CONTRAST,metric={metric},original={orig},native={native},difference={native-orig}")
    print("C545D_ROUTE256_COMPARE_PASS,arms=4,cycles=256,public_graph=1,manifest_counts=1,heap_points=11,same_dll_pair=1,release_HOLD=1")

def fixture(route,arm):
    lines=[*IDENTITY,f"C545D_ROUTE_ENV,route={route},cache=1,checked=24,bad=0","C545D_GIO_16_FREQ,hz=1000"]
    for i in range(N+3):
        label="baseline" if i==0 else "after_cleanup" if i==N+1 else "settled_cleanup" if i==N+2 else "cycle"
        lines.append(f"GIO_PROBE,{label},{i},0,20,4096")
        if i<=N:lines.append(f"C545D_CI_ACTIVE_EPOCH,{label},{i},{1000+i*100},{i},{i}")
    for i in range(1,N+3 if arm else 2):
        v=((2,0,0,0,0),(0,2,0,0,0),(2,2,0,2,0),(2,0,2,0,0))[route]
        lines.extend([f"C545D_ROUTE_SCAN,seen=2,original={v[0]},success={v[1]},fallback={v[2]},match={v[3]},mismatch={v[4]},parse_ok=2,parse_fail=0,callbacks=3,result=1",
                      f"C545D_DISPLAY_CACHE,hits={(i-1)*2},misses=2,entries=2",f"C545D_WINRT_BRIDGE,scans={i},injections=0,evictions=0,errors=0,ready=1"])
        lines.extend(f"C545D_CI_APPINFO_QPC,phase={p},ordinal={i},qpc={800+i*100+j}" for j,p in enumerate(PHASES))
    for label,i in KEYS:
        lines.append(f"C545D_256_HEAP,{label},{i},100,200,400,50,100,200,2,0")
    lines.extend(["C545D_ROUTE_GRAPH,count=2,sha256="+"a"*64,f"GIO_PROBE_DONE,cycles=256,notifications=0,reg_changes={arm}"])
    return "\n".join(lines)
def selftest():
    rows=[audit(fixture(r,a),r,a) for r,a in ARMS]
    need(all(x["expected"] for x in rows),"fixtures")
    compare(rows)
    raw=fixture(1,1)
    need(audit("\n".join(evidence(raw)),1,1)==rows[3],"replay")
    for bad in (raw.replace("success=2","success=1",1),raw.replace("parse_ok=2","parse_ok=1",1),raw.replace("callbacks=3","callbacks=0",1),raw.replace("ready=1","ready=0",1),raw.replace("phase=worker_unlocked","phase=worker_begin",1),raw.replace("count=2,sha256=","count=0,sha256=",1)):
        try:audit(bad,1,1)
        except ValueError:continue
        raise ValueError("negative accepted")
    print("C545D_ROUTE256_FIXTURE_PASS,positive=5,negative=6")
def main():
    p=argparse.ArgumentParser();p.add_argument("--selftest",action="store_true");p.add_argument("--evidence",type=Path);p.add_argument("--root",type=Path);a=p.parse_args()
    if a.selftest:selftest()
    elif a.evidence:
        need(a.evidence.stat().st_size<=2_000_000,"size")
        for l in evidence(a.evidence.read_text(encoding="utf-8-sig")):print(l)
    elif a.root:
        data=[]
        for r,k in ARMS:
            path=a.root/f"out-{r}-{k}.txt";need(path.stat().st_size<=2_000_000,"size")
            data.append(audit(path.read_text(encoding="utf-8-sig"),r,k))
        compare(data)
    else:p.error("mode")
if __name__=="__main__":main()
