"""Hosted read-only RTP marker correlation; bounded private numeric logs only."""
import os,re,sys
from pathlib import Path
NONE=2**64-1
def req(ok,reason):
    if not ok:raise ValueError(reason)
def rows(text,tag,keys):
    out=[]
    for l in text.splitlines():
        if not l.startswith(tag+","):continue
        d={}
        for field in l.split(",")[1:]:
            k,sep,v=field.partition("=")
            req(sep and k not in d,"field")
            d[k]=int(v) if re.fullmatch(r"-?\d+",v) else v
        req(set(d)==set(keys),"schema")
        out.append(d)
    return out
def unique(rs,key):
    d={}
    for r in rs:
        k=key(r);req(k not in d,"duplicate");d[k]=r
    return d
def key(r):return (r["ssrc"],r["seq"],r["rtp"])
def audit(source,receiver):
    raw=rows(source,"C545D_RTP_SOURCE_RAW",("track","id","running"))
    pay=rows(source,"C545D_RTP_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts"))
    sr=rows(source,"C545D_FRAME_SOURCE",("track","id","marker","offset_ns","pts_ns"))
    rx=rows(receiver,"C545D_FRAME_RECEIVER",("group","id","valid","bright","running_ns","pts_ns"))
    packets=rows(receiver,"C545D_RTP_PACKET",("stage","group","ssrc","seq","rtp","pts","dts","running"))
    media=rows(receiver,"C545D_RTP_MEDIA",("stage","group","pts","running","duration"))
    state=unique(rows(receiver,"C545D_JITTER_STATE",("ssrc","seq","rtp","mode","offset")),key)
    req(0<len(packets)+len(media)<12000,"row_limit")
    raw=unique(raw,lambda r:r["id"]);sr=unique(sr,lambda r:r["id"])
    rx=unique([r for r in rx if r["valid"]==1],lambda r:r["id"])
    req(set(raw)==set(sr),"raw_coverage")
    stages={s:unique([r for r in packets if r["stage"]==s],key) for s in ("jitter_in","jitter_out","depay_in")}
    for track in (0,1):
        pp=[r for r in pay if r["track"]==track]
        req(250<=len(pp)<=330 and len({r["ssrc"] for r in pp})==1,"pay_coverage")
        unique(pp,key)
        src=[r for r in sr.values() if r["track"]==track]
        # Exact or <=2 ns segment conversion rounding only; no positional guesses.
        joined={}
        for r in src:
            t=raw[r["id"]]["running"]
            hits=[p for p in pp if p["running"]!=NONE and abs(p["running"]-t)<=2]
            if len(hits)==1:joined[r["id"]]=hits[0]
        req(len(joined)>=250 and len({key(p) for p in joined.values()})==len(joined),"source_join")
        counts={s:sum(key(p) in v for p in pp) for s,v in stages.items()}
        matched={i:p for i,p in joined.items() if i in rx and all(key(p) in v for v in stages.values())}
        print(f"C545D_RTP_COVERAGE,track={track},pay={len(pp)},jitter_in={counts['jitter_in']},jitter_out={counts['jitter_out']},depay_in={counts['depay_in']},source_joined={len(joined)},receiver_joined={len(matched)}")
        req(len(matched)>=250,"packet_join")
        # Require unique media group by intersection with independently identified
        # receiver frame PTS or depay-input PTS. Do not infer a group from its name.
        deppts={stages["depay_in"][key(p)]["pts"] for p in matched.values()}-{NONE}
        rxpts={rx[i]["pts_ns"] for i in matched}-{NONE}
        for stage in ("depay_out","decoder_in","decoder_out"):
            groups={}
            for r in media:
                if r["stage"]==stage and r["pts"]!=NONE:groups.setdefault(r["group"],set()).add(r["pts"])
            refs=deppts if stage=="depay_out" else rxpts
            scores=sorted((len(v&refs),g) for g,v in groups.items())
            score=scores[-1][0] if scores else 0
            distinct=int(bool(scores) and score>=250 and (len(scores)==1 or score>scores[-2][0]))
            print(f"C545D_RTP_MEDIA_COVERAGE,track={track},stage={stage},matched={score},unique={distinct}")
        base=None;clock_base=None
        for i in range(3):
            ids=sorted(r["id"] for r in src if r["marker"]==i)
            req(ids and ids[0] in matched,"marker_join")
            id=ids[0];p=matched[id];j=stages["jitter_out"][key(p)];d=stages["depay_in"][key(p)]
            req(j["running"]!=NONE and d["running"]!=NONE,"running_time")
            v=(p["rtp"],sr[id]["offset_ns"],j["running"],d["running"],rx[id]["running_ns"])
            if base is None:base=v
            ticks=(v[0]-base[0])%(2**32)
            req(ticks<900000,"rtp_interval")
            n=[ticks*1_000_000_000//90000]+[v[k]-base[k] for k in range(1,5)]
            print(f"C545D_RTP_MARKER,track={track},index={i},source_id={id},rtp_interval_ns={n[0]},source_interval_ns={n[1]},jitter_interval_ns={n[2]},depay_interval_ns={n[3]},decoded_interval_ns={n[4]}")
            k=key(p);req(k in state,"jitter_state")
            z=state[k];a=stages["jitter_in"][k]
            req(z["mode"] in (0,1,2,4) and abs(z["offset"])<10_000_000_000,"jitter_property")
            # Compare intervals only, using the same input timestamp field at both endpoints.
            if clock_base is None:clock_base=(a,z,j)
            b,bz,bj=clock_base
            field="dts" if a["dts"]!=NONE and b["dts"]!=NONE else "pts"
            valid=int(a[field]!=NONE and b[field]!=NONE)
            arrival=a[field]-b[field]-n[0] if valid else 0
            offset=z["offset"]-bz["offset"]
            output=n[2]-n[0]
            # Property snapshots are observations, not proof of exact internal offset application.
            print(f"C545D_JITTER_MARKER,track={track},index={i},mode={z['mode']},input_valid={valid},input_field={field},input_interval_error_ns={arrival},offset_ns={z['offset']},offset_delta_ns={offset},output_interval_error_ns={output},residual_ns={output-offset}")
    print("C545D_JITTER_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1")
    print("C545D_RTP_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1")
def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"),"host")
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name),"stage")
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout","ownership")
    req(s.stat().st_size<=2_000_000 and r.stat().st_size<=4_000_000,"file_size")
    data=r.read_text(encoding="utf-8-sig",errors="replace");marker="GStreamer launching (EOS enabled); attempt="
    req(data.count(marker)==1,"launch")
    audit(s.read_text(encoding="utf-8-sig",errors="replace"),data.split(marker,1)[1])
if __name__=="__main__":
    try:main()
    except ValueError as e:
        reason=str(e)
        print("C545D_RTP_TRACE_FAIL,reason="+(reason if re.fullmatch(r"[a-z_]+",reason) else "invalid"))
        sys.exit(3)
    except Exception:
        print("C545D_RTP_TRACE_FAIL,reason=unexpected")
        sys.exit(3)
