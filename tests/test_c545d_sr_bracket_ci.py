"""Offline CI-only SR bracketing model; no production admission.

Requires independently justified endpoint uncertainty and maximum departure
from affine interpolation. Never estimates those bounds from candidates.
Future SR is needed for bracketing: this is NOT a live buffering policy.
Uses exact rational arithmetic and outward rounding; raw NTP era is not
unfolded. The caller must prove session, epoch and sender identity.
"""
from dataclasses import dataclass, replace
from fractions import Fraction
import unittest

NS = 10**9
MOD = 2**32
RATE = 90000
NONE = 2**64 - 1

@dataclass(frozen=True)
class SR:
    generation: int
    session: int
    ssrc: int
    tick: int
    ntp: int

def bracket(a, b, tick, *, endpoint_error, model_error, max_ppm, qualified):
    if not qualified or (a.generation,a.session,a.ssrc) != (b.generation,b.session,b.ssrc):
        return None
    if not all(0 <= t < MOD for t in (a.tick,b.tick,tick,a.ssrc)):
        return None
    if not 0 < a.ntp < b.ntp < 2**64:
        return None
    # Deliberately bounded to ten seconds and one unambiguous forward wrap.
    width = (b.tick-a.tick) % MOD
    offset = (tick-a.tick) % MOD
    if not 0 < width <= 10*RATE or offset > width:
        return None
    if not all(isinstance(x,int) and 0 <= x <= NS
               for x in (endpoint_error,model_error,max_ppm)):
        return None
    span = Fraction((b.ntp-a.ntp)*NS,MOD)
    nominal = Fraction(width*NS,RATE)
    # Nominal-clock consistency gate includes bounded endpoint uncertainty.
    # It is not proof of linear motion between reports.
    if abs(span-nominal) > nominal*max_ppm/10**6 + 2*endpoint_error:
        return None
    center = Fraction(a.ntp*NS,MOD) + span*offset/width
    error = endpoint_error+model_error
    low = (center-error).__floor__()
    high = (center+error).__ceil__()
    return (low,high) if 0 <= low <= high < NONE else None

def choose_observed(candidates, interval, last):
    if interval is None or not 0 <= last < NONE:
        return None
    values = set(candidates)
    if len(values)<2 or any(not 0 <= v < NONE for v in values):
        return None
    # Do not use monotonicity to manufacture uniqueness.
    good = {v for v in values if interval[0] <= v <= interval[1]}
    if len(good)!=1:
        return None
    selected = next(iter(good))
    return selected if selected>last else None

class TestBracket(unittest.TestCase):
    def setUp(self):
        self.a = SR(1,0,7,MOD-45000,100*MOD)
        self.b = SR(1,0,7,45000,101*MOD)
        self.mid = 100_500_000_000
    def calc(self, **kw):
        args=dict(a=self.a,b=self.b,tick=0,endpoint_error=1000,
                  model_error=2000,max_ppm=200,qualified=True)
        args.update(kw)
        return bracket(**args)
    def test_nominal_and_wrap(self):
        self.assertEqual(self.calc(),(self.mid-3000,self.mid+3000))
        self.assertEqual(self.calc(tick=self.a.tick),(100*NS-3000,100*NS+3000))
        self.assertEqual(self.calc(tick=self.b.tick),(101*NS-3000,101*NS+3000))
        actual=self.calc(b=replace(self.b,ntp=self.b.ntp+MOD//10000))
        self.assertIsNotNone(actual)
        self.assertLess(abs((actual[0]+actual[1])//2-self.mid-50000),2)
        self.assertEqual(self.calc(endpoint_error=0,model_error=0,tick=1),
                         (self.mid+11111,self.mid+11112))
    def test_ambiguity(self):
        vals=[self.mid,self.mid+54446]
        self.assertEqual(choose_observed(vals,self.calc(),self.mid-1),self.mid)
        self.assertEqual(choose_observed(vals[::-1],self.calc(),self.mid-1),self.mid)
        self.assertIsNone(choose_observed(vals,self.calc(model_error=60000),self.mid-1))
        self.assertIsNone(choose_observed(vals,self.calc(),self.mid))
        self.assertIsNone(choose_observed([self.mid+54446,self.mid+70000],self.calc(),self.mid-1))
        self.assertIsNone(choose_observed([self.mid,self.mid],self.calc(),self.mid-1))
    def test_rejections(self):
        cases=[
            dict(qualified=False),dict(b=replace(self.b,generation=2)),
            dict(b=replace(self.b,session=1)),dict(b=replace(self.b,ssrc=8)),
            dict(b=replace(self.b,ntp=self.a.ntp)),dict(b=replace(self.b,ntp=1)),
            dict(b=replace(self.b,tick=self.a.tick)),
            dict(b=replace(self.b,tick=1_000_000)),
            dict(tick=45001),dict(tick=MOD-45001),dict(tick=MOD),
            dict(b=replace(self.b,ntp=102*MOD)),
            dict(endpoint_error=-1),dict(model_error=-1),dict(max_ppm=-1),
            dict(a=replace(self.a,ntp=0)),dict(b=replace(self.b,ntp=2**64)),
        ]
        for i,kw in enumerate(cases):
            with self.subTest(case=i):
                self.assertIsNone(self.calc(**kw))
        print("C545D_SR_BRACKET_REJECT_PASS,cases="+str(len(cases)))

if __name__=="__main__":
    unittest.main()
