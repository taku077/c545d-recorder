"""Finite CI heap observation; no leak-free claim or inferred allocation ownership."""
import sys
from pathlib import Path

def need(ok, reason):
    if not ok:
        raise ValueError(reason)

def rows(log, prefix, extra=()):
    out={}
    for line in log.splitlines():
        if not line.startswith(prefix+","):
            continue
        parts=[x.split("=",1) for x in line.split(",")[1:]]
        d=dict(parts)
        need(len(d)==len(parts),"duplicate field")
        key=(int(d.pop("generation")),d.pop("phase"))+tuple(int(d.pop(k)) for k in extra)
        need(key not in out,"duplicate row")
        out[key]={k:int(v) for k,v in d.items()}
        need(all(v>=0 for v in out[key].values()),"negative count")
    return out

def analyze(log):
    h=rows(log,"C545D_HEAP_SNAPSHOT")
    b=rows(log,"C545D_HEAP_BIN",("bin",))
    keys={(g,p) for g in range(1,7) for p in ("before","settle_2s")}
    need(set(h)==keys and set(b)=={k+(i,) for k in keys for i in range(6)},"coverage")
    for k,x in h.items():
        need(x["stable"]==1 and x["errors"]==x["vm_errors"]==0 and x["heaps"]>0 and x["entries"]>0,"incomplete walk")
        need(x["unknown_regions"]<=x["regions"],"region coverage")
        need(sum(b[k+(i,)]["blocks"] for i in range(6))==x["busy_blocks"],"block totals")
        need(sum(b[k+(i,)]["bytes"] for i in range(6))==x["busy_bytes"],"byte totals")
    for metric in ("busy_bytes","busy_blocks","busy_overhead","free_bytes","reported_region_commit","private_commit","private_reserve","mapped_commit","image_commit","unknown_regions"):
        v=[h[g,"settle_2s"][metric] for g in range(2,6)]
        print(f"C545D_HEAP_TREND,metric={metric},g2={v[0]},g3={v[1]},g4={v[2]},g5={v[3]},delta={v[-1]-v[0]}")
    for i in range(6):
        v=[b[g,"settle_2s",i]["bytes"] for g in range(2,6)]
        n=[b[g,"settle_2s",i]["blocks"] for g in range(2,6)]
        print(f"C545D_HEAP_BIN_TREND,bin={i},bytes_delta={v[-1]-v[0]},blocks_delta={n[-1]-n[0]}")
    print("C545D_HEAP_RESULT,complete=1,snapshots=12,bin_rows=72,allocation_owner_proven=0,leak_free_qualified=0")

if __name__=="__main__":
    try:
        analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig"))
    except (ValueError,KeyError,IndexError,OSError) as e:
        print("C545D_HEAP_ERROR,"+str(e));sys.exit(3)
