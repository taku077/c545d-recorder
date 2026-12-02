"""Local Linux synthetic RTP ingress/pressure control; no RTSP or production test."""
import ctypes as C
from ctypes.util import find_library
import json
import sys
import time

P, U, Q, S = C.c_void_p, C.c_uint, C.c_uint64, C.c_char_p
G = C.CDLL(find_library('gstreamer-1.0'))
A = C.CDLL(find_library('gstapp-1.0'))
L = C.CDLL(find_library('glib-2.0'))

def bind(lib, name, args, result=None):
    f = getattr(lib, name); f.argtypes = args; f.restype = result
    return f

bind(G,'gst_init',[P,P])(None,None)
parse=bind(G,'gst_parse_launch',[S,C.POINTER(P)],P)
state=bind(G,'gst_element_set_state',[P,C.c_int],C.c_int)
get_state=bind(G,'gst_element_get_state',[P,C.POINTER(C.c_int),C.POINTER(C.c_int),Q],C.c_int)
get=bind(G,'gst_bin_get_by_name',[P,S],P)
pad=bind(G,'gst_element_get_static_pad',[P,S],P)
CB=C.CFUNCTYPE(C.c_int,P,P,P)
add=bind(G,'gst_pad_add_probe',[P,U,CB,P,P],C.c_ulong)
remove=bind(G,'gst_pad_remove_probe',[P,C.c_ulong])
set_arg=bind(G,'gst_util_set_object_arg',[P,S,S])
unref=bind(G,'gst_object_unref',[P])
munref=bind(G,'gst_mini_object_unref',[P])
get_bus=bind(G,'gst_element_get_bus',[P],P)
pop=bind(G,'gst_bus_pop_filtered',[P,U],P)
pull=bind(A,'gst_app_sink_try_pull_sample',[P,Q],P)
errfree=bind(L,'g_error_free',[P])


def run():
    # Three independent paced PCMA RTP branches, no sockets or actual cameras.
    spec=' '.join(f'audiotestsrc is-live=true samplesperbuffer=320 ! audio/x-raw,rate=8000,channels=1 ! alawenc ! rtppcmapay ! valve name=g{k} drop=false ! queue name=q{k} max-size-buffers=2 max-size-bytes=0 max-size-time=0 ! rtppcmadepay ! appsink name=s{k} sync=false async=false max-buffers=2 drop=false' for k in range(3))
    error=P(); pipeline=parse(spec.encode(),C.byref(error))
    if error.value:
        errfree(error)
        if pipeline:unref(pipeline)
        raise RuntimeError('parse failure')
    if not pipeline:raise RuntimeError('no graph')
    objs=[]; probes=[]; callbacks=[]; bus=None
    counts=[[0,0,0] for _ in range(3)] # pre-valve / post-valve / pulled
    def element(name):
        e=get(pipeline,name.encode());assert e
        objs.append(e);return e
    def observe(e,k,side,name):
        p=pad(e,name);assert p
        @CB
        def tick(_pad,_info,_data):
            counts[k][side]+=1
            return 1 # GST_PAD_PROBE_OK
        callbacks.append(tick)
        token=add(p,16|32,tick,None,None)
        if not token:unref(p);raise RuntimeError('probe attachment')
        probes.append((p,token))
    try:
        gates=[element(f'g{k}') for k in range(3)]
        sinks=[element(f's{k}') for k in range(3)]
        for k,g in enumerate(gates):
            observe(g,k,0,b'sink');observe(g,k,1,b'src')
        bus=get_bus(pipeline);assert bus
        assert state(pipeline,4)!=0
        current=C.c_int();pending=C.c_int()
        assert get_state(pipeline,C.byref(current),C.byref(pending),3_000_000_000)!=0 and current.value==4
        def phase(seconds,hold=()):
            before=[row.copy() for row in counts]
            deadline=time.monotonic()+seconds
            while time.monotonic()<deadline:
                msg=pop(bus,2) # GST_MESSAGE_ERROR
                if msg:munref(msg);raise RuntimeError('bus error')
                for k,sink in enumerate(sinks):
                    if k in hold:continue
                    sample=pull(sink,0)
                    if sample:counts[k][2]+=1;munref(sample)
                time.sleep(.005)
            return [[b-a for a,b in zip(x,y)] for x,y in zip(before,counts)]
        def report(name,delta):
            print('C545D_INGRESS_CONTROL,'+json.dumps(dict(case=name,pre_post_pull=delta,publication=0)),flush=True)
        d=phase(.8);report('baseline',d);assert all(min(x)>=8 for x in d)
        for k in range(3):
            set_arg(gates[k],b'drop',b'true')
            phase(.35) # drain data already in the local queue
            d=phase(.8);report(f'upstream_drop_{k}',d)
            assert d[k][0]>=8 and d[k][1:]==[0,0]
            assert all(min(d[j])>=8 for j in range(3) if j!=k)
            set_arg(gates[k],b'drop',b'false')
            d=phase(.6);assert all(min(x)>=5 for x in d)
        # No source-side drop. A bounded nonleaky queue and appsink fill.
        phase(.5,hold=(0,))
        d=phase(.8,hold=(0,));report('downstream_pressure',d)
        assert d[0]==[0,0,0] and all(min(d[j])>=8 for j in (1,2))
        d=phase(.8);report('pressure_released',d);assert all(min(x)>=8 for x in d)
        for gate in gates:set_arg(gate,b'drop',b'true')
        phase(.35)
        d=phase(.8);report('all_upstream_drop',d);assert all(x[0]>=8 and x[1:]==[0,0] for x in d)
        for gate in gates:set_arg(gate,b'drop',b'false')
        d=phase(.6);assert all(min(x)>=5 for x in d)
        print('C545D_INGRESS_CONTROL_PASS,isolated=3,pressure=1,global=1,publication=0',flush=True)
    finally:
        state(pipeline,1)
        current=C.c_int();pending=C.c_int()
        stopped=get_state(pipeline,C.byref(current),C.byref(pending),3_000_000_000)!=0 and current.value==1
        for p,t in probes:remove(p,t);unref(p)
        for e in objs:unref(e)
        if bus:unref(bus)
        unref(pipeline)
        if not stopped:raise RuntimeError('NULL not reached')

if __name__=='__main__':
    if sys.platform!='linux' or len(sys.argv)!=1:raise SystemExit('Linux synthetic control only')
    run()
