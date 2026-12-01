"""CI-only PCMA identity and sender observation census; no release authority."""
import re
import sys
from c545d_source_latency_correlation_ci import rows, unique, KEY, interval_status

def hashed(lines, name, fields):
    pat=re.compile(name+","+",".join(f"{f}=([0-9]+)" for f in fields)+",sha256=([0-9a-f]{64})")
    for line in lines:
        if line.strip().startswith(name+","):
            m=pat.fullmatch(line.strip())
            if not m: raise ValueError(name)
            yield (*map(int,m.groups()[:-1]),m.group(1+len(fields)))

def assess(source,output):
    hashes=unique([(*r[:3],(r[3],r[4])) for r in hashed(source,"C545D_AUDIO_SOURCE_PAYLOAD",("ssrc","tick","seq","bytes"))])
    joins=unique([(i,(s,t,q,p,h)) for i,s,t,q,p,h in hashed(output,"C545D_EPOCH_AUDIO_JOIN",("row","ssrc","tick","seq","decoded_pts_ns"))])
    precise=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_AUDIO_SOURCE_PRECISE_ROW",KEY+("low_ns","high_ns","bracket_ns"))])
    lat=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_AUDIO_SOURCE_LATENCY_JOIN",KEY+("events","valid","latency_ns"))])
    events=unique([(k,i,(v,n)) for k,i,v,n in rows(source,"C545D_AUDIO_SOURCE_LATENCY_EVENT",("track","index","valid","ns"))])
    settings=list(rows(source,"C545D_AUDIO_SOURCE_CLOCK_SETTINGS",("track","valid","managers","bin_send","bin_ntp","session_send","session_ntp")))
    mode=settings[0][5] if len(settings)==1 and settings[0][:3]==(2,1,1) and settings[0][3]==settings[0][5] and settings[0][4]==settings[0][6]==0 and settings[0][5] in (0,1) else None
    maps=list(rows(output,"C545D_EPOCH_AUDIO_MAP",("track","row","decoded_pts_ns","reference_ns","mapped_ns","inferred")))
    anchors=list(rows(output,"C545D_FULL_EPOCH_ANCHOR",("ref_ns","run_ns","shared_shift_ns","trusted_real_domain")))
    if len(anchors)!=1 or anchors[0][3]!=0 or len(maps)!=200 or sorted((t,i) for t,i,*_ in maps)!=[(2,i) for i in range(200)]:
        raise ValueError("audio map coverage")
    anchor,run,_,_=anchors[0]
    c=dict(rows=200,inferred=0,joined=0,payload_match=0,inside=0,outside=0,ambiguous=0,missing=0,inferred_inside=0,max_abs_ns=0)
    previous=None;used=set()
    for _,i,pts,ref,mapped,inf in sorted(maps):
        if inf not in (0,1) or not 0<ref<2**63 or not 0<=mapped<2**63 or mapped!=run+ref-anchor:raise ValueError("audio map")
        c["inferred"]+=inf
        j=joins.get((i,))
        if j is None:
            c["missing"]+=1;previous=None;continue
        s,t,q,p,h=j;key=(s,t,q)
        valid=p==pts and key not in used and 0<=t<2**32 and 0<=q<65536
        if previous is not None:valid=valid and s==previous[0] and (t-previous[1])%2**32==320 and (q-previous[2])%65536==1
        previous=key;used.add(key)
        if not valid:
            c["missing"]+=1;continue
        c["joined"]+=1
        if hashes.get(key)!=(320,h):
            c["missing"]+=1;continue
        c["payload_match"]+=1
        key=(2,*key)
        if mode is None or key not in precise or key not in lat:
            reason="settings" if mode is None else "precise_missing" if key not in precise else "latency_missing"
            print(f"C545D_EPOCH_AUDIO_MISSING,row={i},reason={reason},ssrc={s},tick={t},seq={q}")
            c["missing"]+=1;continue
        lo,hi,width=precise[key];e,v,n=lat[key]
        if not 0<lo<=hi<2**63 or hi-lo!=width or not 0<=width<=1000000:
            print(f"C545D_EPOCH_AUDIO_MISSING,row={i},reason=invalid_precise_bracket,ssrc={s},tick={t},seq={q},bracket_ns={width}")
            c["missing"]+=1;continue
        if mode==1 and (v!=1 or not 0<=n<=10**9 or events.get((2,e))!=(1,n)):
            reason="no_latency_event_yet" if e==0 and v==0 else "invalid_latency_snapshot" if v!=1 or not 0<=n<=10**9 else "latency_event_identity"
            print(f"C545D_EPOCH_AUDIO_MISSING,row={i},reason={reason},ssrc={s},tick={t},seq={q},event={e},valid={v},latency_ns={n}")
            c["missing"]+=1;continue
        corr=n if mode else 0
        low,high=ref-hi-corr,ref-lo-corr
        status=interval_status(low,high)
        c["max_abs_ns"]=max(c["max_abs_ns"],abs(low),abs(high))
        c[{1:"inside",-1:"outside",0:"ambiguous"}[status]]+=1
        if status==1:c["inferred_inside"]+=inf
        else:print(f"C545D_EPOCH_AUDIO_OUTLIER,row={i},low_ns={low},high_ns={high},status={status}")
    return c

