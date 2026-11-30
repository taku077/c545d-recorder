"""Qualify the finite 48 kHz AAC-LC CI fixture, not arbitrary MP4s.
Same encoded AUs, no interior sample-count shortfall; explain any difference
only by the final bounded segment. No PCM waveform identity claim.
"""
import re
import sys
from pathlib import Path

NONE = (1 << 64) - 1
AU = 1024
RATE = 48000
NS = 1_000_000_000
SAMPLE_NS = (NS + RATE - 1) // RATE

def require(ok, reason):
    if not ok:
        raise ValueError(reason)

def parse(log, prefix, fields, indexed=True):
    result = {}
    for line in log.splitlines():
        if not line.startswith(prefix + ","):
            continue
        parts = line.strip().split(",")[1:]
        pairs = [p.split("=", 1) for p in parts]
        require(all(len(p) == 2 for p in pairs), "malformed " + prefix)
        d = dict(pairs)
        require(len(d) == len(pairs) and set(d) == set(fields), "schema " + prefix)
        for k in fields:
            if k == "mode":
                require(d[k] in ("continuous", "standalone"), "mode")
            elif k == "sha256":
                require(re.fullmatch("[0-9a-f]{64}", d[k]) is not None, "digest syntax")
            else:
                require(re.fullmatch(r"[0-9]+", d[k]) is not None, "numeric field")
                d[k] = int(d[k])
                require(d[k] <= NONE, "uint64 range")
        key = (d["mode"], d["index"]) if indexed else d["mode"]
        require(key not in result, "duplicate " + prefix)
        result[key] = d
    return result

def analyze(log):
    ins = parse(log, "C545D_AAC_INPUT", (
        "mode","index","count","bytes","bad","segments","clip_rows",
        "clip_default","clip_other","clip_start","clip_end","last_pts_ns",
        "last_duration_ns","last_size","last_clip_start","last_clip_end",
        "segment_start_ns","segment_stop_ns","segment_time_ns","segment_base_ns"))
    outs = parse(log, "C545D_AAC_OUTPUT", (
        "mode","index","samples","last_pts_ns","last_samples","last_duration_ns",
        "segment_start_ns","segment_stop_ns"))
    dig = parse(log, "C545D_AAC_DIGEST", ("mode","count","bytes","bad","sha256"), False)
    keys = {("continuous",0)} | {("standalone",i) for i in range(4)}
    require(set(ins)==keys and set(outs)==keys, "trace coverage")
    require(set(dig)=={"continuous","standalone"}, "digest coverage")
    c, s = dig["continuous"], dig["standalone"]
    require(c["bad"]==s["bad"]==0 and c["sha256"]==s["sha256"] and
            c["count"]==s["count"] and c["bytes"]==s["bytes"] and c["count"]>0,
            "encoded AU identity")
    for mode in ("continuous","standalone"):
        group = [r for k,r in ins.items() if k[0]==mode]
        require(sum(r["count"] for r in group)==dig[mode]["count"] and
                sum(r["bytes"] for r in group)==dig[mode]["bytes"], "input totals")
    for k in keys:
        a,b = ins[k],outs[k]
        require(a["bad"]==0 and 0<a["count"]<=1200 and a["bytes"]>0 and
                a["segments"]>0 and a["clip_rows"]==a["clip_default"]==a["clip_other"]==0 and
                a["clip_start"]==a["clip_end"]==a["last_clip_start"]==a["last_clip_end"]==0,
                "unexpected input clipping or incomplete trace")
        require(a["segment_start_ns"]==b["segment_start_ns"] and
                a["segment_stop_ns"]==b["segment_stop_ns"], "segment mismatch")
        require(0<b["last_samples"]<=AU and
                b["samples"]==(a["count"]-1)*AU+b["last_samples"],
                "sample accounting")
        require(abs(b["last_duration_ns"]*RATE-b["last_samples"]*NS)<=NS+RATE,
                "last PCM duration")
        if k!=("standalone",3):
            require(b["last_samples"]==AU, "unexpected non-tail sample clipping")
    ci,co = ins["continuous",0],outs["continuous",0]
    fi,fo = ins["standalone",3],outs["standalone",3]
    require(ci["segment_stop_ns"]==NONE and fi["segment_stop_ns"]!=NONE,
            "expected unbounded continuous and bounded standalone segment")
    require(ci["last_size"]==fi["last_size"] and
            abs(ci["last_duration_ns"]-fi["last_duration_ns"])<=1,
            "last encoded AU duration/size")
    # Running time = segment base + local timestamp - segment start (rate 1).
    # Audio clipping rounds to sample boundaries; allow a single sample.
    end = fi["segment_base_ns"] + fi["segment_stop_ns"] - fi["segment_start_ns"]
    actual_end = fo["last_pts_ns"] + fo["last_duration_ns"]
    require(abs(end-actual_end)<=SAMPLE_NS+1, "tail end versus segment limit")
    standalone = sum(outs["standalone",i]["samples"] for i in range(4))
    difference = co["samples"]-standalone
    require(difference==AU-fo["last_samples"] and 0<=difference<AU,
            "unaccounted sample difference")
    return c["count"], c["bytes"], co["samples"], standalone, difference, fo["last_samples"]

def selftest(log):
    # Mutate real evidence without touching recorded media. Each case must fail.
    lines = log.splitlines()
    def change(prefix, field, new):
        out = list(lines)
        idx = next(i for i,line in enumerate(out) if line.startswith(prefix))
        old = out[idx]
        out[idx] = re.sub(r"(?<=,)"+field+r"=[^,]+", field+"="+str(new),old,count=1)
        require(out[idx]!=old, "mutation unchanged")
        return "\n".join(out)
    tests = [
        change("C545D_AAC_DIGEST,mode=standalone,", "sha256", "0"*64),
        change("C545D_AAC_INPUT,mode=standalone,index=1,", "count", 1),
        change("C545D_AAC_OUTPUT,mode=standalone,index=1,", "last_samples", 512),
        change("C545D_AAC_OUTPUT,mode=standalone,index=3,", "samples", 1),
        change("C545D_AAC_OUTPUT,mode=standalone,index=3,", "last_pts_ns", 0),
        "\n".join(x for x in lines if not x.startswith("C545D_AAC_OUTPUT,mode=standalone,index=2,")),
        log+"\n"+next(x for x in lines if x.startswith("C545D_AAC_DIGEST,mode=continuous,")),
    ]
    for i, bad in enumerate(tests):
        try:
            analyze(bad)
        except ValueError:
            continue
        raise ValueError("negative case accepted "+str(i))
    print(f"C545D_AAC_ACCOUNTING_SELFTEST,complete=1,rejected={len(tests)},expected={len(tests)}")

if __name__ == "__main__":
    try:
        log = Path(sys.argv[1]).read_text(encoding="utf-8-sig")
        n,b,c,s,d,last = analyze(log)
        selftest(log)
        print(f"C545D_AAC_ACCOUNTING_RESULT,complete=1,au={n},bytes={b},continuous_samples={c},standalone_samples={s},tail_difference={d},last_samples={last},production_qualification_implied=0")
    except (ValueError,OSError,IndexError,StopIteration) as e:
        print("C545D_AAC_ACCOUNTING_ERROR,"+str(e))
        sys.exit(3)
