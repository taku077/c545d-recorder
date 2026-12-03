"""Offline synthetic source/receiver evidence, never a recording or recovery gate.
Shared Windows GetTickCount64 domain; bounded nested windows after a settling margin.
Receiver ingress is post-rtspsrc, before the input queue, not wire capture.
"""
import argparse
import json
import pathlib
import re

SRC=re.compile(r'C545D_UPSTREAM_SOURCE,tick_ms=(\d+),attached=([0-7]),sent=(\d+)/(\d+)/(\d+),dropped=(\d+)/(\d+)/(\d+)')
CUT=re.compile(r'C545D_UPSTREAM_SOURCE_CUT,tick_ms=(\d+),track=([0-2])')
RX=re.compile(r'C545D_UPSTREAM_RX,tick_ms=(\d+),stage=(ready|sample|cutoff),ingress=(\d+)/(\d+)/(\d+),pulled=(\d+)/(\d+)/(\d+),admitted=(\d+)/(\d+)/(\d+),pressure=([0-7]),queued=(\d+)/(\d+)/(\d+)')

def require(ok,reason):
    if not ok:raise ValueError(reason)

def records(lines,pattern,prefix):
    out=[]
    for line in lines:
        if line.startswith(prefix):
            m=pattern.fullmatch(line);require(m is not None,'malformed '+prefix)
            out.append(tuple(int(x) if x.isdigit() else x for x in m.groups()))
    require(len(out)<=1000,'log record bound')
    return out

def delta(a,b):
    require(len(a)==len(b) and all(x<=y for x,y in zip(a,b)),'nonmonotonic counters')
    return [y-x for x,y in zip(a,b)]

def audit(source,receiver,expected):
    require(not any(x.startswith(('C545D_SYNC_SOURCE_ERROR,','C545D_SYNC_SOURCE_ATTACH_FAIL')) for x in source),'source failure')
    s=records(source,SRC,'C545D_UPSTREAM_SOURCE,')
    c=records(source,CUT,'C545D_UPSTREAM_SOURCE_CUT,')
    r=records(receiver,RX,'C545D_UPSTREAM_RX,')
    require(len(c)==1 and c[0][1]==expected,'injection truth')
    require(len(r)>=2 and r[0][1]=='ready' and r[-1][1]=='cutoff' and all(x[1]=='sample' for x in r[1:-1]),'receiver boundary')
    require(all(a[0]<=b[0] for a,b in zip(r,r[1:])) and all(a[0]<b[0] for a,b in zip(s,s[1:])),'clock order')
    for a,b in zip(s,s[1:]):delta(a[2:],b[2:])
    for a,b in zip(r,r[1:]):delta(a[2:11],b[2:11])
    tick=c[0][0]
    require(r[0][0]<=tick<r[-1][0],'cut within observation')
    require(all(x>0 for x in r[0][2:11]),'receiver baseline')
    before=[x for x in s if x[0]<tick and x[1]==7]
    require(before and all(x>0 for x in before[-1][2:5]),'source baseline')
    # Source interval nested within receiver interval; zero receiver
    # progress across the larger interval is conservative evidence.
    settled=[x for x in r if x[0]>=tick+1000]
    nested=[x for x in s if settled and settled[0][0]<=x[0]<=r[-1][0] and x[1]==7]
    require(len(nested)>=2 and nested[-1][0]-nested[0][0]>=400,'settled source observation')
    require(len(settled)>=2 and settled[-1][0]-settled[0][0]>=500,'settled receiver observation')
    sd=delta(nested[0][2:5],nested[-1][2:5]);dd=delta(nested[0][5:8],nested[-1][5:8])
    ingress=delta(settled[0][2:5],settled[-1][2:5])
    pulled=delta(settled[0][5:8],settled[-1][5:8])
    admitted=delta(settled[0][8:11],settled[-1][8:11])
    require(sd[expected]==0 and dd[expected]>0 and all(dd[k]==0 for k in range(3) if k!=expected),'actual source suppression')
    pressure=0
    for x in settled:pressure|=x[11]
    suppression=0;ambiguous=0
    for k in range(3):
        if dd[k]>0 and not sd[k] and not (ingress[k] or pulled[k] or admitted[k]):suppression|=1<<k
        elif not ingress[k] or not admitted[k]:ambiguous|=1<<k
    safe=records(receiver,re.compile(r'C545D_UPSTREAM_SAFE_STOP,mask=([0-7]),closed=([1-9]\d*),pass=1,publication=0'),'C545D_UPSTREAM_SAFE_STOP,')
    require(len(safe)==1,'safe stop evidence')
    candidates=records(receiver,re.compile(r'C545D_UPSTREAM_RX_CANDIDATE,mask=([0-7]),valid=([01]),span_ms=(\d+),pending=([0-7]),publication=0'),'C545D_UPSTREAM_RX_CANDIDATE,')
    require(len(candidates)<=1,'receiver candidate census')
    cm,cv,span,pend=candidates[0] if candidates else (0,0,0,0)
    return dict(source_window_ms=[nested[0][0],nested[-1][0]],receiver_window_ms=[settled[0][0],settled[-1][0]],
                source_sent=sd,source_dropped=dd,ingress=ingress,pulled=pulled,admitted=admitted,pressure=pressure,
                independent_suppression=suppression,ambiguous=ambiguous,watchdog_mask=safe[0][0],
                source_peers_progress=int(all(sd[k]>0 for k in range(3) if k!=expected)),
                peer_admitted_since_ready=delta(r[0][8:11],r[-1][8:11]),
                classification_matches=int(suppression==(1<<expected)),runtime_attribution_matches=int(safe[0][0]==1<<expected),
                receiver_candidate_present=int(bool(candidates)),receiver_candidate_mask=cm,receiver_candidate_valid=cv,
                receiver_candidate_span_ms=span,receiver_candidate_pending_at_cutoff=pend,
                receiver_candidate_matches=int(cv and cm==1<<expected),normal_av_pass=0,publication=0)

