import ctypes as C, threading as T, time, sys
G=C.CDLL('libgstreamer-1.0.so.0'); A=C.CDLL('libgstapp-1.0.so.0')
P=C.c_void_p; I=C.c_int; U=C.c_uint; UL=C.c_ulong; U64=C.c_uint64; SZ=C.c_size_t
CB=C.CFUNCTYPE(I,P,P,P)
def bind(lib,n,r,*args):
 f=getattr(lib,n); f.restype=r; f.argtypes=args; return f
init=bind(G,'gst_init',None,P,P); init(None,None)
version=bind(G,'gst_version_string',C.c_char_p)
parse=bind(G,'gst_parse_launch',P,C.c_char_p,P); get=bind(G,'gst_bin_get_by_name',P,P,C.c_char_p)
pad=bind(G,'gst_element_get_static_pad',P,P,C.c_char_p); state=bind(G,'gst_element_set_state',I,P,I)
getstate=bind(G,'gst_element_get_state',I,P,P,P,U64)
add=bind(G,'gst_pad_add_probe',UL,P,U,CB,P,P); remove=bind(G,'gst_pad_remove_probe',None,P,UL)
getbuf=bind(G,'gst_pad_probe_info_get_buffer',P,P)
size=bind(G,'gst_buffer_get_size',SZ,P); new=bind(G,'gst_buffer_new_allocate',P,P,SZ,P)
fill=bind(G,'gst_buffer_fill',SZ,P,SZ,P,SZ); extract=bind(G,'gst_buffer_extract',SZ,P,SZ,P,SZ)
munref=bind(G,'gst_mini_object_unref',None,P); unref=bind(G,'gst_object_unref',None,P)
push=bind(A,'gst_app_src_push_buffer',I,P,P); eos=bind(A,'gst_app_src_end_of_stream',I,P)
bus=bind(G,'gst_element_get_bus',P,P); pop=bind(G,'gst_bus_timed_pop_filtered',P,P,U64,U)
class ProbeInfo(C.Structure):
 _fields_=[('type',U),('id',UL),('data',P),('offset',U64),('size',U)]
BLOCK=2; BUFFER=16; OK=1; DROP=0; REMOVE=2; PASS=3

def mk(v):
 b=new(None,0 if v is None else 1,None)
 assert b
 if v is not None:
  data=C.c_ubyte(v); assert fill(b,0,C.byref(data),1)==1
 return b

def arm(mode):
 pipeline=parse(b'appsrc name=src is-live=true format=time block=false max-buffers=4 ! fakesink name=sink sync=false async=false',None); assert pipeline
 src=get(pipeline,b'src'); sink=get(pipeline,b'sink'); sp=pad(src,b'src'); dp=pad(sink,b'sink'); bs=bus(pipeline)
 first=T.Event(); release=T.Event(); parked=T.Event(); decision=T.Event(); returned=T.Event(); seen=[]; passed=[]; errors=[]; ticket_count=0; committed=False; pid=0
 @CB
 def observe(_pad,info,_):
  try:
   b=getbuf(info); n=size(b)
   if n!=1: errors.append(('sink_size',n)); return OK
   x=C.c_ubyte(); assert extract(b,0,C.byref(x),1)==1
   seen.append(x.value)
   if x.value==1:
    first.set()
    if not release.wait(3): errors.append('prior wait expired')
   return OK
  except BaseException as e: errors.append(repr(e)); return OK
 @CB
 def gate(_pad,info,_):
  nonlocal ticket_count,committed
  try:
   b=getbuf(info); n=size(b)
   if n:
    x=C.c_ubyte(); assert n==1 and extract(b,0,C.byref(x),1)==1
    passed.append(x.value); return PASS
   ticket_count+=1; parked.set()
   if not decision.wait(3): errors.append('decision wait expired'); return DROP
   if mode=='commit':
    repl=mk(3); pi=C.cast(info,C.POINTER(ProbeInfo)); assert pi.contents.data==b
    pi.contents.data=repl; munref(b); committed=True; returned.set(); return REMOVE
   returned.set(); return DROP
  except BaseException as e: errors.append(repr(e)); returned.set(); return DROP
 oid=add(dp,BUFFER,observe,None,None); assert oid
 try:
  assert state(pipeline,4)!=0
  assert push(src,mk(1))==0 and first.wait(2)
  assert push(src,mk(2))==0
  pid=add(sp,BLOCK|BUFFER,gate,None,None); assert pid
  assert push(src,mk(None))==0
  if mode=='reject_before_arrival':
   assert not parked.is_set(); decision.set(); release.set()
   assert parked.wait(2) and returned.wait(2)
  else:
   release.set(); assert parked.wait(2)
   assert seen==[1,2],seen
   decision.set(); assert returned.wait(2)
  assert eos(src)==0
  msg=pop(bs,3_000_000_000,1); assert msg
  # EOS message type from public GstMessage layout: use gst_message_get_structure? Instead bus pop only EOS/ERROR and check name via gst_message_type_get_name.
  # GstMessage type field follows GstMiniObject; use exported gst_message_parse_error only for errors not safe on EOS. bus pop filtered EOS only instead.
  munref(msg)
  assert seen==([1,2,3] if mode=='commit' else [1,2]),seen
  assert passed==[2] and ticket_count==1 and not errors,(passed,ticket_count,errors)
  assert committed==(mode=='commit')
  print(mode,'sink_ids',seen,'prior_pass',passed,'tickets',ticket_count,'replacement',committed,flush=True)
 finally:
  release.set(); decision.set(); assert state(pipeline,1)!=0; actual=I(); assert getstate(pipeline,C.byref(actual),None,2_000_000_000)!=0 and actual.value==1
  if pid and not committed: remove(sp,pid)
  remove(dp,oid)
  for o in [sp,dp,src,sink,bs,pipeline]: unref(o)
  print(mode,'NULL',actual.value,flush=True)
print(version().decode(),flush=True)
for mode in ('commit','reject_after_arrival','reject_before_arrival'): arm(mode)
