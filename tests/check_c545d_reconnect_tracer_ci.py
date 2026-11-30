"""Read-only live-object census for isolated repeated-reconnect CI.
No raw pointers, object descriptions or media printed in the summary.
Counts are observations, not a claim all remaining objects are leaked.
"""
import re
import sys
from collections import Counter
from pathlib import Path

MARK = re.compile(r"^C545D_TRACER_(BEGIN|END),generation=(\d+),phase=(before|settle_2s)$")
ROW = re.compile(r"\bobject-alive,\s+type-name=\(string\)([A-Za-z0-9_]+),")
TOTAL = re.compile(r"\blisted (\d+) alive objects\b")
EMPTY = "No objects alive currently"

def need(ok, reason):
    if not ok:
        raise ValueError(reason)

def analyze(log):
    snapshots = {}
    current = None
    counts = Counter()
    totals = []
    for line in log.splitlines():
        m = MARK.fullmatch(line.strip())
        if m:
            op,g,p=m.groups()
            key=(int(g),p)
            if op=="BEGIN":
                need(current is None and key not in snapshots, "duplicate/nested snapshot")
                current=key
                counts=Counter()
                totals=[]
            else:
                need(current==key, "snapshot end mismatch")
                need(len(totals)==1 and totals[0]==sum(counts.values()), "tracer reported count mismatch")
                snapshots[key]=counts
                current=None
            continue
        if current is None:
            continue
        m=ROW.search(line)
        if m:
            counts[m[1]]+=1
        elif "object-alive," in line:
            raise ValueError("unparsed object-alive row")
        m=TOTAL.search(line)
        if m:
            totals.append(int(m[1]))
        elif EMPTY in line:
            totals.append(0)
    need(current is None and set(snapshots)=={(g,p) for g in range(1,7) for p in ("before","settle_2s")}, "snapshot coverage")
    for (g,p),c in sorted(snapshots.items()):
        print(f"C545D_TRACER_CENSUS,generation={g},phase={p},total={sum(c.values())},types={len(c)}")
        for typ,n in sorted(c.items()):
            print(f"C545D_TRACER_TYPE,generation={g},phase={p},type={typ},count={n}")
    warm=[snapshots[g,"settle_2s"] for g in range(2,6)]
    for typ in sorted(set().union(*warm)):
        vals=[x[typ] for x in warm]
        print(f"C545D_TRACER_TREND,type={typ},g2={vals[0]},g3={vals[1]},g4={vals[2]},g5={vals[3]},delta={vals[-1]-vals[0]}")
    print("C545D_TRACER_RESULT,complete=1,snapshots=12,leak_free_qualified=0")

if __name__=="__main__":
    try:
        analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig",errors="strict"))
    except (ValueError,OSError,IndexError) as e:
        print("C545D_TRACER_ERROR,"+str(e))
        sys.exit(3)
