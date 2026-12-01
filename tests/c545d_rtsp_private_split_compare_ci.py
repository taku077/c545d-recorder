"""Compare short private MP4 rollover against same encoded single MP4.
No real-hour or physical synchronization claim. No media retained."""
import sys
import re
import unittest
from c545d_source_latency_correlation_ci import rows

def pcm(lines):
    p=[re.fullmatch(r"C545D_FULL_PCM,samples=(\d+),sha256=([0-9a-f]{64})",x.strip())
       for x in lines if x.strip().startswith("C545D_FULL_PCM,")]
    if len(p)!=1 or p[0] is None:
        raise ValueError("PCM evidence")
    return int(p[0][1]),p[0][2]

def audit(single, split, worker=None):
    fields=("pts_ns","left_valid","left","right_valid","right","left_bright","right_bright")
    a=list(rows(single,"C545D_FULL_VIDEO",fields))
    b=list(rows(split,"C545D_FULL_VIDEO",fields))
    if not a or len(a)!=len(b):
        raise ValueError("video count")
    offset=b[0][0]-a[0][0]
    max_error=max(abs(y[0]-x[0]-offset) for x,y in zip(a,b))
    if any(x[1:]!=y[1:] for x,y in zip(a,b)) or max_error>1:
        raise ValueError("video identity or cadence")
    fields=("track","buffers","valid","invalid","duplicates","skips","reverse","wraps","edges","end_ns")
    ac=list(rows(single,"C545D_FULL_CONTENT",fields))
    bc=list(rows(split,"C545D_FULL_CONTENT",fields))
    if [v[0] for v in ac]!=[0,1,2] or [v[0] for v in bc]!=[0,1,2]:
        raise ValueError("content census")
    if any(v[5] or v[6] for v in bc):
        raise ValueError("gap or reverse")
    audio_delta=bc[2][2]-ac[2][2]
    am=list(rows(single,"C545D_FULL_MARK",("track","index","pts_ns")))
    bm=list(rows(split,"C545D_FULL_MARK",("track","index","pts_ns")))
    if not am or [x[:2] for x in am]!=[x[:2] for x in bm]:
        raise ValueError("marker coverage")
    marker_error=max(abs(y[2]-x[2]-offset) for x,y in zip(am,bm))
    print(f"C545D_PRIVATE_SPLIT_COMPARE,video_rows={len(a)},video_identity={len(a)},offset_ns={offset},max_video_cadence_error_ns={max_error},audio_single_samples={ac[2][2]},audio_split_samples={bc[2][2]},audio_sample_delta={audio_delta},max_marker_error_ns={marker_error},publication=0")
    # Diagnostic audio difference is not treated as a pass.
    if offset!=0 or audio_delta!=0 or marker_error>1000000:
        raise ValueError("split timeline or audio differs")
    pa,pb=pcm(single),pcm(split)
    if pa[0]!=ac[2][2] or pb[0]!=bc[2][2] or pa!=pb:
        raise ValueError("decoded PCM differs")
    print(f"C545D_PRIVATE_SPLIT_PCM_PASS,samples={pa[0]},publication=0")
    if worker is not None:
        raw=list(rows(worker,"C545D_PRIVATE_INPUT_AUDIO_MARK",("row","sample","pts_ns")))
        maps=list(rows(worker,"C545D_EPOCH_AUDIO_MAP",("track","row","decoded_pts_ns","reference_ns","mapped_ns","inferred")))
        audio=[v for v in am if v[:2]==(2,0)]
        if len(raw)!=1 or len(audio)!=1 or len(maps)!=200:
            raise ValueError("audio marker coverage")
        i,j,t=raw[0]
        if not 0<=i<200 or not 0<=j<320 or len([v for v in maps if v[0]==2 and v[1]==i and v[4]+j*125000==t])!=1:
            raise ValueError("audio marker mapping")
        print(f"C545D_PRIVATE_AUDIO_ONSET,input_ns={t},single_ns={audio[0][2]},delta_ns={audio[0][2]-t},physical_sync_proof=0,publication=0")
    print("C545D_PRIVATE_SPLIT_COMPARE_PASS,publication=0")

class Tests(unittest.TestCase):
    def test_pcm(self):
        a=["C545D_FULL_PCM,samples=10,sha256="+"a"*64]
        self.assertEqual(pcm(a),(10,"a"*64))
        for bad in ([],a+a,["C545D_FULL_PCM,samples=10,sha256=wrong"]):
            with self.assertRaises(ValueError):pcm(bad)
    def test_compare(self):
        a=["C545D_FULL_VIDEO,pts_ns=0,left_valid=1,left=0,right_valid=1,right=0,left_bright=1,right_bright=1"]
        for k in range(3):
            a.append(f"C545D_FULL_CONTENT,track={k},buffers=1,valid=1,invalid=0,duplicates=0,skips=0,reverse=0,wraps=0,edges=1,end_ns=0")
            a.append(f"C545D_FULL_MARK,track={k},index=0,pts_ns=0")
        a.append("C545D_FULL_PCM,samples=1,sha256="+"a"*64)
        audit(a,a)
        for bad in (a[:-1],a[:-1]+[a[-1].replace("a"*64,"b"*64)],a[:1]+a):
            with self.assertRaises(ValueError):audit(a,bad)

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:
        unittest.main(argv=[sys.argv[0]])
    else:
        with open(sys.argv[1],encoding="utf-8-sig") as f:a=f.readlines()
        with open(sys.argv[2],encoding="utf-8-sig") as f:b=f.readlines()
        with open(sys.argv[3],encoding="utf-8-sig") as f:w=f.readlines()
        audit(a,b,w)
