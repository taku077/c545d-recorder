"""CI-only replay of identical captured packet bytes on recorded probe timeline.
No wall-clock playback, decoder, output publication or proof of physical time.
Use sender logs only for scoring after admission, never for timestamp selection.
"""
import collections
import hashlib
import struct
import sys
from c545d_timed_packet_audit_ci import load_capture
from c545d_source_latency_correlation_ci import rows, unique, KEY
from c545d_rtsp_epoch_audio_oracle_ci import hashed

NS=10**9
MOD=2**32
MAX_SPAN=10
MAX_BYTES=2*1024*1024
MAX_PACKETS=4096
# All time calculations are integer; no NTP float conversion.
def delta(a,b): return (a-b)%MOD
def ntp_ns(n): return n*NS//MOD

def events(capture):
    raw, records=load_capture(capture)
    out=[]
    selected={}
    # Identify the fixed synthetic source's H264 / PCMA streams by payload type.
    for at,t,s,rtcp,b in records:
        if rtcp: continue
        seq,tick,ssrc=struct.unpack_from(">HII",b,2)
        pt=b[1]&127
        if pt not in (8,96): raise ValueError("payload type")
        if t==1 and pt==8: continue
        k=t,s,ssrc
        logical=2 if pt==8 else t
        rate=8000 if pt==8 else 90000
        if k in selected and selected[k]!=(logical,rate): raise ValueError("changed caps")
        selected[k]=logical,rate
    if len(selected)!=3 or sorted(v[0] for v in selected.values())!=[0,1,2]: raise ValueError("track coverage")
    for at,t,s,rtcp,b in records:
        if rtcp:
            p=0
            while p<len(b):
                if len(b)-p<4 or b[p]>>6!=2: raise ValueError("RTCP header")
                n=(int.from_bytes(b[p+2:p+4],"big")+1)*4
                if p+n>len(b):raise ValueError("RTCP length")
                if b[p+1]==200:
                    if n<28:raise ValueError("SR length")
                    ssrc,ntp,tick=struct.unpack_from(">IQI",b,p+4)
                    if (t,s,ssrc) in selected:
                        if not ntp:raise ValueError("zero SR")
                        out.append((at,(t,s,ssrc),True,(tick,ntp_ns(ntp))))
                p+=n
        else:
            seq,tick,ssrc=struct.unpack_from(">HII",b,2)
            k=t,s,ssrc
            if k not in selected:continue
            h=12+4*(b[0]&15)
            if b[0]&16:h+=4+4*int.from_bytes(b[h+2:h+4],"big")
            pad=b[-1] if b[0]&32 else 0
            payload=b[h:len(b)-pad]
            if not payload:raise ValueError("empty payload")
            out.append((at,k,False,(seq,tick,b,bool(b[1]&128),payload)))
    return raw,selected,out,max(r[0] for r in records)

def edge(p,q,rate):
    ticks=delta(q[0],p[0]); elapsed=q[1]-p[1]
    if not 0<ticks<=MAX_SPAN*rate or elapsed<=0:return None
    dev=(elapsed*rate-ticks*NS)*10**6
    return ticks,elapsed,dev,abs(dev)<=250*ticks*NS

