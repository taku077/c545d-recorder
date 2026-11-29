"""Independent source-to-jitter packet evidence, even if MP4 qualification fails.
No media, credentials or raw private logs emitted. No production use."""
import os
import re
import sys
from pathlib import Path
from check_c545d_jitter_stage_trace_ci import rows, unique, key, req, NONE

def audit(source,receiver):
    raw=unique(rows(source,"C545D_RTP_SOURCE_RAW",("track","id","running")),lambda r:r["id"])
    sr=unique(rows(source,"C545D_FRAME_SOURCE",("track","id","marker","offset_ns","pts_ns")),lambda r:r["id"])
    pay=rows(source,"C545D_RTP_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts"))
    packets=rows(receiver,"C545D_RTP_PACKET",("stage","group","ssrc","seq","rtp","pts","dts","running"))
    states=unique(rows(receiver,"C545D_JITTER_STATE",("ssrc","seq","rtp","mode","offset")),key)
    req(len(packets)<12000,"row_limit")
    incoming=unique([r for r in packets if r["stage"]=="jitter_in"],key)
    outgoing=unique([r for r in packets if r["stage"]=="jitter_out"],key)
    complete=True
    for track in (0,1):
        pp=[p for p in pay if p["track"]==track]
        unique(pp,key)
        ss=[r for r in sr.values() if r["track"]==track]
        req(len(pp)<=330 and len(ss)<=330 and len({p["ssrc"] for p in pp})<=1,"source_range")
        joined={}
        for r in ss:
            i=r["id"]
            if i not in raw:continue
            req(raw[i]["track"]==track,"track")
            t=raw[i]["running"]
            matches=[p for p in pp if p["running"]!=NONE and abs(p["running"]-t)<=2]
            if len(matches)==1:
                p=matches[0];k=key(p)
                if k in incoming and k in outgoing and k in states and outgoing[k]["running"]!=NONE:
                    joined[i]=p
        req(len({key(p) for p in joined.values()})==len(joined),"nonunique_join")
        marker_ids=[]
        for m in range(3):
            ids=sorted(r["id"] for r in ss if r["marker"]==m)
            marker_ids.append(ids[0] if ids and ids[0] in joined else None)
        coverage=sum(i is not None for i in marker_ids)
        print(f"C545D_NTP_PACKET_COVERAGE,track={track},source={len(ss)},pay={len(pp)},jitter_in={sum(key(p) in incoming for p in pp)},jitter_out={sum(key(p) in outgoing for p in pp)},joined={len(joined)},markers={coverage}",flush=True)
        complete &= len(joined)>=250 and coverage==3
        if marker_ids[0] is None:continue
        p0=joined[marker_ids[0]];k0=key(p0);a0=incoming[k0];z0=states[k0];j0=outgoing[k0]
        for m,i in enumerate(marker_ids):
            if i is None:continue
            p=joined[i];k=key(p);a=incoming[k];z=states[k];j=outgoing[k]
            ticks=(p["rtp"]-p0["rtp"])%(2**32)
            req(ticks<900000 and z["mode"] in (0,1,2,4),"timing_range")
            interval=ticks*1_000_000_000//90000
            source_interval=sr[i]["offset_ns"]-sr[marker_ids[0]]["offset_ns"]
            field="dts" if a["dts"]!=NONE and a0["dts"]!=NONE else "pts"
            valid=int(a[field]!=NONE and a0[field]!=NONE)
            arrival=a[field]-a0[field]-interval if valid else 0
            offset=z["offset"]-z0["offset"]
            output=j["running"]-j0["running"]-interval
            print(f"C545D_NTP_PACKET_MARKER,track={track},index={m},source_id={i},mode={z['mode']},input_valid={valid},input_field={field},source_interval_ns={source_interval},rtp_interval_ns={interval},input_error_ns={arrival},offset_delta_ns={offset},output_error_ns={output},residual_ns={output-offset}",flush=True)
    print(f"C545D_NTP_PACKET_DIAGNOSTIC,complete={int(complete)},media_qualification_implied=0,release_HOLD=1",flush=True)
    return complete

def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"),"host")
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name),"stage")
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout","ownership")
    req(s.stat().st_size<=2_000_000 and r.stat().st_size<=4_000_000,"file_size")
    data=r.read_text(encoding="utf-8-sig",errors="replace");marker="GStreamer launching (EOS enabled); attempt="
    req(data.count(marker)==1,"launch")
    return audit(s.read_text(encoding="utf-8-sig",errors="replace"),data.split(marker,1)[1])

def fixture():
    s=[];r=[]
    for track in (0,1):
        for n in range(330):
            i=track*512+n;t=n*1_000_000_000//15;rtp=n*6000
            marker={30:0,75:1,135:2}.get(n,3)
            s.extend([f"C545D_RTP_SOURCE_RAW,track={track},id={i},running={t}",f"C545D_FRAME_SOURCE,track={track},id={i},marker={marker},offset_ns={t},pts_ns={t}",f"C545D_RTP_SOURCE_PAY,track={track},ssrc={track+1},seq={n},rtp={rtp},running={t},pts={t}"])
            for st in ("jitter_in","jitter_out"):
                r.append(f"C545D_RTP_PACKET,stage={st},group=test{track},ssrc={track+1},seq={n},rtp={rtp},pts={t},dts={t},running={t}")
            r.append(f"C545D_JITTER_STATE,ssrc={track+1},seq={n},rtp={rtp},mode=1,offset=0")
    return "\n".join(s),"\n".join(r)
def selftest():
    import contextlib,io
    s,r=fixture()
    with contextlib.redirect_stdout(io.StringIO()):
        req(audit(s,r),"fixture_positive")
        req(not audit(s,r.replace("C545D_JITTER_STATE,ssrc=1,seq=75,rtp=450000,mode=1,offset=0","")),"fixture_missing")
        try:audit(s,r+"\n"+r.splitlines()[0])
        except ValueError:pass
        else:raise ValueError("fixture_duplicate")
    print("C545D_NTP_PACKET_SELFTEST_PASS,positive=1,negative=2")
if __name__=="__main__":
    try:
        if sys.argv[1:]==["--selftest"]:selftest()
        else:sys.exit(0 if main() else 3)
    except ValueError as e:
        reason=str(e)
        print("C545D_NTP_PACKET_FAIL,reason="+(reason if re.fullmatch(r"[a-z_]+",reason) else "invalid"))
        sys.exit(3)
    except Exception:
        print("C545D_NTP_PACKET_FAIL,reason=unexpected")
        sys.exit(3)
