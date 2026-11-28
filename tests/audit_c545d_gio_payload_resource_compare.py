#!/usr/bin/env python3
"""Independent audit of published payload and resource summaries.
Edge-weighted logical bytes are not allocator bytes; do not subtract them
from HeapSummary or label stable contents as absence of a leak.
"""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_256_block_trend import (
    STAMP, BEGIN, PASS, FINAL, need, parse as resource_parse,
    fixture as resource_fixture, report as resource_report,
)
from audit_c545d_gio_graph_payload_ci import (
    POINTS, WINDOWS, N, fixture, parse, report,
)
VEC=r"(\d+(?::\d+){6})"
SIGNED=r"(-?\d+(?::-?\d+){6})"
P=re.compile(r"C545D_PAYLOAD_POINT,root=(\d+),index=(\d+),values="+VEC)
W=re.compile(r"C545D_PAYLOAD_WINDOW,root=(\d+),start=(\d+),end=(\d+),delta="+SIGNED)
E=re.compile(r"C545D_PAYLOAD_EXTREMA,root=(\d+),min="+VEC+r",max="+VEC+r",changed_samples=(\d+)")
MARK="C545D_PAYLOAD_AUDIT_PASS,samples=259,roots=6,metrics=7,edge_weighted=1,allocation_identity_proven=0"
def vec(x): return tuple(map(int,x.split(":")))
def sub(a,b): return tuple(x-y for x,y in zip(a,b))
def fmt(x): return ":".join(map(str,x))
def audit(raw):
    resources=resource_parse(raw,"PAYLOAD")
    data={}; arm=None
    for line in raw.splitlines():
        stamp=STAMP.match(line)
        if not stamp: continue
        row=line[stamp.end():]
        m=BEGIN.fullmatch(row)
        if m: arm=m[3]; data[arm]=[]
        elif PASS.fullmatch(row): arm=None
        elif row.startswith(("C545D_PAYLOAD_POINT,","C545D_PAYLOAD_WINDOW,","C545D_PAYLOAD_EXTREMA,","C545D_PAYLOAD_AUDIT_PASS,")):
            need(arm in data,"scope"); data[arm].append(row)
    need(set(data)=={"nochange","registry"},"arms")
    out={}
    for arm,rows in data.items():
        need(len(rows)==121 and rows[-1]==MARK,"coverage")
        points={}; extrema={}
        for root in range(6):
            p={}; block=rows[root*20:(root+1)*20]
            for line,i in zip(block[:11],POINTS):
                m=P.fullmatch(line)
                need(m is not None and (int(m[1]),int(m[2]))==(root,i),"point_order")
                p[i]=vec(m[3])
            for line,(a,b) in zip(block[11:19],WINDOWS):
                m=W.fullmatch(line)
                need(m is not None and tuple(map(int,m.groups()[:3]))==(root,a,b),"window_order")
                need(vec(m[4])==sub(p[b],p[a]),"window_balance")
            m=E.fullmatch(block[19])
            need(m is not None and int(m[1])==root,"extrema_order")
            lo,hi,changed=vec(m[2]),vec(m[3]),int(m[4])
            need(all(0<=x<=y<=2**64-1 for x,y in zip(lo,hi)),"extrema_range")
            need(all(all(x<=v<=y for x,v,y in zip(lo,row,hi)) for row in p.values()),"point_bounds")
            known=sum(x!=p[0] for x in p.values())
            need(known<=changed<=known+N-len(POINTS) and changed<N,"change_count")
            need((lo==hi)==(changed==0),"stable_consistency")
            points[root]=p; extrema[root]=(lo,hi,changed)
        out[arm]=(points,extrema)
    return resources,out
def summarize(raw):
    res,out=audit(raw)
    yield from resource_report(res,"PAYLOAD")
    for root in range(6):
        ctl,ce=out["nochange"]; reg,re=out["registry"]
        yield f"C545D_PAYLOAD_STABILITY,root={root},registry_changed={re[root][2]},control_changed={ce[root][2]},registry_span={fmt(sub(re[root][1],re[root][0]))},control_span={fmt(sub(ce[root][1],ce[root][0]))}"
        for a,b in ((1,256),(192,256),(0,258)):
            r=sub(reg[root][b],reg[root][a]); c=sub(ctl[root][b],ctl[root][a])
            yield f"C545D_PAYLOAD_CONTRAST,root={root},start={a},end={b},registry={fmt(r)},control={fmt(c)},adjusted={fmt(sub(r,c))}"
    for a,b in ((1,256),(192,256),(0,258)):
        def delta(arm):
            p={v[0]:v for v in res[("event-cache",arm)][1]}
            def metrics(v): return (v[1],v[2],v[3]+v[6],v[4]+v[7])
            return sub(metrics(p[b]),metrics(p[a]))
        r,c=delta("registry"),delta("nochange")
        yield f"C545D_PAYLOAD_RESOURCE_CONTRAST,start={a},end={b},metric_order=private:handles:allocated:committed,registry={fmt(r)},control={fmt(c)},adjusted={fmt(sub(r,c))}"
    yield "C545D_PAYLOAD_RESOURCE_AUDIT_PASS,arms=2,roots=6,metrics=7,ownership_proven=0"
def sample(growth=False):
    stamp="2026-01-01T00:00:00Z "
    payload=fixture()
    if growth:
        payload=payload.replace("seq=259,root=5,roots=1,root_key_bytes=2,nested_entries=0,nested_key_bytes=0,verbs=0,string_bytes=10","seq=259,root=5,roots=1,root_key_bytes=2,nested_entries=0,nested_key_bytes=0,verbs=0,string_bytes=15",1)
    summary=list(report(parse(payload)))
    rows=[]; keep=False; arm=None
    for line in resource_fixture().splitlines():
        row=line[len(stamp):]
        m=BEGIN.fullmatch(row)
        if m: keep=m[2]=="event-cache"; arm=m[3]
        if row==FINAL["256"]: rows.append(stamp+FINAL["PAYLOAD"])
        elif keep:
            if m: row=row.replace("C545D_256_BEGIN","C545D_PAYLOAD_BEGIN")
            if PASS.fullmatch(row):
                data=summary if arm=="registry" else list(report(parse(fixture())))
                rows.extend(stamp+x for x in data)
                row=row.replace("C545D_256_ARM_PASS","C545D_PAYLOAD_ARM_PASS")
            rows.append(stamp+row)
    return "\n".join(rows)
def selftest():
    raw=sample()
    need(len(list(summarize(raw)))==38,"positive")
    need(any("root=5,registry_changed=1,control_changed=0" in x for x in summarize(sample(True))),"growth")
    for bad in (raw.replace(MARK,"",1),
                raw.replace("root=0,index=1,","root=0,index=0,",1),
                raw.replace("delta=0:0:0:0:0:0:0","delta=1:0:0:0:0:0:0",1),
                raw.replace("changed_samples=0","changed_samples=1",1),
                raw.replace("min=1:2:0:0:0:10:0","min=2:2:0:0:0:10:0",1),
                raw.replace(FINAL["PAYLOAD"],"")):
        try: audit(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_PAYLOAD_RESOURCE_SELFTEST_PASS,positive=2,negative=6")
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
