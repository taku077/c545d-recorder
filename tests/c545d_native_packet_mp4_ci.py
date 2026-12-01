"""Same capture, same SDK, native MP4 readback; diagnostic schedules only."""
import hashlib
import pathlib
import struct
import subprocess
import sys
from c545d_shared_sync_content_ci import assess
from c545d_source_latency_correlation_ci import rows
from collections import Counter

def invoke(args):
    p=subprocess.run([str(x) for x in args],capture_output=True,text=True,timeout=180)
    if p.returncode:
        for line in p.stdout.splitlines():
            if line.startswith(("C545D_NATIVE_MUX","C545D_FULL_CONTENT")): print(line)
        raise ValueError("native worker failed")
    return p.stdout.splitlines()

def identity(path):
    b=path.read_bytes()
    if b[:8]!=b"C54DEC01" or len(b)>3*1024*1024:raise ValueError("schedule framing")
    h=hashlib.sha256();i=8;count=total=0
    while i<len(b):
        if i+12>len(b):raise ValueError("schedule header")
        n=struct.unpack_from("<I",b,i+8)[0]
        if not 12<=n<=65536 or i+12+n>len(b):raise ValueError("schedule payload")
        h.update(b[i+8:i+12+n]);count+=1;total+=n;i+=12+n
    return count,total,h.hexdigest()

def full_window(source,decoded,arm):
    truth={}
    for t,i,m,offset,pts in rows(source,"C545D_FRAME_SOURCE",("track","id","marker","offset_ns","pts_ns")):
        if t not in (0,1) or not t*512<=i<t*512+512:raise ValueError("source ID")
        key=(t,i-t*512)
        if key in truth:raise ValueError("source duplicate")
        truth[key]=offset
    frames=list(rows(decoded,"C545D_FULL_VIDEO",("pts_ns","left_valid","left","right_valid","right","left_bright","right_bright")))
    if not frames or len(frames)>=512:raise ValueError("finite nonwrapping window")
    seen=[Counter(),Counter()]
    invalid=[[],[]];unknown=[0,0];last=[None,None]
    paired=outside=max_skew=0
    previous=-1
    for index,(pts,lv,l,rv,r,lb,rb) in enumerate(frames):
        if pts<=previous:raise ValueError("output PTS order")
        previous=pts
        valid=(lv,rv);ids=(l,r)
        for t in (0,1):
            if not valid[t]:
                invalid[t].append(index);continue
            ident=ids[t]
            if not 0<=ident<512 or last[t] is not None and ident<last[t]:raise ValueError("barcode order")
            last[t]=ident;seen[t][ident]+=1
            if (t,ident) not in truth:unknown[t]+=1
        if lv and rv and (0,l) in truth and (1,r) in truth:
            diff=abs(truth[0,l]-truth[1,r])
            paired+=1;outside+=int(diff>100000000);max_skew=max(max_skew,diff)
    for t in (0,1):
        # Source fixture starts at ID0; capture is 299 complete marker groups
        # in prior runs, but use observed input unit count supplied by caller.
        bad=invalid[t]
        print(f"C545D_MP4_FULL_WINDOW_TRACK,arm={arm},track={t},rows={len(frames)},unique={len(seen[t])},repeats={sum(seen[t].values())-len(seen[t])},first={min(seen[t],default=-1)},last={max(seen[t],default=-1)},invalid={len(bad)},invalid_first={bad[0] if bad else -1},invalid_last={bad[-1] if bad else -1},invalid_start={sum(i<2 for i in bad)},invalid_end={sum(i>=len(frames)-2 for i in bad)},unknown_truth={unknown[t]},publication=0")
    print(f"C545D_MP4_FULL_WINDOW_SYNC,arm={arm},rows={len(frames)},paired={paired},unpaired={len(frames)-paired},outside_100ms={outside},max_skew_ns={max_skew},publication=0")
    return seen

def main(root,source,mux,reader):
    root=pathlib.Path(root)
    with open(source,encoding="utf-8-sig") as f:s=f.readlines()
    ref=None
    for arm in ("nominal","candidate_diagnostic","aligned_nominal"):
        files=[root/f"decode-{k}-{arm}.bin" for k in range(3)]
        ids=[identity(x) for x in files]
        if ref is not None and ids!=ref:raise ValueError("different input bytes")
        ref=ids
        output=root/f"mux-{arm}.mp4"
        log=invoke([mux,*files,output])
        got={}
        for line in log:
            if line.startswith("C545D_NATIVE_MUX_INPUT,"):
                v=dict(x.split("=",1) for x in line.split(",")[1:])
                k=int(v["track"])
                if k in got or v["ok"]!="1":raise ValueError("input census")
                got[k]=(int(v["packets"]),int(v["bytes"]),v["sha256"])
        if got!=dict(enumerate(ids)) or log.count("C545D_NATIVE_MUX,ok=1,eos=1,publication=0")!=1 or not output.is_file() or not output.stat().st_size:
            raise ValueError("native mux census")
        decoded=invoke([reader,output])
        summary=list(rows(decoded,"C545D_FULL_CONTENT",("track","buffers","valid","invalid","duplicates","skips","reverse","wraps","edges","end_ns")))
        if sorted(x[0] for x in summary)!=[0,1,2]:raise ValueError("readback census")
        for t,n,v,invalid,dup,skip,rev,wrap,edges,end in summary:
            if not n or not v or rev:raise ValueError("readback reverse or empty")
            print(f"C545D_SAME_PACKET_MP4_CONTENT,arm={arm},track={t},buffers={n},valid={v},invalid={invalid},duplicates={dup},skips={skip},reverse={rev},end_ns={end},publication=0")
        full_window(s,decoded,arm)
        result=assess(s,decoded)
        print("C545D_SAME_PACKET_MP4_SYNC,arm="+arm+","+",".join(f"{k}={v}" for k,v in result.items())+",same_packets=1,same_sdk=1,physical_sync_proof=0,publication=0")
        output.unlink()
    print("C545D_SAME_PACKET_MP4_COMPARE_PASS,arms=3,identity=1,eos=1,decode=1,offline_fallback=1,stock_equivalent=0,live_policy=0,publication=0")

if __name__=="__main__":main(*sys.argv[1:])
