"""Hosted Windows-only clock projection experiment, not RTSP admission.
Use raw QPC + precise FILETIME. An early independent observation at a
chosen media tick is compared with a delayed observation of the same tick.
No system clock changes, no camera or production recorder involvement.
"""
import ctypes as c
from ctypes import wintypes as w
import os
import time
from dataclasses import dataclass

NS = 1_000_000_000
BOUND = 500_000
MAX_BRACKET = 1_000_000
MAX_LAG = 3 * NS

@dataclass(frozen=True)
class Pair:
    before: int
    after: int
    utc: int

def project(p, tick, freq):
    if not (freq > 0 and 0 <= p.before <= p.after and p.utc > 0
            and 0 <= tick <= p.after):
        return None
    # Integer outward rounding: the clock call happened within the bracket.
    if (p.after-p.before)*NS > MAX_BRACKET*freq:
        return None
    if (p.after-tick)*NS > MAX_LAG*freq:
        return None
    lo = p.utc + (tick-p.after)*NS//freq - 100
    hi = p.utc - ((p.before-tick)*NS//freq) + 100
    if lo <= 0 or hi < lo:
        return None
    return lo, hi

def agreement(a,b):
    # Worst-case pairwise distance, not just overlapping intervals.
    return a is not None and b is not None and max(abs(a[0]-b[1]),abs(a[1]-b[0])) <= BOUND

def selftest():
    p = Pair(10*NS,10*NS+1000,4_000_000_000*NS)
    tick = p.before
    a = project(p,tick,NS)
    later = Pair(p.before+2*NS,p.after+2*NS,p.utc+2*NS)
    assert agreement(a,project(later,tick,NS))
    assert not agreement(a,project(Pair(later.before,later.after,later.utc+1_000_000),tick,NS))
    assert project(Pair(later.before,later.before+MAX_BRACKET+1,later.utc),tick,NS) is None
    assert project(Pair(p.before+4*NS,p.after+4*NS,p.utc+4*NS),tick,NS) is None
    assert project(Pair(p.after,p.before,p.utc),tick,NS) is None
    assert project(p,p.after+1,NS) is None
    print("C545D_CLOCK_PROJECTION_SELFTEST,cases=6,pass=1,publication=0",flush=True)

def main():
    if os.name!="nt" or os.environ.get("GITHUB_ACTIONS")!="true" or os.environ.get("RUNNER_ENVIRONMENT")!="github-hosted":
        raise SystemExit(2)
    selftest()
    k=c.WinDLL("kernel32",use_last_error=True)
    qpc=k.QueryPerformanceCounter
    qpf=k.QueryPerformanceFrequency
    for fn in (qpc,qpf):
        fn.argtypes=[c.POINTER(c.c_longlong)]
        fn.restype=w.BOOL
    utc=k.GetSystemTimePreciseAsFileTime
    utc.argtypes=[c.POINTER(w.FILETIME)]
    utc.restype=None
    def get(fn):
        val=c.c_longlong()
        if not fn(c.byref(val)):
            raise c.WinError(c.get_last_error())
        return val.value
    freq=get(qpf)
    def capture():
        f=w.FILETIME()
        before=get(qpc)
        utc(c.byref(f))
        after=get(qpc)
        return Pair(before,after,((f.dwHighDateTime<<32)|f.dwLowDateTime)*100)
    accepted=0
    for i,delay in enumerate((1.2,1.5,1.9,2.5)):
        early=capture()
        tick=early.before
        time.sleep(delay)
        late=capture()
        a=project(early,tick,freq)
        b=project(late,tick,freq)
        lag=(late.before-tick)*NS//freq
        ok=lag>NS and agreement(a,b)
        worst=max(abs(a[0]-b[1]),abs(a[1]-b[0])) if a is not None and b is not None else -1
        print(f"C545D_CLOCK_PROJECTION,case={i},lag_ns={lag},early_bracket_ns={(early.after-early.before)*NS//freq},late_bracket_ns={(late.after-late.before)*NS//freq},worst_ns={worst},pass={int(ok)},publication=0",flush=True)
        accepted+=int(ok)
    print(f"C545D_CLOCK_PROJECTION_DONE,accepted={accepted},expected=4,bound_ns={BOUND},gst_clock=0,rtsp=0,publication=0",flush=True)
    return 0 if accepted==4 else 1

if __name__=="__main__":
    raise SystemExit(main())
