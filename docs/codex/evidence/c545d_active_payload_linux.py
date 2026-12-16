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
level_n=bind(A,'gst_app_src_get_current_level_buffers',U64,P)
level_bytes=bind(A,'gst_app_src_get_current_level_bytes',U64,P)
get_leaky=bind(A,'gst_app_src_get_leaky_type',I,P)
OK=1; DROP=0; BUFFER=16

def mk(v):
 b=new(None,4,None); assert b
 data=(C.c_ubyte*4)(v,v^0x55,v^0xaa,v^0xff)
 assert fill(b,0,data,4)==4
 return b

def read(info):
 b=getbuf(info); assert b and size(b)==4
 data=(C.c_ubyte*4)(); assert extract(b,0,data,4)==4
 v=data[0]; assert list(data)==[v,v^0x55,v^0xaa,v^0xff]
 return v

def arm(mode):
 pipeline=parse(b'appsrc name=src is-live=true format=time block=false leaky-type=none max-buffers=3 max-bytes=12 max-time=0 ! fakesink name=sink sync=false async=false',None); assert pipeline
 src=get(pipeline,b'src'); sink=get(pipeline,b'sink'); sp=pad(src,b'src'); dp=pad(sink,b'sink'); bs=bus(pipeline)
 first=T.Event(); release=T.Event(); parked=T.Event(); cv=T.Condition(); seen=[]; source=[]; rejected=[]; errors=[]
 committed=2; pending=None; terminal=False
 @CB
 def observe(_pad,info,_):
  try:
   v=read(info); seen.append(v)
   if v==1:
    first.set()
    if not release.wait(3): errors.append('prior wait expired')
   return OK
  except BaseException as e: errors.append(repr(e)); return DROP
 @CB
 def gate(_pad,info,_):
  try:
   v=read(info)
   with cv:
    source.append(v)
    if v>committed and v==pending and not terminal:
     parked.set()
     if not cv.wait_for(lambda: v<=committed or terminal,2):
      errors.append('decision wait expired'); return DROP
    if v<=committed: return OK
    if terminal and v==pending: rejected.append(v); return DROP
    errors.append(('unexpected candidate',v,committed,pending,terminal)); return DROP
  except BaseException as e: errors.append(repr(e)); return DROP
 oid=add(dp,BUFFER,observe,None,None); pid=add(sp,BUFFER,gate,None,None); assert oid and pid
 def publish(v):
  nonlocal committed,pending
  with cv:
   assert pending==v and not terminal and v==committed+1
   committed=v; pending=None; cv.notify_all()
 def propose(v):
  nonlocal pending
  with cv:
   assert pending is None and not terminal and v==committed+1
   pending=v
  assert level_n(src)<3 and level_bytes(src)<=8
  assert push(src,mk(v))==0
 def reject(v):
  nonlocal terminal
  with cv:
   assert pending==v; terminal=True; cv.notify_all()
 try:
  assert get_leaky(src)==0 and state(pipeline,4)!=0
  assert push(src,mk(1))==0 and first.wait(2)
  assert push(src,mk(2))==0 and (level_n(src),level_bytes(src))==(1,4)
  propose(3)
  assert (level_n(src),level_bytes(src))==(2,8) and source==[1]
  if mode=='reject_parked':
   release.set(); assert parked.wait(2) and seen==[1,2]
   reject(3)
  else:
   publish(3); propose(4)
   assert (level_n(src),level_bytes(src))==(3,12) and source==[1] and not parked.is_set()
   if mode=='commit_both': publish(4)
   else: reject(4)
   print(mode,'pre_release_queue',level_n(src),level_bytes(src),'committed',committed,flush=True)
   release.set()
  assert eos(src)==0
  msg=pop(bs,3_000_000_000,1); assert msg; munref(msg)
  expected={'commit_both':[1,2,3,4],'reject_queued':[1,2,3],'reject_parked':[1,2]}[mode]
  assert seen==expected and source==list(range(1,5 if mode!='reject_parked' else 4)),(seen,source)
  assert rejected==([] if mode=='commit_both' else [4 if mode=='reject_queued' else 3]) and not errors,(rejected,errors)
  assert (level_n(src),level_bytes(src))==(0,0)
  print(mode,'source',source,'sink',seen,'rejected',rejected,'queue_empty',True,'EOS',True,flush=True)
 finally:
  release.set()
  with cv: terminal=True; cv.notify_all()
  assert state(pipeline,1)!=0; actual=I(); assert getstate(pipeline,C.byref(actual),None,2_000_000_000)!=0 and actual.value==1
  remove(sp,pid); remove(dp,oid)
  for o in [sp,dp,src,sink,bs,pipeline]: unref(o)
  print(mode,'NULL',actual.value,flush=True)
print(version().decode(),flush=True)
for mode in ('commit_both','reject_queued','reject_parked'): arm(mode)
