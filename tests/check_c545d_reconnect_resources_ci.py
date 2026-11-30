"""Census gate and descriptive resource trend; not a leak-free proof."""
import sys
from pathlib import Path

PHASES = ("before", "active", "after_unref", "settle_250ms", "settle_2s")

def check(ok, reason):
    if not ok:
        raise ValueError(reason)

def rows(log, prefix):
    return [dict(p.split("=", 1) for p in line.split(",")[1:])
            for line in log.splitlines() if line.startswith(prefix + ",")]

def analyze(log):
    r = rows(log, "C545D_LIFECYCLE_RESOURCE")
    l = rows(log, "C545D_LIFECYCLE_RESULT")
    check(len(r)==30 and len(l)==6, "resource/lifecycle row count")
    by = {}
    for x in r:
        k = (int(x["generation"]), x["phase"])
        check(k not in by and x["valid"]=="1", "duplicate/invalid sample")
        by[k] = {a:int(x[a]) for a in ("private_bytes","working_set_bytes","handles","cpu_100ns","wall_ns")}
    check(set(by)=={(g,p) for g in range(1,7) for p in PHASES}, "phase coverage")
    check({int(x["generation"]) for x in l}==set(range(1,7)) and
          all(x["complete"]=="1" and x["watched"]=="15" and x["remaining"]=="0" for x in l), "owned objects")
    for g in range(1,7):
        x=[by[g,p] for p in PHASES]
        check(all(a["wall_ns"]<b["wall_ns"] and a["cpu_100ns"]<=b["cpu_100ns"] for a,b in zip(x,x[1:])), "time progression")
        check(x[-1]["wall_ns"]-x[2]["wall_ns"]>=2_000_000_000, "settle duration")
    check(len(rows(log,"C545D_RECONNECT_PARTIAL_DECODE"))==5 and all(x["complete"]=="1" for x in rows(log,"C545D_RECONNECT_PARTIAL_DECODE")), "partial files")
    check(len(rows(log,"C545D_RECONNECT_PARTIAL_EOS"))==5 and all(x["complete"]=="1" and x["eos"]=="1" for x in rows(log,"C545D_RECONNECT_PARTIAL_EOS")), "partial EOS")
    check({int(x["generation"]) for x in rows(log,"C545D_RECONNECT_STALE_REJECT") if x["old_generation_rejected"]=="1"}==set(range(2,7)), "stale rejection")
    # Only compare like-for-like interrupted epochs, exclude final full run.
    # No automatic pass/fail threshold for OS allocator caches.
    for g in range(1,7):
        a,b=by[g,"before"],by[g,"settle_2s"]
        print(f'C545D_REPEAT_RESOURCE,generation={g},private_bytes={b["private_bytes"]},handles={b["handles"]},private_delta={b["private_bytes"]-a["private_bytes"]},handle_delta={b["handles"]-a["handles"]},cpu_100ns={b["cpu_100ns"]-a["cpu_100ns"]}')
    for key in ("private_bytes","handles"):
        v=[by[g,"settle_2s"][key] for g in range(2,6)]
        slope=sum((i-1.5)*x for i,x in enumerate(v))/5
        print(f"C545D_REPEAT_TREND,metric={key},first={v[0]},last={v[-1]},min={min(v)},max={max(v)},delta={v[-1]-v[0]},slope_per_epoch={slope:.3f}")
    print("C545D_REPEAT_LIFECYCLE_RESULT,complete=1,epochs=6,watched_per_epoch=15,remaining=0,resource_growth_qualified=0")

if __name__=="__main__":
    try:
        analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig"))
    except (ValueError,KeyError,IndexError,OSError) as e:
        print("C545D_REPEAT_ERROR,"+str(e));sys.exit(3)
