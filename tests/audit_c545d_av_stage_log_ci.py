"""Offline AV stage decomposition of the exact two-arm diagnostic, not qualification."""
import re
import sys
from pathlib import Path
P=re.compile(r"^(?:[^\t\r\n]+\t[^\t\r\n]+\t)?(?:\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z )?(C545D_[A-Z_]+,.*)$")
STAGES=("pcma_out","resample_in","resample_out","aac_in")
def require(ok,reason):
    if not ok:raise ValueError(reason)
def parse(row):
    out={}
    for f in row.split(",")[1:]:
        k,sep,v=f.partition("=")
        require(sep and k not in out,"field")
        out[k]=int(v) if re.fullmatch(r"-?\d+",v) else v
    return out
def put(d,k,v):
    require(k not in d,"duplicate")
    d[k]=v
def audit(log):
    arms=[];a=None
    for line in log.splitlines():
        m=P.fullmatch(line)
        if not m:continue
        row=m[1];tag=row.split(",",1)[0]
        if tag=="C545D_AV_DIAGNOSTIC_ARM":
            d=parse(row)
            require(len(arms)<2 and d==dict(robust=len(arms)),"order")
            a=dict(mode=len(arms),source={},audio={},video={},maps={},output={},pairs={},summary=None,trace=False,final=None)
            arms.append(a);continue
        if a is None:continue
        if tag not in ("C545D_AV_SOURCE_ABSOLUTE","C545D_AUDIO_STAGE_MARKER","C545D_SYNC_STAGE_MARKER","C545D_SYNC_STAGE_MAP","C545D_SYNC_MARKER","C545D_RTSP_SYNC_PAIR","C545D_RTSP_SYNC_SUMMARY","C545D_AV_TRACE_STATUS","C545D_AV_DIAGNOSTIC_CAPTURE_PASS","C545D_AV_DIAGNOSTIC_ARM_FAIL"):continue
        d=parse(row)
        if "robust" in d:require(d["robust"]==a["mode"],"mode")
        if tag=="C545D_AV_SOURCE_ABSOLUTE":put(a["source"],(d["track"],d["index"]),d["offset_ns"])
        elif tag=="C545D_AUDIO_STAGE_MARKER":put(a["audio"],(d["stage"],d["index"]),d["running_ns"])
        elif tag=="C545D_SYNC_STAGE_MARKER":put(a["video"],(d["stage"],d["group"],d["channel"],d["index"]),d["running_ns"])
        elif tag=="C545D_SYNC_STAGE_MAP":put(a["maps"],d["group"],d["side"])
        elif tag=="C545D_SYNC_MARKER":
            for t,k in enumerate(("left_ns","right_ns","audio_ns")):put(a["output"],(t,d["index"]),d[k])
        elif tag=="C545D_RTSP_SYNC_PAIR":put(a["pairs"],(d["index"],d["a"],d["b"]),d)
        elif tag=="C545D_RTSP_SYNC_SUMMARY":require(a["summary"] is None,"summary");a["summary"]=d
        elif tag=="C545D_AV_TRACE_STATUS":require(not a["trace"] and d["qualified"]==1,"trace");a["trace"]=True
        else:require(a["final"] is None,"final status");a["final"]=tag
    require(len(arms)==2,"arms")
    result=[]
    for a in arms:
        require(a["trace"] and a["final"] is not None,"trace/final")
        require(set(a["source"])==set(a["output"])=={(t,i) for t in range(3) for i in range(3)},"absolute coverage")
        require(set(a["audio"])=={(s,i) for s in STAGES for i in range(3)},"audio coverage")
        require(set(a["pairs"])=={(i,x,y) for i in range(3) for x,y in ((0,1),(0,2),(1,2))},"pairs")
        require(len(a["video"])==24 and len(a["maps"])==4,"video coverage")
        def v(stage,side,i):
            rows=[n for (s,g,c,j),n in a["video"].items() if s==stage and j==i and (c==side if stage=="mix_out" else a["maps"].get(g)==side and c==0)]
            require(len(rows)==1,"video mapping");return rows[0]
        rows=[];summary=dict(source_max_ns=0,recorded_max_ns=0,added_max_ns=0,elapsed_error_max_ns=0,markers=9)
        for i in range(3):
            for t in range(3):
                err=(a["output"][t,i]-a["output"][t,0])-(a["source"][t,i]-a["source"][t,0])
                summary["elapsed_error_max_ns"]=max(summary["elapsed_error_max_ns"],abs(err))
            for x,y in ((0,1),(0,2),(1,2)):
                source=a["source"][y,i]-a["source"][x,i];output=a["output"][y,i]-a["output"][x,i]
                added=output-source
                require(a["pairs"][i,x,y]==dict(index=i,a=x,b=y,source_ns=source,recorded_ns=output,added_ns=added),"pair arithmetic")
                for k,n in (("source",source),("recorded",output),("added",added)):summary[k+"_max_ns"]=max(summary[k+"_max_ns"],abs(n))
            for side in (0,1):
                source=a["source"][2,i]-a["source"][side,i]
                rx=a["audio"]["pcma_out",i]-v("rate_in",side,i)
                before=a["audio"]["aac_in",i]-v("mix_out",side,i)
                output=a["output"][2,i]-a["output"][side,i]
                d=dict(robust=a["mode"],side=side,index=i,source_ns=source,receive_added_ns=rx-source,raw_processing_added_ns=before-rx,encoded_path_added_ns=output-before,total_added_ns=output-source,pcm_to_decoded_ns=a["output"][2,i]-a["audio"]["aac_in",i],mix_to_decoded_ns=a["output"][side,i]-v("mix_out",side,i))
                require(d["receive_added_ns"]+d["raw_processing_added_ns"]+d["encoded_path_added_ns"]==d["total_added_ns"],"decomposition")
                rows.append(d)
        require(a["summary"]==summary,"independent elapsed/summary")
        result.append((rows,summary,a["final"]))
    return result
def main():
    if len(sys.argv)!=2:sys.exit(2)
    result=audit(Path(sys.argv[1]).read_text(encoding="utf-8-sig"))
    for rows,summary,final in result:
        for d in rows:print("C545D_AV_OFFLINE_STAGE,"+",".join(f"{k}={v}" for k,v in d.items()))
        print("C545D_AV_OFFLINE_SUMMARY,robust="+str(rows[0]["robust"])+","+",".join(f"{k}={v}" for k,v in summary.items())+",controller_final_pass="+str(int(final=="C545D_AV_DIAGNOSTIC_CAPTURE_PASS")))
    print("C545D_AV_OFFLINE_PASS,arms=2,absolute_elapsed_crosscheck=1,strict_sync_qualification_implied=0,release_HOLD=1")
if __name__=="__main__":main()
