"""Native same-RTP decode control and diagnostic candidate PTS replay.
Unqualified times use an explicitly offline nominal fallback solely to
preserve the decoder input. NOT a live fallback, release or sync gate.
"""
import hashlib
import pathlib
import re
import struct
import subprocess
import sys
from c545d_timed_packet_replay_ci import events, NS, MOD, Score
from collections import Counter
from c545d_timed_packet_atomic_ci import run

def main(capture,exe,root,retain=None,source=None):
    score=None
    if source is not None:
        with open(source,encoding='utf-8-sig') as f:score=Score(f.readlines())
    raw,selected,timeline,end=events(capture)
    decisions={}
    def unit(k,tick,choice):
        if (k,tick) in decisions:raise ValueError("duplicate group")
        decisions[k,tick]=choice
    stats,_,_=run(selected,timeline,end,None,10,5,on_unit=unit)
    tracks={}
    for k,(t,rate) in selected.items():
        packets=[p for at,j,is_sr,p in timeline if j==k and not is_sr]
        if stats[k]["incomplete_packets"] or not packets:raise ValueError("incomplete native control")
        first=packets[0][1]
        units=[p for p in packets if t==2 or p[3]]
        if len(units)!=stats[k]["units"] or len(units)!=len({p[1] for p in units}):raise ValueError("unit inventory")
        qualified=[p for p in units if decisions[k,p[1]] is not None]
        if not qualified:raise ValueError("no qualified clock")
        anchor=qualified[0][1];anchor_ns=decisions[k,anchor][0]
        first_ns=anchor_ns+( (first-anchor+MOD//2)%MOD-MOD//2)*NS//rate
        schedule={}
        evidence=Counter()
        for p in units:
            tick=p[1];choice=decisions[k,tick]
            value=choice[0] if choice else anchor_ns+((tick-anchor+MOD//2)%MOD-MOD//2)*NS//rate
            schedule[tick]=value
            if score is not None:
                interval=score.interval(t,k[2],p[0],tick,p[4])
                nominal=anchor_ns+((tick-anchor+MOD//2)%MOD-MOD//2)*NS//rate
                group='qualified' if choice is not None else 'fallback'
                evidence[group+'_units']+=1
                if interval is None:evidence[group+'_missing']+=1
                else:
                    lo,hi=interval
                    for name,v in (('candidate',value),('aligned',nominal)):
                        err=max(abs(v-lo),abs(v-hi))
                        label=group+'_'+name
                        evidence[label+'_joined']+=1
                        evidence[label+'_outside']+=int(err>500000)
                        evidence[label+'_max_ns']=max(evidence[label+'_max_ns'],err)
        if score is not None:
            print(f'C545D_PACKET_SCHEDULE_SCORE,track={t},'+','.join(f'{k}={v}' for k,v in sorted(evidence.items()))+',offline=1,publication=0')
        if any(b<=a for a,b in zip(schedule.values(),list(schedule.values())[1:])):raise ValueError("diagnostic fallback nonmonotonic")
        tracks[t]=(packets,units,rate,first,schedule,len(qualified),first_ns)
    origin=min(min(min(x[4].values()),x[6]) for x in tracks.values())
    for t,(packets,units,rate,first,schedule,qualified,first_ns) in sorted(tracks.items()):
        results=[]
        for arm in ("nominal","candidate_diagnostic","aligned_nominal"):
            def stamp(p):
                relative=((p[1]-first)%MOD)*NS//rate
                if arm=="nominal":return relative
                if arm=="aligned_nominal":return first_ns+relative-origin
                return schedule[p[1]]-origin
            path=pathlib.Path(root)/f"decode-{t}-{arm}.bin"
            digest=hashlib.sha256()
            with path.open("wb") as f:
                f.write(b"C54DEC01")
                for p in packets:
                    b=p[2];h=struct.pack("<I",len(b))
                    f.write(struct.pack("<Q",stamp(p))+h+b);digest.update(h+b)
            proc=subprocess.run([exe,str(t),str(path)],capture_output=True,text=True,timeout=90)
            lines=proc.stdout.splitlines()
            summaries=[s for s in lines if s.startswith("C545D_NATIVE_PACKET_DECODE,")]
            if len(summaries)!=1:raise ValueError("native summary missing")
            print(summaries[0]+",arm="+arm)
            if proc.returncode:raise ValueError("native decode")
            values=dict(v.split("=",1) for v in summaries[0].split(",")[1:])
            rows=[tuple(map(int,m.groups())) for s in lines if (m:=re.fullmatch(r"C545D_NATIVE_PACKET_ROW,track=(\d+),row=(\d+),pts_ns=(\d+)",s))]
            expected=[stamp(p) for p in units]
            if int(values["packets"])!=len(packets) or values["input_sha256"]!=digest.hexdigest() or values["eos"]!="1":raise ValueError("native input identity")
            if len(rows)!=len(expected) or int(values["rows"])!=len(expected) or any(k!=t or i!=j for j,(k,i,pts) in enumerate(rows)):raise ValueError("native unit count")
            if int(values["samples"])!=(len(units) if t<2 else len(units)*320):raise ValueError("native sample count")
            maxerr=max(abs(r[2]-p) for r,p in zip(rows,expected))
            print(f"C545D_NATIVE_PACKET_PTS,track={t},arm={arm},rows={len(rows)},max_error_ns={maxerr},publication=0")
            if maxerr>1000:raise ValueError("native timestamp propagation")
            results.append(values)
            if retain is None:path.unlink()
        if len({x["content_sha256"] for x in results})!=1:raise ValueError("decoded content changed")
        print(f"C545D_NATIVE_PACKET_COMPARE,track={t},units={len(units)},qualified={qualified},offline_fallback={len(units)-qualified},same_decoded_content=1,eos=1,publication=0")
    print(f"C545D_NATIVE_PACKET_COMPARE_PASS,sha256={hashlib.sha256(raw).hexdigest()},tracks=3,decoder=1,offline_fallback=1,live_policy=0,mp4=0,publication=0")

if __name__=="__main__":main(*sys.argv[1:])
