"""Independent offline audit of matched robust-mux numeric logs, no native rerun."""
import re
import sys
from fractions import Fraction
from pathlib import Path

PREFIX=re.compile(r"^(?:[^\t\r\n]+\t[^\t\r\n]+\t)?(?:\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z )?(C545D_ROBUST_RESOURCE_[A-Z]+,.*|C545D_ROBUST_RESOURCE,.*)$")
FIELDS=("index","ms","cpu100ns","write_bytes","write_ops","read_bytes","read_ops","private","working_set","handles")
CUM=FIELDS[1:7]
GAUGES=FIELDS[7:]
PASS="C545D_ROBUST_RESOURCE_PASS,arms=4,order=ABBA,seconds=30,actual_rtsp=0,real_hourly_split=0,physical_io_proven=0,release_HOLD=1"

def require(ok):
    if not ok:
        raise ValueError("Resource audit contract")

def numeric(row,tag):
    require(row.startswith(tag+","))
    result={}
    for pair in row.split(",")[1:]:
        key,sep,val=pair.partition("=")
        require(bool(sep) and key not in result and re.fullmatch(r"-?\d+",val))
        result[key]=int(val)
    return result

def audit(text):
    rows=[m[1] for line in text.splitlines() if (m:=PREFIX.fullmatch(line))]
    require(rows.count(PASS)==1 and rows[-1]==PASS)
    summaries=[]; rates=[]; current=None; points=[]; ended=False; contrasts={}
    for row in rows:
        if row.startswith("C545D_ROBUST_RESOURCE_ARM,"):
            arm=len(summaries)
            require(current is None and arm<4 and numeric(row,"C545D_ROBUST_RESOURCE_ARM")==dict(arm=arm,robust=(0,1,1,0)[arm],rc=0))
            current=arm;points=[];ended=False
        elif row.startswith("C545D_ROBUST_RESOURCE,"):
            require(current is not None and not ended)
            p=numeric(row,"C545D_ROBUST_RESOURCE")
            require(tuple(p)==FIELDS and p["index"]==len(points) and all(v>=0 for v in p.values()))
            require(all(p[k]>0 for k in GAUGES))
            if points:
                require(all(p[k]>=points[-1][k] for k in CUM))
            points.append(p)
        elif row.startswith("C545D_ROBUST_RESOURCE_END,"):
            require(current is not None and not ended and 27<=len(points)<=54)
            require(numeric(row,"C545D_ROBUST_RESOURCE_END")==dict(samples=len(points),rc=0))
            ended=True
        elif row.startswith("C545D_ROBUST_RESOURCE_SUMMARY,"):
            require(current is not None and ended)
            d=numeric(row,"C545D_ROBUST_RESOURCE_SUMMARY")
            f,l=points[0],points[-1]
            elapsed=l["ms"]-f["ms"]
            require(28000<=elapsed<=55000)
            expected={k:l[k]-f[k] for k in FIELDS[2:]}
            expected["elapsed_ms"]=elapsed
            for k in GAUGES:
                expected[k+"_baseline"]=f[k]
                expected[k+"_peak"]=max(p[k] for p in points[1:-1])
                expected[k+"_peak_over_baseline"]=expected[k+"_peak"]-f[k]
            require(set(d)==set(expected)|{"arm","robust","video","audio","file_bytes","reserve_remaining_ns"})
            require(all(d[k]==v for k,v in expected.items()) and d["arm"]==current and d["robust"]==(0,1,1,0)[current])
            require(445<=d["video"]<=450 and 1430000<=d["audio"]<=1450000 and 0<d["file_bytes"]<=128*1024*1024)
            require(0<d["reserve_remaining_ns"]<2**64-1 if d["robust"] else d["reserve_remaining_ns"]==2**64-1)
            # Last active point is EOS observation, not after NULL. Choose a
            # sample at/before the halfway elapsed point for late comparison.
            eos=points[-2]
            midpoint=(f["ms"]+eos["ms"])//2
            mid=max((p for p in points[:-2] if p["ms"]<=midpoint),key=lambda p:p["ms"])
            late_ms=eos["ms"]-mid["ms"]
            require(late_ms>0)
            rates.append(dict(cpu_one_core_percent=Fraction(d["cpu100ns"],elapsed*100),
                              writes_bytes_per_sec=Fraction(d["write_bytes"]*1000,elapsed),
                              write_ops_per_sec=Fraction(d["write_ops"]*1000,elapsed),
                              private_late_bytes_per_sec=Fraction((eos["private"]-mid["private"])*1000,late_ms),
                              private_eos_to_null=l["private"]-eos["private"],
                              handles_eos_to_null=l["handles"]-eos["handles"],
                              write_bytes_minus_file=d["write_bytes"]-d["file_bytes"]))
            summaries.append(d);current=None
        elif row.startswith("C545D_ROBUST_RESOURCE_CONTRAST,"):
            require(len(summaries)==4 and current is None)
            tag,metric,rest=row.split(",",2)
            require(metric.startswith("metric="))
            k=metric[7:]
            require(k not in contrasts and k in summaries[0] and k not in ("arm","robust","reserve_remaining_ns"))
            a=summaries[1][k]-summaries[0][k];b=summaries[2][k]-summaries[3][k]
            require(numeric(tag+","+rest,tag)==dict(ab=a,ba=b,median_x2=a+b))
            contrasts[k]=(a,b)
    require(len(summaries)==4 and current is None and set(contrasts)==set(summaries[0])-{"arm","robust","reserve_remaining_ns"})
    return rates

