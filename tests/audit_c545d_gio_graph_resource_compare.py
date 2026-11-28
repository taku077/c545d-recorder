#!/usr/bin/env python3
"""Offline comparison of qualified numeric graph + resource checkpoints.
Live object count is not a byte estimate or evidence of individual survival.
Snapshots precede current wrapper construction; resource samples follow free.
"""
import argparse
import re
from pathlib import Path
from audit_c545d_gio_256_block_trend import (
    STAMP, BEGIN, PASS, CHECKPOINTS, FINAL, parse as resource_parse,
    fixture as resource_fixture, report as resource_report, need,
)
from audit_c545d_gio_graph_lifetime_ci import POINTS, KINDS, fixture, parse, report

VEC = r"(\d+(?::\d+){5})"
SIGNED = r"(-?\d+(?::-?\d+){5})"
POINT = re.compile(r"C545D_GRAPH_POINT,index=(\d+),birth="+VEC+r",final="+VEC+r",live="+VEC)
WINDOW = re.compile(r"C545D_GRAPH_WINDOW,start=(\d+),end=(\d+),live_delta="+SIGNED)
AUDIT = "C545D_GRAPH_AUDIT_PASS,samples=259,types=6,stage_coverage=1,atomic_snapshot=0,leak_proven=0"
WINDOWS = ((0,1),(1,64),(64,128),(128,192),(192,256),(224,256),(1,256),(0,258))

def vec(s): return tuple(map(int,s.split(":")))
def sub(a,b): return tuple(x-y for x,y in zip(a,b))
def fmt(v): return ":".join(map(str,v))

def audit(raw):
    resources=resource_parse(raw,"GRAPH")
    graph={}
    current=None
    for line in raw.splitlines():
        stamp=STAMP.match(line)
        if not stamp: continue
        row=line[stamp.end():]
        m=BEGIN.fullmatch(row)
        if m:
            current=m[3]
            graph[current]=({}, {}, 0)
        elif PASS.fullmatch(row):
            current=None
        elif row.startswith(("C545D_GRAPH_POINT,","C545D_GRAPH_WINDOW,","C545D_GRAPH_AUDIT_PASS,")):
            need(current in graph,"graph_scope")
            points,windows,ok=graph[current]
            if row.startswith("C545D_GRAPH_POINT,"):
                m=POINT.fullmatch(row)
                need(m is not None and not ok,"point_format")
                i=int(m[1]); b,f,l=map(vec,m.groups()[1:])
                need(i not in points and sub(b,f)==l and all(0<=y<=x<=2147483647 for x,y in zip(b,f)),"point_balance")
                points[i]=(b,f,l)
            elif row.startswith("C545D_GRAPH_WINDOW,"):
                m=WINDOW.fullmatch(row)
                need(m is not None and not ok,"window_format")
                key=(int(m[1]),int(m[2]))
                need(key not in windows,"window_duplicate")
                windows[key]=vec(m[3])
            else:
                need(row==AUDIT and not ok,"graph_audit_marker")
                graph[current]=(points,windows,1)
    need(set(graph)=={"nochange","registry"},"arms")
    for points,windows,ok in graph.values():
        need(ok==1 and list(points)==list(POINTS) and list(windows)==list(WINDOWS),"graph_coverage")
        for a,b in zip(POINTS,POINTS[1:]):
            need(all(y>=x for x,y in zip(points[a][0]+points[a][1],points[b][0]+points[b][1])),"graph_monotonic")
        for a,b in WINDOWS:
            need(windows[(a,b)]==sub(points[b][2],points[a][2]),"window_balance")
    return resources,graph

def summarize(raw):
    res,graph=audit(raw)
    yield from resource_report(res,"GRAPH")
    for name in KINDS:
        j=KINDS.index(name)
        ctl=graph["nochange"][0]; reg=graph["registry"][0]
        for a,b in ((1,256),(192,256),(224,256),(0,258)):
            c=ctl[b][2][j]-ctl[a][2][j]
            d=reg[b][2][j]-reg[a][2][j]
            yield f"C545D_GRAPH_CONTRAST,type={name},start={a},end={b},registry_delta={d},control_delta={c},adjusted_delta={d-c},registry_live_end={reg[b][2][j]},control_live_end={ctl[b][2][j]}"
    for a,b in ((1,256),(192,256),(224,256),(0,258)):
        def delta(arm):
            p={v[0]:v for v in res[("event-cache",arm)][1]}
            def metrics(v): return (v[1],v[2],v[3]+v[6],v[4]+v[7])
            return sub(metrics(p[b]),metrics(p[a]))
        reg,ctl=delta("registry"),delta("nochange")
        yield f"C545D_GRAPH_RESOURCE_CONTRAST,start={a},end={b},metric_order=private:handles:allocated:committed,registry={fmt(reg)},control={fmt(ctl)},adjusted={fmt(sub(reg,ctl))},atomic_snapshot=0"
    yield "C545D_GRAPH_RESOURCE_AUDIT_PASS,arms=2,points=11,types=6,ownership_proven=0"

def sample():
    # Reuse known resource fixture and genuine raw graph parser/report fixture.
    out=[]; keep=False; stamp="2026-01-01T00:00:00Z "
    for line in resource_fixture().splitlines():
        row=line[len(stamp):]
        m=BEGIN.fullmatch(row)
        if m: keep=m[2]=="event-cache"
        if row==FINAL["256"]:
            out.append(stamp+FINAL["GRAPH"])
        elif keep:
            if m: row=row.replace("C545D_256_BEGIN","C545D_GRAPH_BEGIN")
            if PASS.fullmatch(row):
                out.extend(stamp+x for x in report(parse(fixture())))
                row=row.replace("C545D_256_ARM_PASS","C545D_GRAPH_ARM_PASS")
            out.append(stamp+row)
    return "\n".join(out)

def selftest():
    raw=sample()
    rows=list(summarize(raw))
    need(len(rows)==39 and rows[-1].startswith("C545D_GRAPH_RESOURCE_AUDIT_PASS"),"positive")
    for bad in (raw.replace("C545D_GRAPH_POINT,index=256","C545D_GRAPH_POINT,index=224",1),
                raw.replace("live=10:10:10:10:10:0","live=11:10:10:10:10:0",1),
                raw.replace("live_delta=0:0:0:0:0:0","live_delta=1:0:0:0:0:0",1),
                raw.replace(AUDIT,"",1),
                raw.replace(FINAL["GRAPH"],"")):
        try: audit(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_GRAPH_RESOURCE_SELFTEST_PASS,positive=1,negative=5")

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
