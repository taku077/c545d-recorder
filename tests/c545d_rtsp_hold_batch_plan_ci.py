"""CI-only bounded video batch plan from actual RTSP held-marker evidence.

Input is receiver evidence only; no source fault flag or oracle in selection.
A plan is never authorization to publish. Audio, complete AU packet
integrity, physical common-clock evidence and actual output are separate.
"""
import json
from pathlib import Path
import unittest
from c545d_source_latency_correlation_ci import project_sr
from c545d_sr_continuity_candidate_ci import candidate, GATE, MASK

def plan(held, markers, reports):
    if len(held)!=150 or len(markers)>512 or len(reports)>32:
        return None
    plans={}
    for track in (0,1):
        h=sorted((r for r in held if r[0]==track),key=lambda r:r[1])
        if [r[1] for r in h]!=list(range(45,120)):
            return None
        m=sorted((r for r in markers if r[0]==track),key=lambda r:r[5])
        if len({r[5] for r in m})!=len(m) or len({r[1:4] for r in m})!=len(m):
            return None
        sr=[r for r in reports if r[0]==track]
        if not 1<=len(sr)<=32 or len(set(sr))!=len(sr):
            return None
        if len({r[1] for r in sr})!=1 or any(r[4]!=0 for r in sr):
            return None
        for a,b in zip(sr,sr[1:]):
            if not 0<((b[2]-a[2])&MASK)<=900000 or not a[3]<b[3]:
                return None
        by_pts={r[5]:i for i,r in enumerate(m)}
        active=None
        suspect=None
        affected=[]
        observed=[]
        prior_index=None
        for _,row,pts,n,lo,hi in h:
            if not 1==n or not 0<lo==hi<2**63 or pts not in by_pts:
                return None # mixed AU handled separately; not this boundary plan
            idx=by_pts[pts]
            marker=m[idx]
            _,ssrc,tick,seq,ref,_=marker
            if ref!=lo or ssrc!=sr[0][1] or not 0<=tick<=MASK or not 0<=seq<=65535:
                return None
            if prior_index is not None:
                prev=m[prior_index]
                if idx!=prior_index+1 or ((tick-prev[2])&MASK)!=6000 or not 1<=((seq-prev[3])&65535)<=128:
                    return None
                if not 0<pts-prev[5]<100_000_000:
                    return None
            prior_index=idx
            matches=[j for j,r in enumerate(sr) if project_sr(r[3],tick,r[2])==ref]
            if len(matches)!=1:
                return None
            generation=matches[0]
            observed.append(generation)
            if active is None:
                active=generation
            if suspect is None and generation!=active:
                if generation!=active+1 or idx<3:
                    return None
                old_ref=project_sr(sr[active][3],tick,sr[active][2])
                if old_ref is None:
                    return None
                if abs(ref-old_ref)>GATE:
                    history=[(r[1],r[2],r[3],r[4]) for r in m[idx-3:idx]]
                    # Existing one-boundary provisional selector; do not use
                    # future SRs to justify a past selection.
                    past=[(r[4],r[1],r[2],r[3]) for r in sr[:generation+1]]
                    if candidate(history,(ssrc,tick,seq),past,(old_ref,ref))!=old_ref:
                        return None
                    suspect=generation
                else:
                    active=generation
            if suspect is not None:
                if generation!=suspect:
                    # Do not silently adopt a subsequent SR or a second
                    # transition. Separate recovery decision required.
                    return None
                old_ref=project_sr(sr[active][3],tick,sr[active][2])
                if old_ref is None or abs(ref-old_ref)<=GATE:
                    return None
                affected.append((row,ssrc,tick,seq,pts,ref,old_ref))
        plans[track]={"generations":observed,"affected":affected,
                      "recovery_observed":suspect is not None and suspect+1<len(sr),
                      "publication":False}
    return plans

def load():
    raw=json.loads((Path(__file__).parent/"fixtures/c545d_rtsp_hold_boundary_46618289794.json").read_text())
    return tuple([tuple(map(int,row)) for row in raw[key]] for key in ("held","markers","sr"))

class Tests(unittest.TestCase):
    def test_actual_batch(self):
        result=plan(*load())
        self.assertIsNotNone(result)
        left,right=result[0],result[1]
        self.assertEqual(left["generations"],[0]*23+[1]*46+[2]*6)
        self.assertEqual(right["generations"],[0]*52+[1]*23)
        self.assertEqual(len(left["affected"]),0)
        self.assertEqual([r[0] for r in right["affected"]],list(range(97,120)))
        self.assertEqual(right["affected"][0][2:4],(3206716559,25919))
        self.assertEqual(right["affected"][0][5]-right["affected"][0][6],1402002)
        self.assertTrue(all(abs(r[5]-r[6]-1402002)<=1 for r in right["affected"]))
        self.assertFalse(right["recovery_observed"])
        self.assertFalse(right["publication"])
        print("C545D_HOLD_BATCH_PLAN,video_rows=150,affected_right=23,first_row=97,last_row=119,recovery_observed=0,publication=0")

    def test_missing_or_corrupt(self):
        h,m,s=load()
        for bad in [(h[:-1],m,s),(h+[h[0]],m,s),(h,m+[m[0]],s),
                    (h,m,s+[s[-1]]),(h,m,s[:-1])]:
            self.assertIsNone(plan(*bad))
        target=next(i for i,r in enumerate(h) if r[:2]==(1,97))
        bad=h.copy()
        row=list(bad[target]);row[4]+=1;row[5]+=1;bad[target]=tuple(row)
        self.assertIsNone(plan(bad,m,s))
        bad=h.copy()
        row=list(bad[target]);row[3]=2;bad[target]=tuple(row)
        self.assertIsNone(plan(bad,m,s))

if __name__=="__main__":
    unittest.main()
