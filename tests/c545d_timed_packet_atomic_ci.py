"""Atomic video RTP marker-group / PCMA replay, CI-only.
Selection uses only arrived packet/SR events; sender oracle is scoring only.
No physical sync, decoder, real-time queue allocation or publication claim.
"""
import collections
import hashlib
import struct
import sys
from c545d_timed_packet_replay_ci import NS, MOD, edge, delta, mapped, events, Score

CAP=2*1024*1024
COUNT=4096

def signed(a,b):
    d=delta(a,b)
    return d if d<MOD//2 else d-MOD

def boundary(sr,tick,rate,horizon):
    # Require 3 ordered SRs and two consecutive admissible slopes.
    # Extrapolate only outside the whole observed media span, never across
    # an internal rejected interval. Confirm both slopes agree at target.
    if len(sr)<3:return None
    # Reject ambiguous wrap/order; captured sessions are finite and fixed.
    if any(not 0<delta(q[0],p[0])<MOD//2 or q[1]<=p[1] for p,q in zip(sr,sr[1:])):return None
    first,last=sr[0],sr[-1]
    whole=delta(last[0],first[0])
    if whole>=MOD//2:return None
    rel=signed(tick,first[0])
    if rel<0:
        a,b,c=sr[:3];anchor=a;kind="prefix"
    elif rel>whole:
        a,b,c=sr[-3:];anchor=c;kind="suffix"
    else:return None
    x,y=edge(a,b,rate),edge(b,c,rate)
    if not x or not y or not x[3] or not y[3]:return None
    distance=signed(tick,anchor[0])
    if not 0<abs(distance)<=horizon*rate:return None
    v1=anchor[1]+distance*x[1]//x[0]
    v2=anchor[1]+distance*y[1]//y[0]
    nominal=anchor[1]+distance*NS//rate
    if max(abs(v1-v2),abs(v1-nominal),abs(v2-nominal))>250000:return None
    return (v1+v2)//2,kind

def run(selected,timeline,end,score,seconds,horizon,cap=CAP,count=COUNT,on_unit=None):
    pending={k:collections.deque() for k in selected}
    building={}
    sr={k:[] for k in selected}
    totals={k:collections.Counter() for k in selected}
    hashes={k:(hashlib.sha256(),hashlib.sha256()) for k in selected}
    last_seq={};last_map={};poison={}
    used=packets=peak=peak_packets=0
    def finish(k,g,now,choice,reason):
        nonlocal used,packets
        c=totals[k];t,rate=selected[k]
        used-=g["bytes"];packets-=len(g["p"])
        for p in g["p"]:
            hashes[k][1].update(struct.pack("<I",len(p[2]))+p[2])
        c["released_packets"]+=len(g["p"])
        c["max_wait_ns"]=max(c["max_wait_ns"],now-g["at"])
        if not g["complete"]:
            c["incomplete_packets"]+=len(g["p"])
            return
        c["units"]+=1
        if choice is not None:
            v,kind=choice
            prior=last_map.get(k)
            if prior and (signed(g["tick"],prior[0])<=0 or v<=prior[1]):
                choice=None;reason="nonmonotonic"
            else:last_map[k]=(g["tick"],v)
        if on_unit is not None:on_unit(k,g["tick"],choice)
        if choice is None:
            c[reason]+=1
            return
        v,kind=choice
        c["mapped"]+=1;c[kind]+=1
        seq,tick,b,marker,payload=g["p"][-1]
        interval=score.interval(t,k[2],seq,tick,payload) if score else None
        if interval is None:c["oracle_missing"]+=1;return
        lo,hi=interval;err=max(abs(v-lo),abs(v-hi))
        c["oracle_joined"]+=1;c["oracle_outside"]+=int(err>500000)
        c["max_error_ns"]=max(c["max_error_ns"],err)
        if kind in ("prefix","suffix"):
            c["edge_oracle_joined"]+=1
            c["edge_outside"]+=int(err>500000)
            c["edge_max_ns"]=max(c["edge_max_ns"],err)
    def choose(k,g,allow_edge):
        rate=selected[k][1]
        v=mapped(sr[k],g["tick"],rate,"bridge")
        if v is None and allow_edge and horizon:
            v=boundary(sr[k],g["tick"],rate,horizon)
        return v
    def drain(k,now,final=False,before=False):
        q=pending[k]
        while q:
            g=q[0];deadline=g["at"]+seconds*NS
            if before and deadline<now:
                # Evaluate at deadline using ONLY previously received SRs.
                q.popleft();finish(k,g,deadline,choose(k,g,True),"timeout");continue
            if before:break
            v=choose(k,g,final)
            if v is None and not final:break
            q.popleft();finish(k,g,now,v,"eos" if final else "unmapped")
    def partial(k,now):
        g=building.pop(k);g["complete"]=False
        while pending[k]:
            older=pending[k].popleft();finish(k,older,now,choose(k,older,True),"capacity")
        finish(k,g,now,None,"incomplete")
        poison[k]=g["tick"]
    def evict(now):
        # Oldest stream head first; a partial group is never later admitted.
        nonlocal used,packets
        candidates=[(g[0]["at"],k,False) for k,g in pending.items() if g]
        candidates.extend((g["at"],k,True) for k,g in building.items())
        if not candidates:raise ValueError("capacity accounting")
        _,k,is_partial=min(candidates)
        if is_partial:partial(k,now)
        else:
            g=pending[k].popleft();finish(k,g,now,None,"capacity")
    for at,k,is_sr,p in timeline:
        for j in pending:
            drain(j,at,before=True)
            if j in building and building[j]["at"]+seconds*NS<at:
                partial(j,building[j]["at"]+seconds*NS)
        if is_sr:
            if p not in sr[k]:
                sr[k].append(p)
                if len(sr[k])>32:sr[k].pop(0)
            drain(k,at)
            continue
        seq,tick,b,marker,payload=p
        c=totals[k];t,rate=selected[k]
        c["input_packets"]+=1;hashes[k][0].update(struct.pack("<I",len(b))+b)
        if k in last_seq and (seq-last_seq[k])%65536!=1:raise ValueError("sequence gap")
        last_seq[k]=seq
        if k in building and building[k]["tick"]!=tick:
            # Some H264 RTP groups may begin/end mid-AU at capture boundary.
            # Account explicitly, do not call a partial AU a complete frame.
            partial(k,at)
        while used+len(b)>cap or packets+1>count:
            if len(b)>cap or count<1:raise ValueError("single packet cap")
            evict(at)
        g=building.get(k)
        if g is None:
            g={"at":at,"tick":tick,"p":[],"bytes":0,"complete":False}
            building[k]=g
        g["p"].append(p);g["bytes"]+=len(b)
        used+=len(b);packets+=1;peak=max(peak,used);peak_packets=max(peak_packets,packets)
        if t==2 or marker:
            if poison.get(k)==tick:
                partial(k,at)
            else:
                building.pop(k);g["complete"]=True;pending[k].append(g);drain(k,at)
    for k in pending:
        drain(k,end,before=True);drain(k,end,final=True)
        if k in building:partial(k,end)
    if used or packets or peak>cap or peak_packets>count:raise ValueError("queue bounds")
    for k,c in totals.items():
        if c["input_packets"]!=c["released_packets"] or hashes[k][0].digest()!=hashes[k][1].digest():raise ValueError("packet order/accounting")
        if c["units"]!=sum(c[x] for x in ("mapped","timeout","eos","capacity","nonmonotonic","unmapped")):raise ValueError("unit accounting")
        if c["max_wait_ns"]>seconds*NS:raise ValueError("deadline")
    return totals,peak,peak_packets

def selftest():
    sr=[(0,10*NS),(90000,11*NS),(180000,12*NS)]
    assert boundary(sr,MOD-45000,90000,3)==(10*NS-NS//2,"prefix")
    assert boundary(sr,225000,90000,3)==(12*NS+NS//2,"suffix")
    assert boundary(sr[:2],225000,90000,3) is None
    assert boundary(sr,90001,90000,3) is None
    assert boundary(sr,540000,90000,3) is None
    assert boundary([(0,10*NS),(90000,11*NS+2000000),(180000,12*NS)],225000,90000,3) is None
    k=(0,0,1);sel={k:(0,90000)}
    p=(1,45000,b"a",False,b"a")
    q=(2,45000,b"b",True,b"b")
    ev=[(0,k,True,sr[0]),(NS//2,k,False,p),(NS//2+1,k,False,q),(NS,k,True,sr[1]),(2*NS,k,True,sr[2])]
    r,_,_=run(sel,ev,2*NS,None,3,3)
    assert r[k]["mapped"]==1 and r[k]["released_packets"]==2
    r,_,_=run(sel,ev,2*NS,None,3,3,cap=1,count=1)
    assert r[k]["mapped"]==0 and r[k]["incomplete_packets"]==2
    print("C545D_ATOMIC_REPLAY_SELFTEST_PASS,cases=8,publication=0")

if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:selftest();raise SystemExit(0)
    raw,selected,timeline,end=events(sys.argv[1])
    with open(sys.argv[2],encoding="utf-8-sig") as f:score=Score(f.readlines())
    for seconds,horizon in ((5,0),(10,0),(5,3),(10,3),(10,5)):
        stats,peak,count=run(selected,timeline,end,score,seconds,horizon)
        for k,c in sorted(stats.items(),key=lambda x:selected[x[0]][0]):
            fields=("input_packets","released_packets","incomplete_packets","units","mapped","direct","bridge","prefix","suffix","timeout","eos","capacity","nonmonotonic","oracle_joined","oracle_missing","oracle_outside","max_error_ns","edge_oracle_joined","edge_outside","edge_max_ns","max_wait_ns")
            print(f"C545D_ATOMIC_REPLAY,seconds={seconds},horizon={horizon},track={selected[k][0]},"+",".join(f"{x}={c[x]}" for x in fields)+",publication=0")
        print(f"C545D_ATOMIC_QUEUE,seconds={seconds},horizon={horizon},peak_wire_bytes={peak},peak_packets={count},final_bytes=0,final_packets=0,publication=0")
    print(f"C545D_ATOMIC_REPLAY_COMPLETE,sha256={hashlib.sha256(raw).hexdigest()},policies=5,decoder=0,publication=0")
