"""Synthetic Linux videorate replay of exact hosted phase9 admitted PTS."""
import ctypes as C
from ctypes.util import find_library
P=C.c_void_p; U=C.c_uint64; Z=C.c_size_t
G=C.CDLL(find_library('gstreamer-1.0')); A=C.CDLL(find_library('gstapp-1.0'))
def api(lib,n,r,*a):
    f=getattr(lib,n); f.restype=r;f.argtypes=list(a);return f
init=api(G,'gst_init',None,P,P);version=api(G,'gst_version_string',C.c_char_p)
parse=api(G,'gst_parse_launch',P,C.c_char_p,C.POINTER(P));get=api(G,'gst_bin_get_by_name',P,P,C.c_char_p)
state=api(G,'gst_element_set_state',C.c_int,P,C.c_int);unref=api(G,'gst_object_unref',None,P)
miniunref=api(G,'gst_mini_object_unref',None,P);new=api(G,'gst_buffer_new_allocate',P,P,Z,P)
fill=api(G,'gst_buffer_fill',Z,P,Z,P,Z);extract=api(G,'gst_buffer_extract',Z,P,Z,P,Z)
push=api(A,'gst_app_src_push_buffer',C.c_int,P,P);eos=api(A,'gst_app_src_end_of_stream',C.c_int,P)
pull=api(A,'gst_app_sink_try_pull_sample',P,P,U);sink_eos=api(A,'gst_app_sink_is_eos',C.c_int,P)
getbuf=api(G,'gst_sample_get_buffer',P,P)
class Mini(C.Structure):
    _fields_=[('type',Z),('refcount',C.c_int),('lockstate',C.c_int),('flags',C.c_uint),('copy',P),('dispose',P),('free',P),('priv_uint',C.c_uint),('priv_pointer',P)]
class Buffer(C.Structure):
    _fields_=[('mini',Mini),('pool',P),('pts',U),('dts',U),('duration',U),('offset',U),('offset_end',U)]
NONE=2**64-1
# Exact PTS formula for the two extracted CI series, no source media.
def rows(side, gap=True):
    base, pivot, last = ((9768580,38,69),(28890028,42,68))[side]
    return [(i,base+min(i,pivot)*66666666+(max(0,i-pivot)*1000000000+(14 if side==0 else (15 if i==43 else 0)))//15) for i in range(106) if not gap or i<=last or i>=90]
def trial(side,gap,limit):
    desc=f'appsrc name=s format=time block=false caps="video/x-raw,format=GRAY8,width=16,height=16,framerate=15/1" ! videorate skip-to-first=true max-duplication-time={limit} ! appsink name=k sync=false async=false'
    err=P(); pipe=parse(desc.encode(),C.byref(err)); assert pipe and not err
    s=get(pipe,b's');k=get(pipe,b'k');assert s and k
    result=[]
    try:
        assert state(pipe,4)!=0
        inputs=rows(side,gap)
        for i,pts in inputs:
            b=new(None,256,None);assert b
            fields=Buffer.from_address(b)
            assert fields.pts==fields.dts==fields.duration==fields.offset==fields.offset_end==NONE, 'unexpected local ABI'
            fields.pts=pts;fields.duration=66666666
            v=C.create_string_buffer(bytes([i])*256);assert fill(b,0,v,256)==256
            assert push(s,b)==0
        assert eos(s)==0
        while True:
            sample=pull(k,2_000_000_000)
            if not sample:
                assert sink_eos(k),'timeout before EOS';break
            try:
                b=getbuf(sample);v=C.create_string_buffer(256);assert extract(b,0,v,256)==256
                assert v.raw==bytes([v.raw[0]])*256
                result.append((v.raw[0],Buffer.from_address(b).pts))
                assert len(result)<=330
            finally: miniunref(sample)
        expected={i for i,p in inputs};seen={i for i,p in result}
        assert not seen-expected
        assert all(a[1]<b[1] for a,b in zip(result,result[1:]))
        return sorted(expected-seen),len(result),len(result)-len(seen)
    finally:
        assert state(pipe,1)!=0
        unref(s);unref(k);unref(pipe)
if __name__=='__main__':
    init(None,None);print(version().decode(),flush=True)
    for side in (0,1):
        for gap,limit in ((False,300_000_000),(True,300_000_000),(True,0)):
            results=[trial(side,gap,limit) for _ in range(20)]
            assert all(r==results[0] for r in results)
            expected=[69 if side==0 else 68] if gap and limit else []
            print(side,gap,limit,results[0], 'expected',expected,flush=True)
            assert results[0][0]==expected
