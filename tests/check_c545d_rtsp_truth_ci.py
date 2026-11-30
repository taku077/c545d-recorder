"""Finite CI source-time oracle. No clock calibration from receiver references.
One common offset, never per-track realignment. Source ordinal is justified by
existing complete bridge video IDs and ordered audio packet/content checks.
This is source scheduling time, not physical sensor exposure time.
"""
import re
import sys
from pathlib import Path

COUNTS = (330, 330, 550)
LIMIT_NS = 5_000_000  # experimental raw-timeline qualification, not release gate

def rows(text, prefix, keys):
    out = []
    pattern = re.compile(re.escape(prefix) + "," + ",".join(k + r"=(\d+)" for k in keys))
    for line in text.splitlines():
        if not line.startswith(prefix + ","):
            continue
        m = pattern.fullmatch(line.strip())
        if not m:
            raise ValueError("malformed " + prefix)
        out.append(tuple(map(int, m.groups())))
    return out

def unique(rs, key):
    result = {}
    for r in rs:
        k = key(r)
        if k in result:
            raise ValueError("duplicate key")
        result[k] = r
    return result

def analyze(source, receiver):
    sr = unique(rows(source, "C545D_TRUTH_SOURCE", ("track", "index", "valid", "offset_ns")), lambda r: r[:2])
    rx = unique(rows(receiver, "C545D_TRUTH_OUTPUT", ("track", "index", "pts_ns")), lambda r: r[:2])
    done = rows(source, "C545D_TRUTH_SOURCE_DONE", ("left", "right", "audio", "overflow"))
    if done != [(*COUNTS, 0)]:
        raise ValueError("source census")
    expected = {(k,i) for k,n in enumerate(COUNTS) for i in range(n)}
    if set(sr) != expected or set(rx) != expected:
        raise ValueError("source/output coverage")
    prefix = {}
    for line in receiver.splitlines():
        m = re.fullmatch(r"C545D_RTSP_BRIDGE_TRACK,track=(\d+),received=\d+,valid=\d+,first_ref=(\d+),sent=\d+,output=\d+,invalid=\d+,peak_held=\d+", line.strip())
        if m:
            k, first = map(int, m.groups())
            if k in prefix or not 1 <= first <= COUNTS[k]:
                raise ValueError("first reference census")
            prefix[k] = first - 1
    if set(prefix) != {0,1,2}:
        raise ValueError("first reference coverage")
    if any(r[2] not in (0,1) for r in sr.values()):
        raise ValueError("invalid validity flag")
    valid = {k for k,r in sr.items() if r[2] == 1}
    anchor = next((k for k in sorted(valid) if k[0] == 0), None)
    if anchor is None:
        raise ValueError("no left anchor")
    common = rx[anchor][2] - sr[anchor][3]
    errors = {k: rx[k][2] - sr[k][3] - common for k in valid}
    for k,n in enumerate(COUNTS):
        observed = [errors[k,i] for i in range(n) if (k,i) in errors]
        before = [errors[k,i] for i in range(prefix[k]) if (k,i) in errors]
        if not observed:
            raise ValueError("empty track")
        print(f"C545D_TRUTH_TRACK,track={k},matched={len(observed)},missing={n-len(observed)},prefix_expected={prefix[k]},prefix_matched={len(before)},prefix_peak_ns={max(map(abs,before),default=0)},peak_ns={max(map(abs,observed))},min_ns={min(observed)},max_ns={max(observed)}")
    span = max(errors.values()) - min(errors.values())
    complete = len(valid) == len(expected) and span <= LIMIT_NS
    print(f"C545D_TRUTH_RESULT,complete={int(complete)},matched={len(valid)},expected={len(expected)},span_ns={span},limit_ns={LIMIT_NS},production_qualification_implied=0")
    return complete

if __name__ == "__main__":
    try:
        sys.exit(0 if analyze(Path(sys.argv[1]).read_text(encoding="utf-8-sig"), Path(sys.argv[2]).read_text(encoding="utf-8-sig")) else 3)
    except (ValueError, OSError, IndexError) as e:
        print("C545D_TRUTH_ERROR," + type(e).__name__ + ":" + str(e))
        sys.exit(3)
