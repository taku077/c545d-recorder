"""Private MP4 grid audit: actual pre-encoder barcodes vs decoded file.
500us reference timing and 15fps presentation quantization are distinct.
"""
import sys
import unittest
from c545d_source_latency_correlation_ci import rows

def grid(n):
    return n*10**9//15

def assess(worker, reader, n=120):
    source=list(rows(worker,"C545D_PRIVATE_GRID_INPUT",
        ("track","row","id","mapped_ns","slot","grid_ns")))
    out=list(rows(reader,"C545D_FULL_VIDEO",
        ("pts_ns","left_valid","left","right_valid","right","left_bright","right_bright")))
    if len(source)!=2*n or not out:
        raise ValueError("coverage")
    slots={}
    for t,i,v,m,k,g in source:
        if t not in (0,1) or not 0<=i<n or not 0<=v<512 or not 0<=m<10**10:
            raise ValueError("input identity")
        if k!=(m*15+500000000)//10**9 or g!=grid(k) or abs(g-m)>33333334 or (t,i) in slots:
            raise ValueError("input grid")
        slots[t,i]=(v,k,g,m)
    output={}
    for pts,lv,l,rv,r,lb,rb in out:
        k=(pts*15+500000000)//10**9
        if pts<0 or abs(pts-grid(k))>1 or k in output or lv not in (0,1) or rv not in (0,1):
            raise ValueError("output grid")
        output[k]=((lv,l),(rv,r))
    result=[]
    for t in (0,1):
        a=[slots[t,i] for i in range(n)]
        for p,q in zip(a,a[1:]):
            if q[1]!=p[1]+1 or (q[0]-p[0])%512!=1:
                raise ValueError("input continuity")
        missing=wrong=0
        for v,k,_,_ in a:
            if k not in output:missing+=1
            elif output[k][t]!=(1,v):wrong+=1
        before=after=0
        for k,pair in output.items():
            if pair[t][0] and k<a[0][1]:before+=1
            if pair[t][0] and k>a[-1][1]:after+=1
        c=dict(rows=n,matched=n-missing-wrong,missing=missing,wrong=wrong,
               before_valid=before,after_valid=after,max_quantization_ns=max(abs(g-m) for v,k,g,m in a))
        result.append(c)
    return result

class Tests(unittest.TestCase):
    def test_grid(self):
        s=[];o=[]
        for t in (0,1):
            for i in range(2):
                k=i+2;g=grid(k)
                s.append(f"C545D_PRIVATE_GRID_INPUT,track={t},row={i},id={i},mapped_ns={g+100},slot={k},grid_ns={g}")
        for i in range(2):
            o.append(f"C545D_FULL_VIDEO,pts_ns={grid(i+2)},left_valid=1,left={i},right_valid=1,right={i},left_bright=0,right_bright=0")
        self.assertTrue(all(c["matched"]==2 for c in assess(s,o,2)))
        self.assertEqual(assess(s,o[:1],2)[0]["missing"],1)
        self.assertEqual(assess(s,[o[0],o[1].replace("right=1","right=0")],2)[1]["wrong"],1)
        with self.assertRaises(ValueError):assess(s,o+[o[0]],2)
        with self.assertRaises(ValueError):assess(s+[s[0]],o,2)

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:
        unittest.main(argv=[sys.argv[0]])
    else:
        with open(sys.argv[1],encoding="utf-8-sig") as f:s=f.readlines()
        with open(sys.argv[2],encoding="utf-8-sig") as f:o=f.readlines()
        a=assess(s,o)
        for k,c in enumerate(a):
            print(f"C545D_PRIVATE_GRID_RESULT,track={k},"+",".join(f"{key}={v}" for key,v in c.items()))
        if not all(c["matched"]==120 and c["before_valid"]==0 for c in a):
            raise SystemExit("PRIVATE_GRID_CONTENT_FAIL")
        print("C545D_PRIVATE_GRID_PASS,matched=240,physical_sync_proof=0,publication=0")
