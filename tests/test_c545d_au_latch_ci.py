"""CI-only AU mapping transaction, for trusted non-interleaved H264 fixture.
No media buffering here, no live mutation or proof of sender clock truth.
Packet identities and parsed AU proof are supplied by the caller.
All source observations remain intact; return a plan only for a complete AU.
"""
from dataclasses import dataclass, replace
import unittest

MOD=1<<32
NONE=(1<<64)-1
RATE=90000
CAP=128

@dataclass(frozen=True)
class Mapping:
    epoch:int
    ssrc:int
    version:int
    tick:int
    ref:int
    domain:str

@dataclass(frozen=True)
class Packet:
    epoch:int
    ssrc:int
    seq:int
    tick:int
    pts:int
    marker:bool
    ref:int
    duration:int
    domain:str
    mapping:Mapping

def project(m,tick):
    if not (0<=m.tick<MOD and 0<=tick<MOD and 0<=m.ref<NONE):
        return None
    diff=(tick-m.tick)%MOD
    if diff>=MOD//2:
        diff-=MOD
    if abs(diff)>10*RATE:
        return None
    delta=abs(diff)*10**9//RATE
    result=m.ref+delta if diff>=0 else m.ref-delta
    return result if 0<=result<NONE else None

@dataclass(frozen=True)
class Tail:
    epoch:int
    ssrc:int
    seq:int
    tick:int
    pts:int
    ref:int
    version:int
    domain:str
    mapping:Mapping

def plan(group, previous, *, trusted, parsed_au, correction_bound):
    """Atomic complete-AU transaction, retain original packet order/payload.
    Latch first packet's *qualified mapping*, not arbitrary metadata order.
    Require every observed reference to match its own qualified mapping.
    Bound each update and adjacent-frame residual using caller policy.
    No future SR needed. Reject, never guess, on ambiguity.
    """
    if not trusted or not parsed_au or previous is None:
        return None
    if not 1<=len(group)<=CAP or not 0<=correction_bound<10**9:
        return None
    first=group[0]
    key=(first.epoch,first.ssrc,first.tick,first.pts,first.domain)
    if (first.epoch,first.ssrc,first.domain)!=(previous.epoch,previous.ssrc,previous.domain):
        return None
    if not (0<=first.ssrc<MOD and 0<=first.pts<NONE and 0<=previous.pts<first.pts
            and 0<=previous.tick<MOD and 0<=previous.seq<65536 and 0<=previous.ref<NONE):
        return None
    step=(first.tick-previous.tick)%MOD
    if not 0<step<=RATE*2 or (first.seq-previous.seq)%65536!=1:
        return None
    latched=project(first.mapping,first.tick)
    if latched is None or latched<=previous.ref:
        return None
    if abs((latched-previous.ref)-step*10**9//RATE)>correction_bound:
        return None
    last_version=previous.version
    last_mapping=previous.mapping
    if (last_mapping.epoch,last_mapping.ssrc,last_mapping.domain,last_mapping.version)!=(previous.epoch,previous.ssrc,previous.domain,previous.version):
        return None
    for i,p in enumerate(group):
        m=p.mapping
        if ((p.epoch,p.ssrc,p.tick,p.pts,p.domain)!=key or
            (m.epoch,m.ssrc,m.domain)!=(p.epoch,p.ssrc,p.domain) or
            not 0<=p.seq<65536 or not 0<=p.ref<NONE or
            not 0<=p.duration<=NONE or p.duration!=first.duration or
            p.marker!=(i==len(group)-1) or
            (i and (p.seq-group[i-1].seq)%65536!=1) or
            m.version<last_version or m.version<=0):
            return None
        if last_mapping is not None and m.version==last_version and m!=last_mapping:
            return None
        if project(m,p.tick)!=p.ref or abs(p.ref-latched)>correction_bound:
            return None
        last_mapping=m
        last_version=m.version
    tail=Tail(first.epoch,first.ssrc,group[-1].seq,first.tick,first.pts,
              latched,last_version,first.domain,last_mapping)
    return tuple(latched for _ in group),tail

class TestPlan(unittest.TestCase):
    def setUp(self):
        self.a=Mapping(1,7,10,0,10_000_000_000,"fixture")
        self.b=replace(self.a,version=11,ref=self.a.ref+225890)
        self.prev=Tail(1,7,65533,MOD-6000,1,self.a.ref-66_666_667,10,"fixture",self.a)
        self.g=[Packet(1,7,(65534+i)%65536,0,66_666_668,i==4,
                       (self.a if i<2 else self.b).ref,NONE,"fixture",
                       self.a if i<2 else self.b) for i in range(5)]
    def calc(self,**kw):
        args=dict(group=self.g,previous=self.prev,trusted=True,parsed_au=True,
                  correction_bound=500000)
        args.update(kw)
        return plan(**args)
    def test_transition(self):
        values,tail=self.calc()
        self.assertEqual(values,(self.a.ref,)*5)
        self.assertEqual(tail.version,11)
        self.assertEqual(self.g[-1].ref,self.b.ref)
        p=replace(self.g[-1],seq=3,tick=6000,pts=133333335,
                  ref=project(self.b,6000),marker=True)
        self.assertEqual(self.calc(group=[p],previous=tail)[0],(p.ref,))
        forged=replace(self.b,ref=self.b.ref+1)
        self.assertIsNone(self.calc(group=[replace(p,mapping=forged,ref=project(forged,6000))],previous=tail))
        # Mapping is allowed to update again at a complete next AU.
        c=replace(self.b,version=12,ref=self.b.ref-300000)
        p=replace(p,mapping=c,ref=project(c,6000))
        self.assertEqual(self.calc(group=[p],previous=tail)[0],(p.ref,))
    def test_reject(self):
        def at(i,**kw):
            return self.g[:i]+[replace(self.g[i],**kw)]+self.g[i+1:]
        cases=[
            dict(trusted=False),dict(parsed_au=False),dict(previous=None),
            dict(group=[]),dict(group=self.g[:-1]),dict(group=self.g[1:]),
            dict(group=at(2,seq=5)),dict(group=at(2,tick=1)),
            dict(group=at(2,pts=1)),dict(group=at(2,ssrc=8)),
            dict(group=at(2,epoch=2)),dict(group=at(2,marker=True)),
            dict(group=at(2,domain="other")),dict(group=at(2,duration=1)),
            dict(group=at(2,ref=NONE)),dict(group=at(2,ref=self.b.ref+1)),
            dict(group=at(2,mapping=replace(self.b,epoch=2))),
            dict(group=at(3,mapping=self.a,ref=self.a.ref)),
            dict(group=at(3,mapping=replace(self.b,ref=self.b.ref+1),ref=self.b.ref+1)),
            dict(correction_bound=225889),dict(correction_bound=-1),
            dict(previous=replace(self.prev,ref=self.a.ref)),
            dict(previous=replace(self.prev,tick=1)),
            dict(previous=replace(self.prev,version=12)),
            dict(previous=replace(self.prev,epoch=2)),
            dict(previous=replace(self.prev,seq=65532)),
            dict(previous=replace(self.prev,domain="other")),
            dict(previous=replace(self.prev,pts=self.g[0].pts)),
        ]
        for i,kw in enumerate(cases):
            with self.subTest(case=i):
                self.assertIsNone(self.calc(**kw))
        print("C545D_AU_LATCH_REJECT_PASS,cases="+str(len(cases)))
if __name__=="__main__":
    unittest.main()
