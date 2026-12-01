"""CI-only numeric quarantine model for a mixed large SR transition.

Never writes media, never authorizes live release. A later SR consistent
with the old projection establishes only relative continuity. Independent
common-clock evidence for every pending row is required even to classify
the model as externally qualified. Production buffering and cross-track
atomic admission are not implemented here.
"""
import unittest
from c545d_sr_continuity_candidate_ci import (
    candidate, HISTORY, CURRENT, REPORTS, REFS, GATE, MASK, project_sr
)

MAX_NS=5_000_000_000
MAX_ROWS=75
MAX_BYTES=32*1024*1024

class Quarantine:
    def __init__(self):
        self.state="idle"
        self.pending=[]
        self.bytes=0
        self.started=None
        self.last_now=None
        self.old=None
        self.suspect=None
        self.last=None

    def stop(self):
        self.pending.clear()
        self.bytes=0
        self.state="stop"
        return self.state

    def _append(self, marker, projected, observed, now, size):
        if (self.last_now is not None and now<self.last_now or
            now-self.started>=MAX_NS or len(self.pending)>=MAX_ROWS or
            not 0<size<=MAX_BYTES-self.bytes):
            return self.stop()
        if not 0<projected<2**63 or not 0<observed<2**63:
            return self.stop()
        self.pending.append((marker,projected,observed))
        self.bytes+=size
        self.last=marker
        self.last_now=now
        return self.state

    def begin(self, history, current, reports, refs, now, size, integrity):
        if self.state!="idle" or not integrity or not 0<=now<2**63:
            return self.stop()
        value=candidate(history,current,reports,refs)
        if value is None:
            return self.stop()
        relevant=[r for r in reports if r[0]==0 and r[1]==current[0]]
        self.old,self.suspect=relevant[-2:]
        self.started=now
        self.state="holding"
        return self._append(current,value,max(refs) if value==min(refs) else min(refs),now,size)

    def observe(self, marker, ref, now, size, integrity, report):
        if self.state!="holding" or not integrity or report!=self.suspect:
            return self.stop()
        if (marker[0]!=self.last[0] or
            not 0<=marker[1]<=MASK or not 0<=marker[2]<=65535 or
            (marker[1]-self.last[1])&MASK!=6000 or
            not 1<=((marker[2]-self.last[2])&65535)<=128):
            return self.stop()
        old=project_sr(self.old[3],marker[1],self.old[2])
        suspect=project_sr(self.suspect[3],marker[1],self.suspect[2])
        if old is None or suspect is None or ref!=suspect:
            return self.stop()
        return self._append(marker,old,ref,now,size)

    def resolve(self, recovery, now, external=None):
        # A new report cannot retroactively prove absolute clock accuracy.
        # A per-row independent *interval* must wholly satisfy the gate.
        if self.state!="holding" or now<self.last_now or now-self.started>=MAX_NS:
            return self.stop()
        if recovery[:2]!=self.old[:2] or recovery in (self.old,self.suspect):
            return self.stop()
        delta=(recovery[2]-self.suspect[2])&MASK
        if not 0<delta<=900000 or recovery[3]<=self.suspect[3]:
            return self.stop()
        for marker,old,_ in self.pending:
            new=project_sr(recovery[3],marker[1],recovery[2])
            if new is None or abs(new-old)>GATE:
                return self.stop()
        if external is None:
            # Do not release or re-enter holding after resolution.
            self.pending.clear()
            self.bytes=0
            self.state="relative_only"
            return self.state
        if set(external)!={m for m,_,_ in self.pending}:
            return self.stop()
        for marker,old,_ in self.pending:
            lo,hi=external[marker]
            if not 0<lo<=hi<2**63 or max(abs(old-lo),abs(old-hi))>GATE:
                return self.stop()
        self.pending.clear()
        self.bytes=0
        self.state="externally_qualified_model"
        return self.state

def recovery_report(offset=0):
    # Construct a later SR from the exact saved older generation, rounded
    # to NTP fixed point. This recovery is simulated, not captured.
    tick=(CURRENT[1]+450000)&MASK
    old=REPORTS[0]
    ns=project_sr(old[3],tick,old[2])+offset
    ntp=(ns*2**32+500000000)//10**9
    return (0,CURRENT[0],tick,ntp)

class Tests(unittest.TestCase):
    def start(self):
        q=Quarantine()
        self.assertEqual(q.begin(HISTORY,CURRENT,REPORTS,REFS,0,1000,True),"holding")
        return q

    def next(self,q,now=66_666_667,size=1000,integrity=True):
        marker=(q.last[0],(q.last[1]+6000)&MASK,(q.last[2]+5)&65535)
        suspect=q.suspect
        ref=project_sr(suspect[3],marker[1],suspect[2])
        return q.observe(marker,ref,now,size,integrity,suspect)

    def test_actual_start_and_relative_recovery(self):
        q=self.start()
        self.assertEqual(q.pending[0][1],REFS[0])
        self.assertEqual(self.next(q),"holding")
        self.assertEqual(q.resolve(recovery_report(),4_000_000_000),"relative_only")
        self.assertEqual(q.pending,[])
        self.assertEqual(q.bytes,0)
        self.assertEqual(q.begin(HISTORY,CURRENT,REPORTS,REFS,0,1,True),"stop")

    def test_external_complete_and_bounded(self):
        q=self.start()
        self.next(q)
        external={m:(v-100,v+100) for m,v,_ in q.pending}
        self.assertEqual(q.resolve(recovery_report(),4_000_000_000,external),"externally_qualified_model")
        for case in ("missing","wide","offset","inverted"):
            q=self.start()
            m,v,_=q.pending[0]
            evidence={"missing":{}, "wide":{m:(v-500001,v+1)},
                      "offset":{m:(v+500001,v+500002)},
                      "inverted":{m:(v+1,v)}}[case]
            self.assertEqual(q.resolve(recovery_report(),4_000_000_000,evidence),"stop")

    def test_persistent_clock_change(self):
        q=self.start()
        self.assertEqual(q.resolve(recovery_report(1_154_002),4_000_000_000),"stop")
        self.assertEqual(q.pending,[])

    def test_limits_and_corruption(self):
        for now,size,integrity in [(MAX_NS,1,True),(1,MAX_BYTES,True),
                                  (1,1,False),(-1,1,True)]:
            q=self.start()
            self.assertEqual(self.next(q,now,size,integrity),"stop")
            self.assertEqual(q.bytes,0)
        q=self.start()
        q.last_now=MAX_NS-1
        self.assertEqual(q.resolve(recovery_report(),MAX_NS),"stop")
        q=self.start()
        # Force the row ceiling without assuming a particular SR age.
        q.pending*=MAX_ROWS
        self.assertEqual(self.next(q),"stop")

    def test_invalid_recovery(self):
        for report in (REPORTS[0],REPORTS[1],(1,*recovery_report()[1:]),
                       (0,CURRENT[0]+1,*recovery_report()[2:])):
            q=self.start()
            self.assertEqual(q.resolve(report,1_000_000_000),"stop")

if __name__=="__main__":
    unittest.main()
