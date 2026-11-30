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

def analyze(log):
    e=qualify(log)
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
        else:
            analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig"))
    except (ValueError,KeyError,IndexError,OSError) as e:
        print("C545D_HEAP_EXACT_ERROR,"+str(e));sys.exit(3)
