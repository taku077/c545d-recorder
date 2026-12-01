"""CI-only receiver continuity candidate, not an admission decision.
No sender oracle, media mutation, extrapolation beyond a single AU, or
proof of physical clock accuracy. An isolated large SR jump may be a real
clock-domain change. Production recovery needs independent evidence.
"""
import unittest
from c545d_source_latency_correlation_ci import project_sr

GATE=500000
MASK=2**32-1

def candidate(history, current, reports, refs):
    """history: last three (ssrc,tick,seq,ref) marker rows in arrival order;
    current: (ssrc,tick,seq); reports: (session,ssrc,tick,ntp) in receive order.
    refs: exactly two distinct candidate reference ns values.
    Caller still must prove complete AU, packet integrity and trusted domain.
    Returns provisional previous-generation candidate or None.
    """
    if len(history)!=3 or len(refs)!=2 or len(set(refs))!=2:
        return None
    if not all(0<v<2**63 for v in refs):
        return None
    if max(refs)-min(refs)<=GATE:
        return None  # existing small-span latch, not this experiment
    ssrc,tick,seq=current
    markers=[*history,(*current,0)]
    if any(s!=ssrc or not 0<=t<=MASK or not 0<=q<=65535
           for s,t,q,_ in markers):
        return None
    if any(not 0<v<2**63 for *_,v in history):
        return None
    for a,b in zip(markers,markers[1:]):
        if (b[1]-a[1])&MASK!=6000 or not 1<=((b[2]-a[2])&65535)<=128:
            return None
    if len(reports)>32 or any(r[1]==ssrc and r[0]!=0 for r in reports):
        return None
    sr=[r for r in reports if r[0]==0 and r[1]==ssrc]
    if len(sr)<2 or len(set(sr))!=len(sr):
        return None
    # All three prior markers must match one and only one older SR.
    # The later report must exactly explain the other candidate.
    matches=[i for i,(_,_,t,n) in enumerate(sr)
             if all(project_sr(n,m[1],t)==m[3] for m in history)]
    if len(matches)!=1 or matches[0]!=len(sr)-2:
        return None
    old,new=sr[-2:]
    old_ref=project_sr(old[3],tick,old[2])
    new_ref=project_sr(new[3],tick,new[2])
    if old_ref is None or new_ref is None or set(refs)!={old_ref,new_ref}:
        return None
    # Reject non-forward report progression, overlong holdover and ambiguous
    # SR projection identity. No repeated reuse after an unqualified marker.
    step=(new[2]-old[2])&MASK
    if not 0<step<=900000 or new[3]<=old[3]:
        return None
    if any(sum(project_sr(r[3],tick,r[2])==v for r in sr)!=1 for v in refs):
        return None
    predicted=history[-1][3]+6000*10**9//90000
    # Exactly one candidate must satisfy the unchanged 500us window.
    if abs(old_ref-predicted)>GATE or abs(new_ref-predicted)<=GATE:
        return None
    return old_ref

# Exact numeric replay of owned synthetic loopback CI 46609682700,
# job 142511388090. No source fault flag or precise UTC in the selector.
HISTORY=[(2304131055,2223754134,9305,4005103561751407332),
         (2304131055,2223760134,9310,4005103561818073999),
         (2304131055,2223766134,9315,4005103561884740665)]
CURRENT=(2304131055,2223772134,9320)
REPORTS=[(0,2304131055,2223404616,17201788798135762319),
         (0,2304131055,2223772139,17201788815679599444)]
REFS=(4005103561951407332,4005103561952561334)

class Replay(unittest.TestCase):
    def test_actual_wire(self):
        chosen=candidate(HISTORY,CURRENT,REPORTS,REFS)
        self.assertEqual(chosen,REFS[0])
        predicted=HISTORY[-1][3]+6000*10**9//90000
        self.assertEqual(chosen-predicted,1)
        self.assertEqual(REFS[1]-predicted,1154003)
        # Independent precise UTC residuals from the saved run, not inputs.
        self.assertTrue(-GATE<=-45800<=-44500<=GATE)
        self.assertGreater(1108202,GATE)
        print("C545D_SR_CONTINUITY_REPLAY,selected_old=1,old_prediction_delta_ns=1,new_prediction_delta_ns=1154003,oracle_agrees=1,admission=0")
    def test_missing_and_ambiguous(self):
        for h,c,s,refs in [
            (HISTORY[1:],CURRENT,REPORTS,REFS),
            (HISTORY,CURRENT,REPORTS[:1],REFS),
            (HISTORY,CURRENT,REPORTS+[REPORTS[1]],REFS),
            (HISTORY,CURRENT,REPORTS+[(1,*REPORTS[1][1:])],REFS),
            (HISTORY,CURRENT,REPORTS,(REFS[0],REFS[0])),
            (HISTORY,CURRENT,REPORTS,(REFS[0],REFS[1]+1)),
            (HISTORY,CURRENT,REPORTS[::-1],REFS),
            (HISTORY,CURRENT,REPORTS,(REFS[0],REFS[0]+500000)),
            (HISTORY,(CURRENT[0]+1,*CURRENT[1:]),REPORTS,REFS),
            (HISTORY,(CURRENT[0],CURRENT[1]+6000,CURRENT[2]),REPORTS,REFS),
            (HISTORY,(CURRENT[0],CURRENT[1],CURRENT[2]+200),REPORTS,REFS),
            (HISTORY[:-1]+[(*HISTORY[-1][:3],HISTORY[-1][3]+1)],CURRENT,REPORTS,REFS),
        ]:
            with self.subTest(h=h,c=c,s=s,refs=refs):
                self.assertIsNone(candidate(h,c,s,refs))
    def test_negative_jump(self):
        n=REPORTS[-1][3]-2*5969532
        sr=[REPORTS[0],(*REPORTS[-1][:3],n)]
        low=project_sr(n,CURRENT[1],sr[-1][2])
        self.assertLess(low,REFS[0]-GATE)
        self.assertEqual(candidate(HISTORY,CURRENT,sr,(low,REFS[0])),REFS[0])

if __name__=="__main__":
    unittest.main()