# Failure-path evidence only: no inferred epoch, no corrected timestamps.
# Compare observed audio reference transitions with exact sender identities.
def raw_cadence(source,output):
    precise=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_AUDIO_SOURCE_PRECISE_ROW",KEY+("low_ns","high_ns","bracket_ns"))])
    hashes=unique([(*r[:3],(r[3],r[4])) for r in hashed(source,"C545D_AUDIO_SOURCE_PAYLOAD",("ssrc","tick","seq","bytes"))])
    joins=unique([(i,(s,t,q,p,h)) for i,s,t,q,p,h in hashed(output,"C545D_EPOCH_AUDIO_JOIN",("row","ssrc","tick","seq","decoded_pts_ns"))])
    raw=unique([(i,(p,d,n,lo,hi)) for k,i,p,d,n,lo,hi in rows(output,"C545D_FULL_EPOCH_INPUT",("track","row","pts_ns","duration_ns","refs","lo_ns","hi_ns")) if k==2])
    lat=unique([(*r[:4],r[4:]) for r in rows(source,"C545D_AUDIO_SOURCE_LATENCY_JOIN",KEY+("events","valid","latency_ns"))])
    events=unique([(k,i,(v,n)) for k,i,v,n in rows(source,"C545D_AUDIO_SOURCE_LATENCY_EVENT",("track","index","valid","ns"))])
    settings=list(rows(source,"C545D_AUDIO_SOURCE_CLOCK_SETTINGS",("track","valid","managers","bin_send","bin_ntp","session_send","session_ntp")))
    mode=settings[0][5] if len(settings)==1 and settings[0][:3]==(2,1,1) and settings[0][3]==settings[0][5] and settings[0][4]==settings[0][6]==0 and settings[0][5] in (0,1) else None
    def evidence(i):
        j=joins.get((i,)); r=raw.get((i,))
        if j is None or r is None or mode is None:return None
        s,t,q,p,h=j; pts,d,n,lo,hi=r; key=(2,s,t,q)
        if p!=pts or hashes.get((s,t,q))!=(320,h) or key not in precise or key not in lat:return None
        a,b,w=precise[key]; e,v,delay=lat[key]
        if not (0<a<=b<2**63 and b-a==w and 0<=w<=1000000):return None
        if mode and not (v==1 and 0<=delay<=10**9 and events.get((2,e))==(1,delay)):return None
        corr=delay if mode else 0
        return s,t,q,a+corr,b+corr
    anomalies=paired=0
    for i in range(1,200):
        r=raw.get((i,)); old=raw.get((i-1,))
        if r is None or old is None:continue
        p,d,n,lo,hi=r; pp,pd,pn,pl,ph=old
        if n!=1 or pn!=1 or not (0<lo==hi<2**63 and 0<pl==ph<2**63):continue
        error=lo-pl-pd
        if abs(error)<=500000:continue
        anomalies+=1
        a=evidence(i-1); b=evidence(i)
        valid=a is not None and b is not None and a[0]==b[0] and (b[1]-a[1])%2**32==320 and (b[2]-a[2])%65536==1
        if valid:
            paired+=1
            delta_lo=b[3]-a[4];delta_hi=b[4]-a[3]
            residual_lo=lo-pl-delta_hi;residual_hi=lo-pl-delta_lo
            print(f"C545D_AUDIO_RAW_CADENCE_PAIR,row={i},ssrc={b[0]},tick={b[1]},seq={b[2]},sender_delta_low_ns={delta_lo},sender_delta_high_ns={delta_hi},residual_low_ns={residual_lo},residual_high_ns={residual_hi},publication=0")
        print(f"C545D_AUDIO_RAW_CADENCE,row={i},pts_delta_ns={p-pp},reference_delta_ns={lo-pl},expected_ns={pd},error_ns={error},paired={int(valid)},publication=0")
    print(f"C545D_AUDIO_RAW_CADENCE_CENSUS,raw={len(raw)},joins={len(joins)},anomalies={anomalies},paired={paired},publication=0")

if __name__=="__main__":
    if len(sys.argv)==4 and sys.argv[1]=="--raw-cadence":
        with open(sys.argv[2],encoding="utf-8-sig") as f:source=f.readlines()
        with open(sys.argv[3],encoding="utf-8-sig") as f:output=f.readlines()
        raw_cadence(source,output)
        raise SystemExit(0)
    with open(sys.argv[1],encoding="utf-8-sig") as f:source=f.readlines()
    with open(sys.argv[2],encoding="utf-8-sig") as f:output=f.readlines()
    c=assess(source,output)
    print("C545D_EPOCH_AUDIO_ORACLE,"+",".join(f"{k}={v}" for k,v in c.items()))
    print(f"C545D_EPOCH_AUDIO_ORACLE_RESULT,all_audio_inside={int(c['inside']==200)},physical_sync_proof=0,publication=0")
