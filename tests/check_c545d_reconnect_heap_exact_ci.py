"""Cross-check exact heap sizes against aggregate bin1 evidence."""
import sys
from pathlib import Path
from check_c545d_reconnect_heap_ci import rows, need

KEYS = {(g,p) for g in range(1,7) for p in ("before","settle_2s")}
SIZES = range(65,257)

def qualify(log):
    b = rows(log,"C545D_HEAP_BIN",("bin",))
    e = rows(log,"C545D_HEAP_EXACT",("size",))
    need(set(b)=={k+(i,) for k in KEYS for i in range(6)},"bin coverage")
    need(set(e)=={k+(i,) for k in KEYS for i in SIZES},"exact coverage")
    for k in KEYS:
        need(all(set(e[k+(i,)])=={"blocks"} for i in SIZES),"exact fields")
        need(sum(e[k+(i,)]["blocks"] for i in SIZES)==b[k+(1,)]["blocks"],"exact block parity")
        need(sum(i*e[k+(i,)]["blocks"] for i in SIZES)==b[k+(1,)]["bytes"],"exact byte parity")
    return e

def fixture():
    lines=[]
    for g,p in sorted(KEYS):
        n=g if p=="settle_2s" else 0
        for i in range(6):
            lines.append(f"C545D_HEAP_BIN,generation={g},phase={p},bin={i},blocks={n if i==1 else 0},bytes={256*n if i==1 else 0}")
        for i in SIZES:
            lines.append(f"C545D_HEAP_EXACT,generation={g},phase={p},size={i},blocks={n if i==256 else 0}")
    return lines

def selftest():
    data=fixture()
    qualify("\n".join(data))
    idx=next(i for i,x in enumerate(data) if x.startswith("C545D_HEAP_EXACT,"))
    for bad in (data[:idx]+data[idx+1:],data+[data[idx]],data[:idx]+[data[idx].replace("blocks=0","blocks=1")]+data[idx+1:]):
        try:
            qualify("\n".join(bad))
        except ValueError:
            continue
        raise ValueError("negative fixture accepted")
    print("C545D_HEAP_EXACT_SELFTEST,positive=1,negative=3")

PHASES=("fault_entry","input_null","output_null","after_decode","after_unref")
def phase_qualify(log):
    d=rows(log,"C545D_HEAP256_PHASE")
    need(set(d)=={(g,p) for g in range(1,6) for p in PHASES},"phase coverage")
    for x in d.values():
        need(set(x)=={"valid","default_blocks","other_blocks","elapsed_ns"} and x["valid"]==1,"phase fields")
    return d

def phase_selftest():
    lines=[f"C545D_HEAP256_PHASE,generation={g},phase={p},valid=1,default_blocks={g},other_blocks=1,elapsed_ns=10" for g in range(1,6) for p in PHASES]
    phase_qualify("\n".join(lines))
    for bad in (lines[:-1],lines+[lines[0]],[lines[0].replace("valid=1","valid=0")]+lines[1:]):
        try:
            phase_qualify("\n".join(bad))
        except ValueError:
            continue
        raise ValueError("negative phase fixture accepted")
    print("C545D_HEAP256_PHASE_SELFTEST,positive=1,negative=3")

def fence_order():
    return [(g,p) for g in range(1,7) for p in (("before",)+PHASES+("settle_2s",) if g<6 else ("before","settle_2s"))]

def fence_qualify(log):
    q=rows(log,"C545D_HEAP_QPC")
    order=fence_order()
    need(set(q)==set(order),"qpc coverage")
    last=0
    freq=None
    for key in order:
        x=q[key]
        need(set(x)=={"begin","end","freq"},"qpc fields")
        need(x["freq"]>0 and x["begin"]>=last and x["end"]>=x["begin"],"qpc ordering")
        if freq is None:
            freq=x["freq"]
        need(x["freq"]==freq,"qpc frequency")
        last=x["end"]
    return q

def fence_selftest():
    lines=[f"C545D_HEAP_QPC,generation={g},phase={p},begin={i*10+1},end={i*10+5},freq=10000000" for i,(g,p) in enumerate(fence_order())]
    fence_qualify("\n".join(lines))
    for bad in (lines[:-1],lines+[lines[0]],[lines[0],lines[1].replace("begin=11","begin=0")]+lines[2:],lines[:-1]+[lines[-1].replace("freq=10000000","freq=10000001")]):
        try:
            fence_qualify("\n".join(bad))
        except ValueError:
            continue
        raise ValueError("negative fence fixture accepted")
    print("C545D_HEAP_QPC_SELFTEST,positive=1,negative=4")

def analyze(log):
    e=qualify(log)
    d=phase_qualify(log)
    q=fence_qualify(log)
    print(f"C545D_HEAP_QPC_RESULT,complete=1,rows={len(q)},same_frequency=1,nonoverlapping=1,etw_alignment_proven=0")
    for g in range(1,6):
        before=e[g,"before",256]["blocks"]
        settled=e[g,"settle_2s",256]["blocks"]
        previous=before
        for phase in PHASES:
            x=d[g,phase]
            total=x["default_blocks"]+x["other_blocks"]
            print(f"C545D_HEAP256_PHASE_DELTA,generation={g},phase={phase},total={total},delta={total-previous},default_blocks={x['default_blocks']},other_blocks={x['other_blocks']}")
            previous=total
        print(f"C545D_HEAP256_PHASE_DELTA,generation={g},phase=settle_2s,total={settled},delta={settled-previous},net={settled-before}")
    print("C545D_HEAP256_PHASE_RESULT,complete=1,rows=25,owner_proven=0,atomic_snapshot=0")
    changed=0
    for i in SIZES:
        v=[e[g,"settle_2s",i]["blocks"] for g in range(2,6)]
        final=e[6,"settle_2s",i]["blocks"]
        if len(set(v+[final]))>1:
            changed+=1
            print(f"C545D_HEAP_EXACT_TREND,size={i},g2={v[0]},g3={v[1]},g4={v[2]},g5={v[3]},g6={final},blocks_delta={v[-1]-v[0]},bytes_delta={i*(v[-1]-v[0])}")
    print(f"C545D_HEAP_EXACT_RESULT,complete=1,rows={len(e)},changed_sizes={changed},owner_proven=0,lifetime_proven=0")

if __name__=="__main__":
    try:
        if sys.argv[1]=="--selftest":
            selftest()
            phase_selftest()
            fence_selftest()
        else:
            analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig"))
    except (ValueError,KeyError,IndexError,OSError) as e:
        print("C545D_HEAP_EXACT_ERROR,"+str(e));sys.exit(3)
