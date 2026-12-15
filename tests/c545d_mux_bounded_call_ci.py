"""Strict numeric-only core hook census. Not a lock or media oracle."""
import csv
import json
from pathlib import Path
import sys
from collections import defaultdict

REQUIRED = {(n, 1) for n in ("rtp_ingress_l", "rtp_ingress_r", "depay_l", "depay_r",
                             "parser_l", "parser_r", "decoder_l", "decoder_r", "compositor_l")}
REQUIRED |= {("depay_l", 0), ("depay_r", 0), ("compositor_l", 0), ("compositor_r", 0)}


def audit(rows, pads, end):
    stacks, last, coverage, completed = defaultdict(list), {}, set(), []
    pending = []
    for at, ns, pad, thread, kind, post, value in rows:
        if pad not in pads or not 1 <= thread <= 64 or not 1 <= kind <= 6 or post not in (0, 1):
            raise ValueError("invalid bounded call row")
        previous = last.get(thread, (0, 0))
        if at <= 0 or at < previous[0] or ns < previous[1]:
            raise ValueError("reversed thread time")
        last[thread] = (at, ns)
        key = (pad, kind)
        stack = stacks[thread]
        if not post:
            if len(stack) >= 128:
                raise ValueError("bounded nesting exceeded")
            stack.append((key, at, ns, value))
            continue
        if not stack or stack[-1][0] != key:
            raise ValueError("orphan or non-nested return")
        _, start, before_ns, detail = stack.pop()
        if kind in (1, 2, 3, 4):
            coverage.add(pads[pad])
        completed.append(dict(pad=pads[pad], thread=thread, kind=kind, detail=detail,
                              start=start, finish=at, us=at-start, hook_ns=ns-before_ns, result=value))
    for thread, stack in stacks.items():
        for (pad, kind), at, ns, detail in stack:
            pending.append(dict(pad=pads[pad], thread=thread, kind=kind, detail=detail,
                                start=at, finish=None, us=None, hook_ns=None, result=None))
    crossing = sorted((c for c in completed + pending if c["start"] <= end
                and (c["finish"] is None or c["finish"] > end)), key=lambda c:c["start"])
    long_calls = sorted((c for c in completed if c["us"] >= 1000000),
                        key=lambda c: c["us"], reverse=True)
    return coverage, dict(paired=len(completed), final_pending=len(pending),
                          crossing_count=len(crossing), crossing=[dict(c) for c in crossing[:64]],
                          crossing_omitted=max(0,len(crossing)-64),
                          longest_count=len(long_calls), longest=[dict(c) for c in long_calls[:32]])


def main(path):
    with path.open(newline="") as f:
        reader = csv.reader(f, delimiter="\t")
        tag, origin, drop, cutoff, count, threads, overflow = next(reader)
        origin, drop, cutoff, count, threads, overflow = map(int, (origin, drop, cutoff, count, threads, overflow))
        if tag != "meta" or not 0 < count <= 65536 or not 0 < threads <= 64 or overflow or not 0 < origin < cutoff:
            raise ValueError("invalid bounded call census")
        if drop and not origin <= drop <= cutoff:
            raise ValueError("invalid drop time")
        pads, rows = {}, []
        for tag, *r in reader:
            if tag == "pad" and len(r) == 3 and not rows:
                i, side = int(r[0]), int(r[2])
                if i in pads or not 1 <= i <= 46 or side not in (0, 1):
                    raise ValueError("pad census")
                pads[i] = (r[1], side)
            elif tag == "row" and len(r) == 7 and len(rows) < count:
                rows.append(tuple(map(int, r)))
            else:
                raise ValueError("bounded call schema")
    if len(rows) != count or len(set(pads.values())) != len(pads) or {r[3] for r in rows} != set(range(1,threads+1)):
        raise ValueError("incomplete bounded call census")
    end = min(drop or cutoff, cutoff)
    coverage, summary = audit(rows, pads, end)
    missing = sorted(REQUIRED - coverage)
    for c in summary["crossing"] + summary["longest"]:
        c["start"] -= origin
        if c["finish"] is not None:
            c["finish"] -= origin
    print("C545D_BOUNDED_CALLS," + json.dumps(dict(first_drop_us=drop-origin if drop else None,
          cutoff_us=cutoff-origin, rows=count, threads=threads, missing=missing, **summary), separators=(",",":")))
    if missing:
        raise ValueError("missing positive data-call coverage")
    if summary["final_pending"]:
        raise ValueError("unreturned call at final snapshot")


def selftest():
    pads = {1: ("ingress",1), 2: ("depay",0)}
    rows = [(1,100,1,1,1,0,0),(2,200,2,1,2,0,0),(3,300,1,2,5,0,1),
            (4,400,1,2,5,1,1),(5,500,2,1,2,1,0),(6,600,1,1,1,1,0)]
    cov, a = audit(rows,pads,4)
    assert cov == set(pads.values()) and a["paired"] == 3 and a["crossing_count"] == 2
    _, b = audit(rows[:-1],pads,4)
    assert b["final_pending"] == 1
    try:
        audit(rows[1:],pads,4)
    except ValueError:
        pass
    else:
        raise AssertionError("orphan return not rejected")
    print("C545D_BOUNDED_CALL_SELFTEST_PASS")


if __name__ == "__main__":
    if sys.argv[1] == "--selftest":
        selftest()
    else:
        main(Path(sys.argv[1]))
