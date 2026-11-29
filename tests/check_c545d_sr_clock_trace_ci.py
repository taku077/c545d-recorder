"""CI-only startup report/marker ordering audit. One recorder monotonic clock.
Hook observation times, not source capture time or exact offset application."""
import os,re,sys,contextlib,io
from pathlib import Path
from check_c545d_jitter_stage_trace_ci import rows,req,unique,key,NONE

def audit(source,receiver,minimum=250):
    raw=unique(rows(source,"C545D_RTP_SOURCE_RAW",("track","id","running")),lambda r:r["id"])
    src=unique(rows(source,"C545D_FRAME_SOURCE",("track","id","marker","offset_ns","pts_ns")),lambda r:r["id"])
    pay=rows(source,"C545D_RTP_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts"))
    packets=rows(receiver,"C545D_SR_CLOCK_PACKET",("stage","ssrc","seq","rtp","us"))
    reports=rows(receiver,"C545D_SR_CLOCK_REPORT",("kind","ssrc","rtp","clock","us"))
    req(set(raw)==set(src) and 0<len(packets)<1500 and 0<len(reports)<512,"coverage")
    req(all(isinstance(r["us"],int) and r["us"]>=0 for r in packets+reports),"clock")
    stages={s:unique([r for r in packets if r["stage"]==s],key) for s in ("jitter_in","jitter_out")}
    req(sum(map(len,stages.values()))==len(packets),"stage")
    for track in (0,1):
        pp=[r for r in pay if r["track"]==track]
        req(minimum<=len(pp)<=330 and len({p["ssrc"] for p in pp})==1,"pay")
        unique(pp,key)
        ident=pp[0]["ssrc"]
        joined={}
        for i,r in src.items():
            if r["track"]!=track:continue
            t=raw[i]["running"]
            hits=[p for p in pp if p["running"]!=NONE and abs(p["running"]-t)<=2]
            if len(hits)==1 and all(key(hits[0]) in v for v in stages.values()):joined[i]=hits[0]
        print(f"C545D_SR_CLOCK_JOIN,track={track},pay={len(pp)},input={sum(key(p) in stages['jitter_in'] for p in pp)},output={sum(key(p) in stages['jitter_out'] for p in pp)},joined={len(joined)}")
        req(len(joined)>=minimum and len({key(p) for p in joined.values()})==len(joined),"join")
        for p in joined.values():
            req(stages["jitter_in"][key(p)]["us"]<=stages["jitter_out"][key(p)]["us"],"packet_order")
        wire=[r for r in reports if r["ssrc"]==ident and r["kind"]==0]
        callbacks=[r for r in reports if r["ssrc"]==ident and r["kind"]==1]
        matched=[];used=set()
        for q in callbacks:
            hits=[j for j,r in enumerate(wire) if r["rtp"]==q["rtp"] and abs(r["clock"]*1000000000//(1<<32)-q["clock"])<=1]
            if len(hits)==1:
                j=hits[0]
                req(j not in used and wire[j]["us"]<=q["us"],"report_order")
                used.add(j);matched.append((wire[j]["us"],q["us"]))
        req(len(matched)>=2,"report_coverage")
        first_wire=min(r["us"] for r in wire)
        first_sync=min(s for w,s in matched)
        for m in range(3):
            ids=sorted(i for i,r in src.items() if r["track"]==track and r["marker"]==m)
            req(ids and ids[0] in joined,"marker_join")
            k=key(joined[ids[0]])
            a=stages["jitter_in"][k]["us"];b=stages["jitter_out"][k]["us"]
            print(f"C545D_SR_CLOCK_MARKER,track={track},index={m},first_wire_minus_input_us={first_wire-a},first_sync_minus_input_us={first_sync-a},first_sync_minus_output_us={first_sync-b},matched_sync_before_input={sum(s<=a for w,s in matched)},matched_sync_before_output={sum(s<=b for w,s in matched)},hook_transit_us={b-a}")
        print(f"C545D_SR_CLOCK_COVERAGE,track={track},joined={len(joined)},wire={len(wire)},matched={len(matched)},qualification_not_implied=1")

def selftest():
    s=[];r=[]
    for track in (0,1):
        ident=track+1
        for i in range(3):
            n=track*10+i;t=i*100000000
            s.extend([f"C545D_RTP_SOURCE_RAW,track={track},id={n},running={t}",f"C545D_FRAME_SOURCE,track={track},id={n},marker={i},offset_ns={t},pts_ns={t}",f"C545D_RTP_SOURCE_PAY,track={track},ssrc={ident},seq={i},rtp={i*9000},running={t},pts={t}"])
            for stage,delay in (("jitter_in",0),("jitter_out",20)):
                r.append(f"C545D_SR_CLOCK_PACKET,stage={stage},ssrc={ident},seq={i},rtp={i*9000},us={100+i*100+delay}")
        for i in (0,1):
            r.extend([f"C545D_SR_CLOCK_REPORT,kind=0,ssrc={ident},rtp={i*9000},clock={(100+i)<<32},us={110+i*100}",f"C545D_SR_CLOCK_REPORT,kind=1,ssrc={ident},rtp={i*9000},clock={(100+i)*1000000000},us={115+i*100}"])
    def run(rr):
        out=io.StringIO()
        with contextlib.redirect_stdout(out):audit("\n".join(s),"\n".join(rr),3)
        return out.getvalue()
    out=run(r)
    req("index=0,first_wire_minus_input_us=10,first_sync_minus_input_us=15,first_sync_minus_output_us=-5,matched_sync_before_input=0,matched_sync_before_output=1,hook_transit_us=20" in out,"positive")
    for bad in (r+[r[0]],r[1:],r[:-1],[x.replace("us=120","us=90") for x in r]):
        try:run(bad)
        except ValueError:pass
        else:raise ValueError("negative")
    print("C545D_SR_CLOCK_SELFTEST_PASS,cases=5")

def main():
    if sys.argv[1:]==["--selftest"]:selftest();return
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"),"host")
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name),"stage")
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout","ownership")
    req(s.stat().st_size<=2000000 and r.stat().st_size<=4000000,"size")
    data=r.read_text(encoding="utf-8-sig",errors="replace");marker="GStreamer launching (EOS enabled); attempt="
    req(data.count(marker)==1,"launch")
    capture=data.split(marker,1)[1]
    flush=rows(capture,"C545D_SR_CLOCK_FLUSH",("rows","dropped","shutdown"))
    count=sum(l.startswith(("C545D_SR_CLOCK_PACKET,","C545D_SR_CLOCK_REPORT,")) for l in capture.splitlines())
    req(len(flush)==1 and flush[0]["rows"]==count and flush[0]["dropped"]==0 and flush[0]["shutdown"]==1,"flush")
    print(f"C545D_SR_CLOCK_FLUSH_STATUS,rows={count},dropped=0,shutdown=1")
    audit(s.read_text(encoding="utf-8-sig",errors="replace"),capture)
if __name__=="__main__":
    try:main()
    except ValueError as e:
        print("C545D_SR_CLOCK_FAIL,reason="+(str(e) if str(e) in {"coverage","clock","stage","pay","join","flush","packet_order","report_order","report_coverage","marker_join","positive","negative","host","ownership","size","launch","field","schema","duplicate"} else "invalid"))
        sys.exit(3)
    except Exception:
        print("C545D_SR_CLOCK_FAIL,reason=unexpected")
        sys.exit(3)
