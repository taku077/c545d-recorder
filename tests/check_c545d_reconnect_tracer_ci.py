"""Read-only live-object census for isolated repeated-reconnect CI.
No raw pointers, object descriptions or media printed in the summary.
Counts are observations, not a claim all remaining objects are leaked.
"""
import io
import re
from contextlib import redirect_stdout
import sys
from collections import Counter
from pathlib import Path

MARK = re.compile(r"^C545D_TRACER_(BEGIN|END),generation=(\d+),phase=(before|settle_2s|baseline|held|released)$")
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
    empty_notices = 0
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
                empty_notices=0
            else:
                need(current==key, "snapshot end mismatch")
                # In 1.28.8, process_leaks emits BOTH the empty notice
                # and the numeric total when no objects remain.
                need(len(totals)==1 and totals[0]==sum(counts.values()), "tracer reported count mismatch")
                need(empty_notices==int(totals[0]==0), "empty notice mismatch")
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
            empty_notices+=1
    expected={(g,p) for g in range(1,7) for p in ("before","settle_2s")}
    expected.update((0,p) for p in ("baseline","held","released"))
    need(current is None and set(snapshots)==expected, "snapshot coverage")
    baseline,held,released=(snapshots[0,p] for p in ("baseline","held","released"))
    # Require both object families to be visible, and no new residual
    # objects after dropping the two deliberate references.
    need(held["GstBuffer"]==baseline["GstBuffer"]+1 and held["GstPad"]==baseline["GstPad"]+1, "positive control invisible")
    need(all(held[k]>=n for k,n in baseline.items()), "control baseline changed")
    need(released==baseline, "positive control release mismatch")
    print(f"C545D_TRACER_CONTROL_RESULT,complete=1,buffer_delta={held['GstBuffer']-baseline['GstBuffer']},pad_delta={held['GstPad']-baseline['GstPad']},release_delta={sum(released.values())-sum(baseline.values())}")
    for (g,p),c in sorted(snapshots.items()):
        print(f"C545D_TRACER_CENSUS,generation={g},phase={p},total={sum(c.values())},types={len(c)}")
        for typ,n in sorted(c.items()):
            print(f"C545D_TRACER_TYPE,generation={g},phase={p},type={typ},count={n}")
    warm=[snapshots[g,"settle_2s"] for g in range(2,6)]
    for typ in sorted(set().union(*warm)):
        vals=[x[typ] for x in warm]
        print(f"C545D_TRACER_TREND,type={typ},g2={vals[0]},g3={vals[1]},g4={vals[2]},g5={vals[3]},delta={vals[-1]-vals[0]}")
    print("C545D_TRACER_RESULT,complete=1,snapshots=15,recording_snapshots=12,positive_control=1,leak_free_qualified=0")

def diagnostic(log):
    current = None
    rows = Counter()
    totals = []
    malformed = 0
    empty_notices = 0
    snapshots = 0
    for line in log.splitlines():
        m=MARK.fullmatch(line.strip())
        if m:
            op,g,phase=m.groups()
            if op=="BEGIN":
                current=(g,phase)
                rows=Counter()
                totals=[]
                malformed=0
                empty_notices=0
            elif current==(g,phase):
                snapshots+=1
                print(f"C545D_TRACER_DIAGNOSTIC,generation={g},phase={phase},parsed={sum(rows.values())},reported={totals[0] if len(totals)==1 else -1},total_rows={len(totals)},empty_notices={empty_notices},malformed={malformed}")
                for typ,n in sorted(rows.items())[:128]:
                    print(f"C545D_TRACER_DIAGNOSTIC_TYPE,generation={g},phase={phase},type={typ},count={n}")
                current=None
            continue
        if current is None:
            continue
        m=ROW.search(line)
        if m:
            rows[m[1]]+=1
        elif "object-alive," in line:
            malformed+=1
        m=TOTAL.search(line)
        if m:
            totals.append(int(m[1]))
        elif EMPTY in line:
            empty_notices+=1
    print(f"C545D_TRACER_DIAGNOSTIC_SUMMARY,snapshots={snapshots},unfinished={int(current is not None)},bytes={len(log.encode('utf-8'))},qualification_implied=0")

def selftest():
    # Source-derived synthetic records: zero snapshot includes BOTH lines.
    chunks=[]
    for g in range(1,7):
        for phase in ("before","settle_2s"):
            body=(EMPTY+"\nlisted 0 alive objects") if phase=="before" else (
                "object-alive, type-name=(string)GstBuffer, ref-count=(uint)1;\nlisted 1 alive objects")
            chunks.append(f"C545D_TRACER_BEGIN,generation={g},phase={phase}\n{body}\nC545D_TRACER_END,generation={g},phase={phase}")
    for phase in ("baseline","held","released"):
        body=(EMPTY+"\nlisted 0 alive objects") if phase!="held" else (
            "object-alive, type-name=(string)GstBuffer, ref-count=(uint)1;\n"
            "object-alive, type-name=(string)GstPad, ref-count=(uint)1;\nlisted 2 alive objects")
        chunks.append(f"C545D_TRACER_BEGIN,generation=0,phase={phase}\n{body}\nC545D_TRACER_END,generation=0,phase={phase}")
    good="\n".join(chunks)
    with redirect_stdout(io.StringIO()):
        analyze(good)
        diagnostic(good)
    bad=[
        good.replace("listed 0 alive objects\n","",1),
        good.replace("listed 0 alive objects","listed 0 alive objects\nlisted 0 alive objects",1),
        good.replace(EMPTY,EMPTY+"\n"+EMPTY,1),
        good.replace(EMPTY,"",1),
        good.replace("listed 1 alive objects","listed 2 alive objects",1),
        good.replace("type-name=(string)GstBuffer","type-name=(string)bad type",1),
        good.replace("listed 1 alive objects",EMPTY+"\nlisted 1 alive objects",1),
        "\n".join(chunks[:-1]),
        good.replace("type-name=(string)GstPad","type-name=(string)GstCaps",1),
        good.replace(chunks[-1],chunks[-1].replace(EMPTY+"\nlisted 0 alive objects","object-alive, type-name=(string)GstPad, ref-count=(uint)1;\nlisted 1 alive objects")),
    ]
    for i,fixture in enumerate(bad):
        with redirect_stdout(io.StringIO()):
            try:
                analyze(fixture)
            except ValueError:
                continue
        raise ValueError("negative tracer fixture accepted "+str(i))
    print(f"C545D_TRACER_SELFTEST,complete=1,positive=1,rejected={len(bad)}")

if __name__=="__main__":
    try:
        if "--diagnostic" in sys.argv[2:]:
            diagnostic(Path(sys.argv[1]).read_text(encoding="utf-8-sig",errors="replace"))
        else:
            selftest()
            if "--selftest" not in sys.argv[1:]:
                analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig",errors="strict"))
    except (ValueError,OSError,IndexError) as e:
        print("C545D_TRACER_ERROR,"+str(e))
        sys.exit(3)
