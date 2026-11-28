#!/usr/bin/env python3
"""Validate census inside each get_all call; publish numeric lifetime deltas.
Positive live growth is a measurement, not a failed audit or proven leak.
Counts reflect registry key objects and paired iterator/watch operations.
"""
import argparse
import re
from pathlib import Path

N=259
KINDS=("key","subkey_iter","value_iter","subkey_copy","value_copy","watch_block")
GRAPH=re.compile(r"C545D_REG_CENSUS,seq=(\d+),birth=(\d+(?::\d+){5}),final=(\d+(?::\d+){5})")
STAGE=re.compile(r"C545D_GIO_ENUM_SUBSTAGE,stage=(get_begin|get_end|free_begin|free_end|context_begin|context_end),index=(\d+),qpc=(\d+)")
STAGES=("get_begin","get_end","free_begin","free_end","context_begin","context_end")
POINTS=(0,1,16,32,64,128,192,224,256,257,258)

def need(ok,reason):
    if not ok: raise ValueError(reason)

def parse(raw):
    need(len(raw)<=1_000_000,"size")
    rows=[]
    stages=0
    last_qpc=0
    pending=None
    for line in raw.splitlines():
        if line.startswith("C545D_GIO_ENUM_SUBSTAGE,"):
            m=STAGE.fullmatch(line)
            need(m is not None,"stage_format")
            index,stamp=int(m[2]),int(m[3])
            need(index==stages//6 and m[1]==STAGES[stages%6] and stamp>=last_qpc and stamp>0,"stage_order")
            if m[1]=="get_begin":
                need(pending is None,"nested_get")
            if m[1]=="get_end":
                need(pending is not None,"missing_snapshot")
                rows.append(pending)
                pending=None
            stages+=1
            last_qpc=stamp
        elif line.startswith("C545D_REG_CENSUS,"):
            m=GRAPH.fullmatch(line)
            need(m is not None and stages%6==1 and pending is None,"snapshot_scope")
            need(int(m[1])==len(rows)+1,"snapshot_sequence")
            b,f=(tuple(map(int,m[i].split(":"))) for i in (2,3))
            need(all(0<=y<=x<=2147483647 for x,y in zip(b,f)),"counter_range")
            if rows:
                need(all(y>=x for x,y in zip(rows[-1][0]+rows[-1][1],b+f)),"counter_regression")
            pending=(b,f)
    need(stages==N*6 and len(rows)==N and pending is None,"coverage")
    need(all(rows[-1][0][i]>0 for i in (0,1,2,5)),"required_type_not_exercised")
    # Boxed copies are optional and zero is a valid measurement. Counts are
    # operation balances, not individual identity or handle/byte ownership.
    return rows

def report(rows):
    def live(row): return tuple(x-y for x,y in zip(*row))
    for i in POINTS:
        b,f=rows[i]
        yield f"C545D_REG_POINT,index={i},birth={':'.join(map(str,b))},final={':'.join(map(str,f))},live={':'.join(map(str,live(rows[i])))}"
    for a,b in ((0,1),(1,64),(64,128),(128,192),(192,256),(224,256),(1,256),(0,258)):
        delta=tuple(y-x for x,y in zip(live(rows[a]),live(rows[b])))
        yield f"C545D_REG_WINDOW,start={a},end={b},live_delta={':'.join(map(str,delta))}"
    lives=[live(row) for row in rows]
    for j,name in enumerate(KINDS):
        vals=[row[j] for row in lives]
        yield f"C545D_REG_EXTREMA,type={name},min={min(vals)},max={max(vals)},first={vals[0]},last={vals[-1]},birth_total={rows[-1][0][j]}"
    yield "C545D_REG_AUDIT_PASS,samples=259,types=6,stage_coverage=1,atomic_snapshot=0,leak_proven=0"

def fixture():
    rows=[]
    for i in range(N):
        for j,stage in enumerate(STAGES):
            rows.append(f"C545D_GIO_ENUM_SUBSTAGE,stage={stage},index={i},qpc={1+i*6+j}")
            if j==0:
                b=":".join([str(10*(i+1))]*5+[str(i*10)])
                f=":".join([str(10*i)]*5+[str(i*10)])
                rows.append(f"C545D_REG_CENSUS,seq={i+1},birth={b},final={f}")
    return "\n".join(rows)
def selftest():
    raw=fixture()
    rows=parse(raw)
    need(len(list(report(rows)))==26,"output_count")
    need("live_delta=0:0:0:0:0:0" in list(report(rows))[18],"stable")
    cases=(raw.replace("seq=2,","seq=1,",1),
           raw.replace("birth=10:10:10:10:10:0","birth=0:0:0:0:0:0",1).replace("final=0:0:0:0:0:0","final=1:0:0:0:0:0",1),
           raw.replace("stage=get_end,index=0","stage=free_end,index=0",1),
           raw.replace("seq=2,birth=20","seq=2,birth=9",1),
           "\n".join(raw.splitlines()[:-1]),
           raw.replace("seq=2,","seq=2,",1).replace("C545D_REG_CENSUS,seq=1,","C545D_BAD_CENSUS,seq=1,",1))
    for bad in cases:
        try: parse(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    # Deliberate rising live counts must survive audit as actual findings.
    grow=raw.replace("final=2580:2580:2580:2580:2580:2580","final=2570:2580:2580:2580:2580:2580")
    need("live_delta=10:0:0:0:0:0" in list(report(parse(grow)))[18],"growth_report")
    optional=raw
    # Build a fixture with zero boxed copies throughout, not a fake failure.
    lines=[]
    for line in optional.splitlines():
        m=GRAPH.fullmatch(line)
        if m:
            b,f=[list(map(int,m[i].split(":"))) for i in (2,3)]
            for j in (3,4): b[j]=f[j]=0
            line=f"C545D_REG_CENSUS,seq={m[1]},birth={':'.join(map(str,b))},final={':'.join(map(str,f))}"
        lines.append(line)
    need(len(list(report(parse("\n".join(lines)))))==26,"optional_copy")
    print("C545D_REG_AUDIT_SELFTEST_PASS,positive=3,negative=6")
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.input:
        need(a.input.stat().st_size<=1_000_000,"size")
        for row in report(parse(a.input.read_text(encoding="utf-8-sig"))): print(row)
    else: p.error("mode required")
if __name__=="__main__": main()
