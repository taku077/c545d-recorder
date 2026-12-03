"""Linux finite GStreamer output failure control; synthetic video only."""
import ctypes as C
from ctypes.util import find_library
import hashlib
import pathlib
import subprocess
import tempfile
import time
import sys

P=C.c_void_p; S=C.c_char_p; Q=C.c_uint64; U=C.c_uint
G=C.CDLL(find_library('gstreamer-1.0'))
L=C.CDLL(find_library('glib-2.0'))
O=C.CDLL(find_library('gobject-2.0'))
def bind(lib,name,args,ret=None):
    f=getattr(lib,name);f.argtypes=args;f.restype=ret;return f
bind(G,'gst_init',[P,P])(None,None)
parse=bind(G,'gst_parse_launch',[S,C.POINTER(P)],P)
state=bind(G,'gst_element_set_state',[P,C.c_int],C.c_int)
getstate=bind(G,'gst_element_get_state',[P,C.POINTER(C.c_int),C.POINTER(C.c_int),Q],C.c_int)
get=bind(G,'gst_bin_get_by_name',[P,S],P)
bus=bind(G,'gst_element_get_bus',[P],P)
pop=bind(G,'gst_bus_timed_pop_filtered',[P,Q,U],P)
struct=bind(G,'gst_message_get_structure',[P],P)
structname=bind(G,'gst_structure_get_name',[P],S)
structstr=bind(G,'gst_structure_to_string',[P],P)
munref=bind(G,'gst_mini_object_unref',[P]);unref=bind(G,'gst_object_unref',[P]);free=bind(L,'g_free',[P]);errfree=bind(L,'g_error_free',[P]);dup=bind(L,'g_strdup',[S],P)
CB=C.CFUNCTYPE(P,P,U,P)
connect=bind(O,'g_signal_connect_data',[P,S,CB,P,P,U],C.c_ulong)
disconnect=bind(O,'g_signal_handler_disconnect',[P,C.c_ulong])

def run(root,fail_at):
    err=P();pipe=parse(b'videotestsrc num-buffers=75 ! video/x-raw,format=I420,width=160,height=96,framerate=15/1 ! x264enc tune=zerolatency key-int-max=15 ! h264parse ! splitmuxsink name=m max-size-time=2000000000 max-size-bytes=0 async-finalize=false',C.byref(err))
    if err.value:
        errfree(err)
        if pipe:unref(pipe)
        raise RuntimeError('parse')
    assert pipe
    m=get(pipe,b'm');b=bus(pipe);assert m and b
    @CB
    def loc(_mux,idx,_data):
        p=root/('absent' if fail_at is not None and idx>=fail_at else '')/f'segment-{idx:010d}.mp4'
        return dup(str(p).encode())
    token=connect(m,b'format-location',loc,None,None,0);assert token
    events=[];terminal=None;first_hash=None
    try:
        ret=state(pipe,4)
        deadline=time.monotonic()+20
        while time.monotonic()<deadline:
            msg=pop(b,500000000,1|2|(1<<15))
            if not msg:continue
            try:
                s=struct(msg)
                if not s:terminal='EOS';break
                name=structname(s).decode()
                if name=='GstMessageError':terminal='ERROR';break
                if name in ('splitmuxsink-fragment-opened','splitmuxsink-fragment-closed'):
                    t=structstr(s)
                    try:events.append(C.string_at(t).decode())
                    finally:free(t)
                    if name=='splitmuxsink-fragment-closed' and first_hash is None:
                        first_hash=hashlib.sha256((root/'segment-0000000000.mp4').read_bytes()).hexdigest()
            finally:munref(msg)
        assert terminal==('ERROR' if fail_at is not None else 'EOS'),(terminal,ret,events)
    finally:
        state(pipe,1);current=C.c_int();pending=C.c_int()
        stopped=getstate(pipe,C.byref(current),C.byref(pending),3000000000)!=0 and current.value==1
        disconnect(m,token);unref(m);unref(b);unref(pipe)
        assert stopped,'NULL not reached'
    files=sorted(root.glob('*.mp4'))
    frames=[]
    for p in files:
        subprocess.run(['ffmpeg','-nostdin','-v','error','-xerror','-i',str(p),'-map','0:v:0','-f','null','-'],check=True,timeout=20)
        frames.append(int(subprocess.check_output(['ffprobe','-v','error','-select_streams','v:0','-count_frames','-show_entries','stream=nb_read_frames','-of','default=nw=1:nk=1',str(p)],timeout=20)))
    closed=sum(x.startswith('splitmuxsink-fragment-closed') for x in events)
    hash_ok=bool(files) and first_hash==hashlib.sha256(files[0].read_bytes()).hexdigest()
    print('C545D_OUTPUT_CONTROL',dict(fail_at=fail_at,terminal=terminal,closed=closed,files=len(files),frames=frames,null=stopped,first_hash_unchanged=hash_ok),flush=True)
    print('\n'.join(events),flush=True)
    if fail_at==0:assert not frames and closed==0 and first_hash is None
    elif fail_at==1:assert frames==[30] and closed==1 and hash_ok
    else:assert frames==[30,30,15] and closed==3 and hash_ok
    assert not (root/'absent').exists()

if __name__=='__main__':
    if sys.platform!='linux' or len(sys.argv)!=1:raise SystemExit('Linux finite synthetic control only')
    with tempfile.TemporaryDirectory(prefix='c545d-output-control-') as d:
        for fail_at in (None,0,1):
            p=pathlib.Path(d)/str(fail_at);p.mkdir();run(p,fail_at)
