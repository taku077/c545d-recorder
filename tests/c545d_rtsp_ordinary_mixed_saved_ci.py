"""Saved synthetic Windows CI numeric replay, not a raw wire replay.
Source: run 46653340758 / job 142663086095. Only right-track numeric
records; identical repeated log dumps collapsed at extraction, not at verify.
"""
import contextlib
import io
import json
from pathlib import Path

from c545d_rtsp_hold_fault_verify_ci import verify

def check():
    fixture=json.loads(Path(__file__).with_name("c545d_rtsp_ordinary_mixed_saved_ci.json").read_text(encoding="utf-8"))
    if fixture["source_job"]!=142663086095 or fixture["scope"]!="synthetic_rtsp_numeric_replay_only":
        raise RuntimeError("fixture identity")
    source,receiver,output=(fixture[k] for k in ("source","receiver","output"))
    def run(s,r,o):
        stream=io.StringIO()
        with contextlib.redirect_stdout(stream):
            result=verify(s,r,o)
        return result,stream.getvalue().splitlines()
    result,markers=run(source,receiver,output)
    required={"C545D_ORDINARY_SUSPECT_MIXED_ORACLE,track=1,row=50,span_ns=638777,publication=0",
              "C545D_CONSECUTIVE_SUSPECT_ORACLE,ordinary=28,injected=11,publication=0",
              "C545D_SHADOW_ORACLE,rows=39,inside=39,publication=0",
              "C545D_SHADOW_RECOVERY_ORACLE,rows=31,inside=31,publication=0"}
    if result!=(0,1) or not required.issubset(markers):
        raise RuntimeError(f"positive saved replay rejected: {result} {markers}")
    proof=next(x for x in receiver if x.startswith("C545D_NATIVE_PACKET_ATTR,"))
    attr=next(x for x in receiver if x.startswith("C545D_HOLD_ATTRIBUTED,"))
    predecessor=next(x for x in receiver if x.startswith("C545D_RECEIVER_CLOCK_MARKER,") and ",tick=1703428892,seq=21750," in x)
    parsed=next(x for x in output if x.startswith("C545D_HOLD_REFERENCE,track=1,row=50,"))
    cases=[
        (source,[x for x in receiver if x!=proof],output),
        (source,receiver+[proof],output),
        (source,[x.replace(",valid=5,",",valid=4,") if x==proof else x for x in receiver],output),
        (source,[x.replace(",boundary=1,",",boundary=0,") if x==proof else x for x in receiver],output),
        (source,[x for x in receiver if x!=attr],output),
        (source,receiver+[attr],output),
        (source,[x for x in receiver if x!=predecessor],output),
        (source,receiver,[x.replace(",count=2,",",count=1,") if x==parsed else x for x in output]),
    ]
    for i,(s,r,o) in enumerate(cases,1):
        if run(s,r,o)[0]!=(0,0):
            raise RuntimeError(f"unsafe accepted mutation {i}")
    print("C545D_ORDINARY_MIXED_SAVED_SELFTEST_PASS,cases=9,accepted=1,rejected=8,repaired=39,recovered=31,wire_live=0,publication=0")

if __name__=="__main__":
    check()