def report(rates):
    for i,r in enumerate(rates):
        print("C545D_ROBUST_OFFLINE_ARM,arm="+str(i)+","+",".join(f"{k}={float(v):.6f}" for k,v in r.items()))
    for k in rates[0]:
        a=rates[1][k]-rates[0][k];b=rates[2][k]-rates[3][k]
        print(f"C545D_ROBUST_OFFLINE_CONTRAST,metric={k},ab={float(a):.6f},ba={float(b):.6f},median={float((a+b)/2):.6f}")
    print("C545D_ROBUST_OFFLINE_PASS,arms=4,raw_summary_crosscheck=1,physical_io_proven=0,leak_proven=0")

def fixture():
    lines=[];summaries=[]
    for i,b in enumerate((0,1,1,0)):
        lines.append(f"C545D_ROBUST_RESOURCE_ARM,arm={i},robust={b},rc=0")
        pts=[dict(zip(FIELDS,(j,j*1000,j*(1000000+b*100000),j*(1000+b*50),j*3,j*10,j,100000+j*(10+b),200000+j,10))) for j in range(31)]
        for p in pts:
            lines.append("C545D_ROBUST_RESOURCE,"+",".join(f"{k}={v}" for k,v in p.items()))
        lines.append("C545D_ROBUST_RESOURCE_END,samples=31,rc=0")
        d={k:pts[-1][k]-pts[0][k] for k in FIELDS[2:]}
        d["elapsed_ms"]=30000
        for k in GAUGES:
            d[k+"_peak"]=max(p[k] for p in pts[1:-1]);d[k+"_baseline"]=pts[0][k];d[k+"_peak_over_baseline"]=d[k+"_peak"]-d[k+"_baseline"]
        d.update(video=450,audio=1440000,file_bytes=25000+b*1000,reserve_remaining_ns=10000000000000 if b else 2**64-1)
        summaries.append(d)
        lines.append(f"C545D_ROBUST_RESOURCE_SUMMARY,arm={i},robust={b},"+",".join(f"{k}={v}" for k,v in d.items()))
    for k in summaries[0]:
        if k!="reserve_remaining_ns":
            a=summaries[1][k]-summaries[0][k];b=summaries[2][k]-summaries[3][k]
            lines.append(f"C545D_ROBUST_RESOURCE_CONTRAST,metric={k},ab={a},ba={b},median_x2={a+b}")
    lines.append(PASS)
    return "\n".join("job\tstep\t2026-11-29T14:03:00.0000000Z "+x for x in lines)

def selftest():
    s=fixture();r=audit(s)
    require(r[0]["cpu_one_core_percent"]==10 and r[1]["cpu_one_core_percent"]==11)
    require(r[0]["private_late_bytes_per_sec"]==10 and r[1]["private_late_bytes_per_sec"]==11)
    for bad in (s.replace(PASS,""),s.replace("samples=31","samples=30",1),
                s.replace("elapsed_ms=30000","elapsed_ms=30001",1),
                s.replace("metric=cpu100ns,ab=3000000","metric=cpu100ns,ab=3000001",1),
                s.replace("index=10,ms=10000","index=11,ms=10000",1)):
        try: audit(bad)
        except ValueError: continue
        raise RuntimeError("negative fixture accepted")
    print("C545D_ROBUST_OFFLINE_SELFTEST_PASS,positive=1,negative=5")

if __name__=="__main__":
    if len(sys.argv)==2 and sys.argv[1]=="--selftest":
        selftest()
    elif len(sys.argv)==2:
        report(audit(Path(sys.argv[1]).read_text(encoding="utf-8-sig")))
    else:
        sys.exit(2)