def spans(sr,rate,bridge):
    e=[edge(p,q,rate) for p,q in zip(sr,sr[1:])]
    result=[(p,d[0],d[1],"direct") for p,d in zip(sr,e) if d and d[3]]
    if bridge:
        for i in range(2,len(sr)-2):
            l,x,y,r=e[i-2:i+2]
            b=edge(sr[i-1],sr[i+1],rate)
            if not all((l,x,y,r,b)):continue
            if not (l[3] and r[3] and b[3] and not x[3] and not y[3] and x[2]*y[2]<0):continue
            if l[0]+b[0]+r[0]>MAX_SPAN*rate or x[0]+y[0]!=b[0]:continue
            p,q=sr[i-1],sr[i+1]
            dis=max(abs(p[1]+l[1]*b[0]//l[0]-q[1]),abs(q[1]-r[1]*b[0]//r[0]-p[1]))
            residual=abs(sr[i][1]-p[1]-b[1]*x[0]//b[0])
            if dis<=250000 and residual>500000:
                result.append((p,b[0],b[1],"bridge"))
    return result

def mapped(sr,tick,rate,policy):
    if not sr:return None
    if policy=="nominal":
        p=sr[-1];d=delta(tick,p[0])
        if d>=MOD//2:d-=MOD
        if abs(d)>MAX_SPAN*rate:return None
        return p[1]+d*NS//rate,"nominal"
    hits=[(p[1]+elapsed*delta(tick,p[0])//ticks,kind)
          for p,ticks,elapsed,kind in spans(sr,rate,policy=="bridge")
          if delta(tick,p[0])<=ticks]
    if not hits:return None
    if len({v for v,k in hits})!=1:return None
    return hits[0]

class Score:
    def __init__(self,source):
        self.precise={};self.lat={};self.events={};self.mode={}
        for prefix in ("C545D_SOURCE","C545D_AUDIO_SOURCE"):
            self.precise.update(unique([(*r[:4],r[4:]) for r in rows(source,prefix+"_PRECISE_ROW",KEY+("low_ns","high_ns","bracket_ns"))]))
            self.lat.update(unique([(*r[:4],r[4:]) for r in rows(source,prefix+"_CLOCK_LATENCY_JOIN" if prefix=="C545D_SOURCE" else prefix+"_LATENCY_JOIN",KEY+("events","valid","latency_ns"))]))
            self.events.update(unique([(k,i,(v,n)) for k,i,v,n in rows(source,prefix+"_LATENCY_EVENT",("track","index","valid","ns"))]))
            configs=list(rows(source,prefix+"_CLOCK_SETTINGS",("track","valid","managers","bin_send","bin_ntp","session_send","session_ntp")))
            for t in {r[0] for r in configs}:
                a=[r for r in configs if r[0]==t]
                if len(a)==1 and a[0][1:3]==(1,1) and a[0][3]==a[0][5] and a[0][4]==a[0][6]==0 and a[0][5] in (0,1):
                    self.mode[t]=a[0][5]
        self.hash=unique([(*r[:3],(r[3],r[4])) for r in hashed(source,"C545D_AUDIO_SOURCE_PAYLOAD",("ssrc","tick","seq","bytes"))])
    def interval(self,t,ssrc,seq,tick,payload):
        k=t,ssrc,tick,seq
        a=self.precise.get(k);l=self.lat.get(k)
        if a is None or l is None or t not in self.mode:return None
        lo,hi,w=a;e,v,n=l
        if not 0<lo<=hi<2**63 or hi-lo!=w or not 0<=w<=1000000:return None
        if self.mode[t] and (v!=1 or not 0<=n<=NS or self.events.get((t,e))!=(1,n)):return None
        if t==2 and self.hash.get((ssrc,tick,seq))!=(len(payload),hashlib.sha256(payload).hexdigest()):return None
        corr=n if self.mode[t] else 0
        return lo+corr,hi+corr

def replay(selected, timeline, end, score, policy, seconds, cap=MAX_BYTES, packet_cap=MAX_PACKETS):
    queues={k:collections.deque() for k in selected}
    sr={k:[] for k in selected}
    stats={k:collections.Counter() for k in selected}
    incoming={k:hashlib.sha256() for k in selected}
    released={k:hashlib.sha256() for k in selected}
    last={}; used=number=peak=peak_count=0
    def release(k,now,reason,choice=None):
        nonlocal used,number
        at,(seq,tick,b,marker,payload)=queues[k].popleft()
        used-=len(b);number-=1
        released[k].update(struct.pack("<I",len(b)));released[k].update(b)
        c=stats[k];t,rate=selected[k]
        c["released"]+=1
        c["max_wait_ns"]=max(c["max_wait_ns"],now-at)
        unit=marker if t<2 else True
        if unit:c["units"]+=1
        if choice is not None:
            val,kind=choice
            prior=last.get(k)
            if prior and ((tick==prior[0] and val!=prior[1]) or (tick!=prior[0] and val<=prior[1])):
                choice=None;reason="nonmonotonic"
            else:last[k]=(tick,val)
        if choice is None:
            c[reason]+=1
            if unit:c["unmapped_units"]+=1
            return
        c["mapped"]+=1;c[choice[1]]+=1
        if not unit:return
        c["mapped_units"]+=1
        interval=score.interval(t,k[2],seq,tick,payload) if score else None
        if interval is None:c["oracle_missing"]+=1;return
        lo,hi=interval;v=choice[0]
        error=max(abs(v-lo),abs(v-hi))
        c["oracle_joined"]+=1
        c["oracle_outside"]+=int(error>500000)
        c["oracle_max_ns"]=max(c["oracle_max_ns"],error)
    def drain(k,now,expire=False):
        while queues[k]:
            at,p=queues[k][0]
            if expire and at+seconds*NS<now:
                release(k,at+seconds*NS,"timeout")
                continue
            choice=mapped(sr[k],p[1],selected[k][1],policy)
            if choice is not None:release(k,now,"",choice)
            else:break
    for at,k,is_sr,p in timeline:
        for j in queues:drain(j,at,True)
        if is_sr:
            if p not in sr[k]:
                sr[k].append(p)
                if len(sr[k])>32:sr[k].pop(0)
            drain(k,at)
            continue
        b=p[2];incoming[k].update(struct.pack("<I",len(b)));incoming[k].update(b)
        stats[k]["input"]+=1
        # Preserve per-stream order under pressure; unresolved is an audit
        # disposition, NOT permission to publish an untrusted timestamp.
        while number and (used+len(b)>cap or number+1>packet_cap):
            old=min((j for j in queues if queues[j]),key=lambda j:queues[j][0][0])
            release(old,at,"capacity")
        if len(b)>cap:raise ValueError("single packet exceeds bound")
        queues[k].append((at,p));used+=len(b);number+=1
        peak=max(peak,used);peak_count=max(peak_count,number)
        drain(k,at)
        if policy=="nominal":
            while queues[k]:release(k,at,"no_sr")
    for k in queues:
        drain(k,end,True)
        while queues[k]:release(k,end,"eos")
    if used or number or peak>cap or peak_count>packet_cap:raise ValueError("queue bound")
    for k,c in stats.items():
        if c["input"]!=c["released"] or incoming[k].digest()!=released[k].digest():raise ValueError("packet accounting")
        if c["released"]!=sum(c[x] for x in ("mapped","timeout","capacity","eos","no_sr","nonmonotonic")):raise ValueError("disposition")
        if c["units"]!=c["mapped_units"]+c["unmapped_units"] or c["max_wait_ns"]>seconds*NS and policy!="nominal":raise ValueError("unit/deadline")
    return stats,peak,peak_count

def selftest():
    k=(0,0,1);s={k:(0,90000)}
    packet=(1,90000,b"abc",True,b"abc")
    ev=[(0,k,True,(0,10*NS)),(NS,k,False,packet),(2*NS,k,True,(180000,12*NS))]
    r,_,_=replay(s,ev,2*NS,None,"bridge",3)
    assert r[k]["mapped"]==1 and r[k]["max_wait_ns"]==NS
    r,_,_=replay(s,ev,2*NS,None,"bridge",0)
    assert r[k]["timeout"]==1
    r,_,_=replay(s,ev[:2],NS,None,"bridge",3)
    assert r[k]["eos"]==1
    p2=(2,96000,b"def",True,b"def")
    r,peak,_=replay(s,ev[:2]+[(NS+1,k,False,p2)],NS+1,None,"bridge",3,cap=3,packet_cap=1)
    assert peak==3 and r[k]["capacity"]==1 and r[k]["eos"]==1
    print("C545D_PACKET_REPLAY_SELFTEST_PASS,cases=4,publication=0")

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:selftest();raise SystemExit(0)
    raw,selected,timeline,end=events(sys.argv[1])
    with open(sys.argv[2],encoding="utf-8-sig") as f:score=Score(f.readlines())
    digest=hashlib.sha256(raw).hexdigest()
    for policy,seconds in [("nominal",0)]+[(p,s) for s in (3,5,10) for p in ("direct","bridge")]:
        stats,peak,count=replay(selected,timeline,end,score,policy,seconds)
        for k,c in sorted(stats.items(),key=lambda x:selected[x[0]][0]):
            fields=("input","released","mapped","direct","bridge","nominal","timeout","capacity","eos","no_sr","nonmonotonic","units","mapped_units","unmapped_units","oracle_joined","oracle_missing","oracle_outside","oracle_max_ns","max_wait_ns")
            print(f"C545D_PACKET_REPLAY,policy={policy},seconds={seconds},track={selected[k][0]},"+",".join(f"{x}={c[x]}" for x in fields)+",publication=0")
        print(f"C545D_PACKET_REPLAY_QUEUE,policy={policy},seconds={seconds},peak_wire_bytes={peak},peak_packets={count},final_bytes=0,final_packets=0,publication=0")
    print(f"C545D_PACKET_REPLAY_COMPLETE,sha256={digest},policies=7,packet_identity=1,virtual_arrival=1,decoder=0,publication=0")
