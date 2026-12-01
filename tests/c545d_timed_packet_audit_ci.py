"""Read bounded private synthetic RTP/RTCP bytes, never print payload."""
import collections
import hashlib
import pathlib
import struct
import sys

def load_capture(path):
    raw=pathlib.Path(path).read_bytes()
    if len(raw)>32*1024*1024+32768*16+8 or raw[:8]!=b"C54PKT01":
        raise ValueError("capture framing")
    rows=[]
    p=8
    while p<len(raw):
        if len(raw)-p<16: raise ValueError("truncated header")
        ns,n,track,session,rtcp,reserved=struct.unpack_from("<QIBBBB",raw,p)
        p+=16
        if not 0<n<=65536 or p+n>len(raw) or track>1 or session>1 or rtcp>1 or reserved or ns>25_000_000_000:
            raise ValueError("record bound")
        b=raw[p:p+n];p+=n
        rows.append((ns,track,session,rtcp,b))
    if not rows or len(rows)>32768: raise ValueError("row count")
    rows.sort(key=lambda r:r[0])
    return raw, rows

def assess(path):
    raw, rows=load_capture(path)
    streams=collections.defaultdict(list)
    reports=collections.defaultdict(list)
    for ns,t,s,r,b in rows:
        if r:
            p=0
            while p<len(b):
                if len(b)-p<4 or b[p]>>6!=2: raise ValueError("RTCP header")
                n=(int.from_bytes(b[p+2:p+4],"big")+1)*4
                if p+n>len(b): raise ValueError("RTCP length")
                if b[p+1]==200:
                    if n<28: raise ValueError("SR length")
                    ssrc,ntp,tick=struct.unpack_from(">IQI",b,p+4)
                    if not ntp: raise ValueError("zero SR")
                    reports[t,s,ssrc].append((ns,ntp,tick))
                p+=n
        else:
            if len(b)<12 or b[0]>>6!=2: raise ValueError("RTP header")
            seq,tick,ssrc=struct.unpack_from(">HII",b,2)
            hdr=12+4*(b[0]&15)
            if hdr>len(b): raise ValueError("RTP CSRC")
            if b[0]&16:
                if hdr+4>len(b): raise ValueError("RTP extension")
                hdr+=4+4*int.from_bytes(b[hdr+2:hdr+4],"big")
            pad=b[-1] if b[0]&32 else 0
            if hdr+pad>=len(b) or (b[0]&32 and pad==0): raise ValueError("RTP payload")
            streams[t,s,ssrc].append((ns,seq,tick,len(b),bool(b[1]&128),b[1]&127))
    if {(t,s) for t,s,ssrc in streams}!={(0,0),(0,1),(1,0),(1,1)} or len(streams)!=4:
        raise ValueError("session coverage")
    selected=set()
    for k,a in sorted(streams.items()):
        if len(a)<100 or len(reports[k])<2: raise ValueError("RTP/SR coverage")
        sr=reports[k]
        rate=90000 if a[0][5]==96 else 8000 if a[0][5]==8 else 0
        if not rate or any(x[5]!=a[0][5] for x in a): raise ValueError("payload type")
        if k[0]==0 or rate==90000: selected.add(k)
        gaps=sum((q[1]-p[1])%65536!=1 for p,q in zip(a,a[1:]))
        # Actual probe-clock wait to the next matching SR, irrespective of its validity.
        i=0;wait=[];missing=0
        for ns,seq,tick,n,marker,pt in a:
            while i<len(sr) and sr[i][0]<ns:i+=1
            if i==len(sr):missing+=1
            else:wait.append(sr[i][0]-ns)
        print(f"C545D_PACKET_STREAM,source={k[0]},session={k[1]},rate={rate},packets={len(a)},sr={len(sr)},sequence_edges_nonunit={gaps},next_sr_wait_max_ns={max(wait,default=0)},next_sr_missing={missing},publication=0")
    if len(selected)!=3: raise ValueError("recording track coverage")
    # Upper census of bytes arriving in rolling time windows for selected three tracks.
    # This is packet-byte occupancy, NOT GstBuffer allocation or a safe playout bound.
    for seconds in (1,3,5,10):
        q=collections.deque();used=peak=peak_rows=0
        for ns,t,s,r,b in rows:
            if r or not any(k[:2]==(t,s) for k in selected):continue
            while q and q[0][0]<=ns-seconds*10**9:used-=q.popleft()[1]
            q.append((ns,len(b)));used+=len(b);peak=max(peak,used);peak_rows=max(peak_rows,len(q))
        print(f"C545D_PACKET_WINDOW,seconds={seconds},peak_wire_bytes={peak},peak_packets={peak_rows},allocation_bound=0,publication=0")
    print(f"C545D_PACKET_CAPTURE_AUDIT_PASS,rows={len(rows)},sha256={hashlib.sha256(raw).hexdigest()},tracks=3,packet_bytes_only=1,playout_proven=0,publication=0")
if __name__=="__main__":
    assess(sys.argv[1])
