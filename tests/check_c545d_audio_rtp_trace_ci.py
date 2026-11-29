"""CI-only audio identity and clock-map audit; no payload data."""
import os,re,sys
from pathlib import Path
from check_c545d_jitter_stage_trace_ci import rows,req,NONE,key,unique

def indexed(rs, fn, stage):
    try:
        return unique(rs,fn)
    except ValueError:
        counts={}
        for r in rs:
            k=fn(r)
            counts[k]=counts.get(k,0)+1
        print(f"C545D_AUDIO_RTP_DUPLICATE,stage={stage},rows={len(rs)},keys={len(counts)},duplicate_keys={sum(n>1 for n in counts.values())},max_repeats={max(counts.values(),default=0)}")
        raise

def audit(source,receiver,min_packets=500):
    raw=rows(source,"C545D_AUDIO_SOURCE_RAW",("marker","offset_ns","running"))
    pay=rows(source,"C545D_AUDIO_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts"))
    packets=rows(receiver,"C545D_AUDIO_RTP_PACKET",("stage","group","ssrc","seq","rtp","pts","dts","running","offset"))
    media=rows(receiver,"C545D_AUDIO_RTP_MEDIA",("group","pts","running","duration"))
    pcm=rows(receiver,"C545D_AUDIO_TRACE",("stage","running_ns","pts_ns","rate","samples","above","first","last"))
    req(min_packets<=len(pay)<=550 and len({p["ssrc"] for p in pay})==1 and all(p["track"]==2 for p in pay),"source")
    req(len(packets)+len(media)<4000,"limit")
    indexed(pay,key,'pay');id=pay[0]["ssrc"]
    stages={s:indexed([r for r in packets if r["stage"]==s and r["ssrc"]==id],key,s) for s in ("jitter_in","jitter_out","depay_in")}
    pp=indexed([p for p in pay if p["running"]!=NONE],lambda p:p["running"],"pay_running")
    raw=indexed(raw,lambda r:r["running"],"raw_running")
    md=indexed([r for r in media if r["pts"]!=NONE],lambda r:r["pts"],"depay_pts")
    pcm=indexed([r for r in pcm if r["stage"]=="pcma_out" and r["pts_ns"]!=NONE],lambda r:r["pts_ns"],"pcm_pts")
    joined={}
    for t,r in raw.items():
        p=pp.get(t)
        if p is None:continue
        k=key(p)
        if not all(k in m for m in stages.values()):continue
        a,b,c=(stages[x][k] for x in ("jitter_in","jitter_out","depay_in"))
        d=md.get(c["pts"]);e=pcm.get(d["pts"]) if d else None
        if d is None or e is None or a["dts"]==NONE or b["running"]==NONE or e["running_ns"]==NONE:continue
        joined[t]=(r,p,a,b,c,d,e)
    req(len(joined)>=min_packets,"join")
    req(len({key(v[1]) for v in joined.values()})==len(joined),"identity")
    first= min(joined.values(),key=lambda v:v[0]["running"])
    for i in range(3):
        candidates=[r for r in raw.values() if r["marker"]==i]
        req(bool(candidates),"marker")
        t=min(r["running"] for r in candidates)
        req(t in joined,"marker_join")
        r,p,a,b,c,d,e=joined[t]
        req(e["rate"]==8000 and e["samples"]==320 and e["above"]>0 and 0<=e["first"]<e["samples"],"pcm_marker")
        dt=r["running"]-first[0]["running"]
        rtp=(p["rtp"]-first[1]["rtp"])%(1<<32)*125000
        recv=a["dts"]-first[2]["dts"]-dt
        out=b["running"]-first[3]["running"]-dt
        dec=e["running_ns"]-first[6]["running_ns"]-dt
        print(f"C545D_AUDIO_RTP_MARKER,index={i},source_offset_ns={r['offset_ns']},source_interval_ns={dt},rtp_error_ns={rtp-dt},input_error_ns={recv},jitter_error_ns={out},pcma_error_ns={dec},pcm_onset_ns={e['first']*125000}")
    wire=rows(receiver,"C545D_RTSP_SR_WIRE",("group","ssrc","rtp","ntp"))
    sync=rows(receiver,"C545D_RTSP_SR_SYNC",("group","valid","ssrc","rate","sr","ntp","base","base_ns","offset"))
    groups={r["group"] for r in stages["jitter_in"].values()}
    req(len(groups)==1,"group")
    w=[r for r in wire if r["ssrc"]==id and r["group"] in groups]
    v=[r for r in sync if r["ssrc"]==id and r["group"] in groups and r["valid"]==1 and r["rate"]==8000]
    matched=[]
    for r in v:
        hit=[j for j,q in enumerate(w) if q["rtp"]==r["sr"]%(1<<32) and abs(q["ntp"]*1000000000//(1<<32)-r["ntp"])<=1]
        if len(hit)==1 and r["base_ns"]!=NONE and r["base"]!=NONE and r["sr"]>=r["base"]:matched.append((hit[0],r))
    req(len({j for j,r in matched})>=2,"sr")
    ref=matched[0][1]
    for i,(_,r) in enumerate(matched):
        sender=(r["ntp"]-ref["ntp"])-(r["sr"]-ref["sr"])*125000
        print(f"C545D_AUDIO_SR_MAP,index={i},sender_delta_ns={sender},base_delta_ns={r['base_ns']-ref['base_ns']},offset_ns={r['offset']}")
    print(f"C545D_AUDIO_RTP_CAPTURE,pay={len(pay)},joined={len(joined)},wire={len(w)},matched_reports={len(set(j for j,r in matched))},markers=3,qualification_not_implied=1")
def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"),"host")
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name),"stage")
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout","ownership")
    req(s.stat().st_size<=2_000_000 and r.stat().st_size<=4_000_000,"size")
    data=r.read_text(encoding="utf-8-sig",errors="replace");marker="GStreamer launching (EOS enabled); attempt="
    req(data.count(marker)==1,"launch")
    audit(s.read_text(encoding="utf-8-sig",errors="replace"),data.split(marker,1)[1])
if __name__=="__main__":
    try:main()
    except ValueError as e:
        reason=str(e)
        print("C545D_AUDIO_RTP_FAIL,reason="+(reason if reason in {"source","limit","join","identity","marker","marker_join","pcm_marker","group","sr","host","stage","ownership","size","launch","field","schema","duplicate"} else "invalid"))
        sys.exit(3)
    except Exception:
        print("C545D_AUDIO_RTP_FAIL,reason=blocked")
        sys.exit(3)
