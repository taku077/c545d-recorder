"""CI-only policy model. No GStreamer mutation or production clock trust.
Independent sender-clock evidence must supply an interval, not a tolerance
chosen from the conflicting metadata. Exact observed candidate only.
"""
from dataclasses import dataclass, replace
import unittest

NONE = (1 << 64) - 1
CAP = 128

@dataclass(frozen=True)
class Ref:
    ns: int
    duration: int
    domain: str

@dataclass(frozen=True)
class Packet:
    generation: int
    ssrc: int
    tick: int
    seq: int
    pts: int
    marker: bool
    ref: Ref

@dataclass(frozen=True)
class ClockWindow:
    generation: int
    ssrc: int
    tick: int
    domain: str
    low: int
    high: int
    # Caller must establish independent, fresh sender clock evidence.
    qualified: bool

def valid_ref(r):
    return 0 <= r.ns < NONE and 0 <= r.duration <= NONE and bool(r.domain)

def select(group, previous, output, window, last_ref, au_verified):
    """Reject incomplete groups, mixed domains, or ambiguous clock evidence.
    previous is immediately preceding ring row, not an arbitrary marker.
    au_verified requires independent parsed-AU identity; not inferred by PTS.
    No state changes, no fabricated references, no fallback to nearest value.
    """
    if not au_verified or not window.qualified or previous is None:
        return None
    if not 2 <= len(group) < CAP or not 2 <= len(output) <= CAP:
        return None
    first = group[0]
    if not (0 <= window.low <= window.high < NONE and
            0 <= last_ref < NONE and 0 <= first.pts < NONE):
        return None
    key = (first.generation, first.ssrc, first.tick)
    if key != (window.generation, window.ssrc, window.tick):
        return None
    if (not previous.marker or previous.generation != first.generation or
            previous.ssrc != first.ssrc or not 0 <= previous.tick < 2**32 or
            not 0 < (first.tick - previous.tick) % 2**32 < 2**31 or
            not 0 <= previous.seq < 65536 or not 0 <= previous.pts < NONE or
            previous.pts == first.pts or (first.seq - previous.seq) % 65536 != 1):
        return None
    for i, p in enumerate(group):
        if ((p.generation, p.ssrc, p.tick) != key or p.pts != first.pts or
                not 0 <= p.seq < 65536 or not 0 <= p.tick < 2**32 or
                not 0 <= p.ssrc < 2**32 or
                p.marker != (i == len(group) - 1) or not valid_ref(p.ref) or
                (i and (p.seq - group[i-1].seq) % 65536 != 1)):
            return None
    if any(not valid_ref(r) for r in output):
        return None
    if any(r.domain != window.domain or r.duration != output[0].duration
           for r in output + [p.ref for p in group]):
        return None
    observed = set(output)
    if len(observed) < 2 or not observed.issubset({p.ref for p in group}):
        return None
    plausible = {r for r in observed if window.low <= r.ns <= window.high}
    if len(plausible) != 1:
        return None
    chosen = next(iter(plausible))
    return chosen if chosen.ns > last_ref else None

class Policy(unittest.TestCase):
    def setUp(self):
        self.a = Ref(10_000_000_000, NONE, "sender-A")
        self.b = replace(self.a, ns=self.a.ns + 54_446)
        self.g = [Packet(1, 7, 100, (65534+i)%65536, 5_926_306_511,
                         i == 4, self.a if i < 2 else self.b) for i in range(5)]
        self.prev = replace(self.g[0], tick=2**32-5900, seq=65533, pts=self.g[0].pts-66_666_667, marker=True)
        self.w = ClockWindow(1,7,100,"sender-A",self.a.ns-1,self.a.ns+1,True)
        self.last = self.a.ns - 66_666_667
    def run_case(self, **kw):
        args = dict(group=self.g, previous=self.prev, output=[self.a,self.b],
                    window=self.w, last_ref=self.last, au_verified=True)
        args.update(kw)
        return select(**args)
    def test_order_and_wrap(self):
        self.assertEqual(self.run_case(),self.a)
        self.assertEqual(self.run_case(output=[self.b,self.a]),self.a)
        self.assertEqual(self.run_case(window=replace(self.w,low=self.b.ns,high=self.b.ns)),self.b)
    def test_reject(self):
        cases = [
            dict(previous=None), dict(previous=replace(self.prev,marker=False)),
            dict(previous=replace(self.prev,seq=65532)),
            dict(previous=replace(self.prev,pts=self.g[0].pts)),
            dict(previous=replace(self.prev,tick=101)),
            dict(au_verified=False), dict(window=replace(self.w,qualified=False)),
            dict(window=replace(self.w,generation=2)),
            dict(window=replace(self.w,ssrc=8)), dict(window=replace(self.w,tick=101)),
            dict(window=replace(self.w,domain="other")),
            dict(window=replace(self.w,high=self.b.ns)), # both plausible
            dict(window=replace(self.w,low=self.b.ns+1,high=self.b.ns+2)),
            dict(window=replace(self.w,low=-1)),
            dict(window=replace(self.w,low=self.b.ns,high=self.a.ns)),
            dict(last_ref=self.a.ns), dict(group=self.g[1:]),
            dict(group=self.g[:-1]),
            dict(group=self.g[:2]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],ssrc=8)]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],tick=101)]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],generation=2)]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],pts=0)]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],marker=True)]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],ref=replace(self.b,ns=NONE))]+self.g[3:]),
            dict(group=self.g[:2]+[replace(self.g[2],ref=replace(self.b,domain="other"))]+self.g[3:]),
            dict(output=[self.a,replace(self.b,duration=1)]),
            dict(output=[self.a,replace(self.b,ns=self.b.ns+1)]),
            dict(output=[self.a,self.a]),
        ]
        for i, kw in enumerate(cases):
            with self.subTest(case=i):
                self.assertIsNone(self.run_case(**kw))
        print("C545D_NTP_WINDOW_POLICY_REJECT_PASS,cases="+str(len(cases)))

if __name__ == "__main__":
    unittest.main()
