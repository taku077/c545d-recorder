import ctypes as C
from ctypes.util import find_library
P=C.c_void_p; U=C.c_uint64; Z=C.c_size_t
G=C.CDLL(find_library('gstreamer-1.0')); A=C.CDLL(find_library('gstapp-1.0'))
def api(lib,n,r,*a):
 f=getattr(lib,n); f.restype=r; f.argtypes=list(a); return f
init=api(G,'gst_init',None,P,P); version=api(G,'gst_version_string',C.c_char_p)
parse=api(G,'gst_parse_launch',P,C.c_char_p,C.POINTER(P)); get=api(G,'gst_bin_get_by_name',P,P,C.c_char_p)
state=api(G,'gst_element_set_state',C.c_int,P,C.c_int); unref=api(G,'gst_object_unref',None,P)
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
def rows(side,gap=True):
 base,pivot,last=((9768580,38,69),(28890028,42,68))[side]
 return [(i,base+min(i,pivot)*66666666+(max(0,i-pivot)*1000000000+(14 if side==0 else (15 if i==43 else 0)))//15) for i in range(106) if not gap or i<=last or i>=90]
def collect(inputs,drop=False,limit=300000000):
 desc=f'appsrc name=s format=time block=false caps="video/x-raw,format=GRAY8,width=16,height=16,framerate=15/1" ! videorate skip-to-first=true max-duplication-time={limit} drop-only={str(drop).lower()} ! appsink name=k sync=false async=false'
 err=P();pipe=parse(desc.encode(),C.byref(err));assert pipe and not err
 s=get(pipe,b's');k=get(pipe,b'k');assert s and k
 result=[]
 try:
  assert state(pipe,4)!=0
  for i,pts in inputs:
   b=new(None,256,None);assert b
   fields=Buffer.from_address(b);assert fields.pts==fields.dts==fields.duration==fields.offset==fields.offset_end==NONE
   fields.pts=pts;fields.duration=66666666
   v=C.create_string_buffer(bytes([i])*256);assert fill(b,0,v,256)==256;assert push(s,b)==0
  assert eos(s)==0
  while True:
   sample=pull(k,2000000000)
   if not sample:
    assert sink_eos(k);break
   try:
    b=getbuf(sample);v=C.create_string_buffer(256);assert extract(b,0,v,256)==256
    assert v.raw==bytes([v.raw[0]])*256
    result.append((v.raw[0],Buffer.from_address(b).pts));assert len(result)<=330
   finally:miniunref(sample)
 finally:
  assert state(pipe,1)!=0;unref(s);unref(k);unref(pipe)
 return result
def trial(side,mode):
 inputs=rows(side,mode!=0)
 if mode==4: out=collect([x for x in inputs if x[0]<90])+collect([x for x in inputs if x[0]>=90])
 else:out=collect(inputs,mode==3,0 if mode==2 else 300000000)
 expected=set(i for i,p in inputs);seen=set(i for i,p in out);assert not seen-expected
 return dict(missing=sorted(expected-seen),duplicates=len(out)-len(seen),count=len(out),max_gap=max(b[1]-a[1] for a,b in zip(out,out[1:])),order_errors=sum(b[1]<=a[1] or b[0]<a[0] for a,b in zip(out,out[1:])))
if __name__=='__main__':
 init(None,None);print(version().decode(),flush=True)
 for side in (0,1):
  for mode in range(5):
   results=[trial(side,mode) for _ in range(10)]
   assert all(x==results[0] for x in results)
   print(side,mode,results[0],flush=True)