def selftest():
    s=['C545D_UPSTREAM_SOURCE,tick_ms=100,attached=7,sent=10/10/10,dropped=0/0/0',
       'C545D_UPSTREAM_SOURCE_CUT,tick_ms=200,track=0',
       'C545D_UPSTREAM_SOURCE,tick_ms=1300,attached=7,sent=11/20/20,dropped=10/0/0',
       'C545D_UPSTREAM_SOURCE,tick_ms=1900,attached=7,sent=11/30/30,dropped=20/0/0']
    r=['C545D_UPSTREAM_RX,tick_ms=150,stage=ready,ingress=10/10/10,pulled=10/10/10,admitted=10/10/10,pressure=0,queued=0/0/0',
       'C545D_UPSTREAM_RX,tick_ms=1200,stage=sample,ingress=11/18/18,pulled=11/18/18,admitted=11/18/18,pressure=0,queued=0/0/0',
       'C545D_UPSTREAM_RX,tick_ms=2000,stage=cutoff,ingress=11/31/31,pulled=11/30/30,admitted=11/29/29,pressure=2,queued=0/0/0',
       'C545D_UPSTREAM_SAFE_STOP,mask=0,closed=1,pass=1,publication=0']
    v=audit(s,r,0);assert v['independent_suppression']==1 and v['runtime_attribution_matches']==0 and v['pressure']==2
    v=audit(s,[r[0],r[1],r[2].replace('ingress=11/','ingress=12/'),r[3]],0)
    assert v['independent_suppression']==0 and v['ambiguous']&1
    for bad_source,bad_rx,target in [(s,r,1),(s[:-1],r,0),(s,r[:-1],0),(s,r[:1]+r[2:],0)]:
        try:audit(bad_source,bad_rx,target)
        except ValueError:continue
        raise AssertionError('incomplete or wrong evidence accepted')
    print('C545D_UPSTREAM_OBSERVATION_SELFTEST_PASS,positive=2,negative=4,publication=0')

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('root',nargs='?');p.add_argument('--expected-track',type=int,choices=(0,1,2));p.add_argument('--selftest',action='store_true');a=p.parse_args()
    if a.selftest:selftest();return
    if not a.root or a.expected_track is None:p.error('fixture root and expected-track required')
    def log(name):
        f=pathlib.Path(a.root)/name;require(f.stat().st_size<=8*1024*1024,'log bound')
        return f.read_text(encoding='utf-8-sig').splitlines()
    v=audit(log('server.stdout'),log('worker.stderr'),a.expected_track)
    print('C545D_UPSTREAM_OBSERVATION,'+json.dumps(v),flush=True)

if __name__=='__main__':main()
