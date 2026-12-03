import ctypes as C
from ctypes.util import find_library
G=C.CDLL(find_library('gstreamer-1.0'))
P=C.c_void_p; U=C.c_uint64; S=C.c_size_t

def api(n, result, *args):
    f=getattr(G,n); f.restype=result; f.argtypes=list(args); return f
init=api('gst_init',None,P,P)
new=api('gst_buffer_new_allocate',P,P,S,P)
copy=api('gst_buffer_copy',P,P)
fill=api('gst_buffer_fill',S,P,S,P,S)
extract=api('gst_buffer_extract',S,P,S,P,S)
unref=api('gst_mini_object_unref',None,P)
caps=api('gst_caps_from_string',P,C.c_char_p)
add=api('gst_buffer_add_reference_timestamp_meta',P,P,P,U,U)
remove=api('gst_buffer_remove_meta',C.c_int,P,P)
meta_type=api('gst_reference_timestamp_meta_api_get_type',S)
iterate=api('gst_buffer_iterate_meta_filtered',P,P,C.POINTER(P),S)
sample_new=api('gst_sample_new',P,P,P,P,P)
sample_buffer=api('gst_sample_get_buffer',P,P)
capstr=api('gst_caps_to_string',P,P)
F=C.CDLL(find_library('glib-2.0')).g_free; F.argtypes=[P]; F.restype=None
class Meta(C.Structure):
    _fields_=[('flags',C.c_uint),('info',P)]
class Ref(C.Structure):
    _fields_=[('meta',Meta),('reference',P),('timestamp',U),('duration',U)]
def rows(b):
    it=P(); out=[]
    while (m:=iterate(b,C.byref(it),meta_type())):
        r=C.cast(m,C.POINTER(Ref)).contents
        s=capstr(r.reference)
        try: out.append((C.string_at(s),r.timestamp,r.duration))
        finally: F(s)
    return out

def data(b):
    v=C.create_string_buffer(64); assert extract(b,0,v,64)==64; return v.raw
init(None,None)
basecap=caps(b'timestamp/x-ntp, host=(string)fixture-a')
othercap=caps(b'timestamp/x-ntp, host=(string)fixture-b')
rawcap=caps(b'video/x-raw, format=(string)I420, width=(int)8, height=(int)8')
assert basecap and othercap and rawcap
N=100
for i in range(N):
    original=new(None,64,None); assert original
    raw=bytes(range(64)); v=C.create_string_buffer(raw); assert fill(original,0,v,64)==64
    stamp=10_000_000_000+i*66_666_667; dur=66_666_667
    assert add(original,basecap,stamp,dur)
    baseline=rows(original); assert len(baseline)==1
    for variant in ('identical','timestamp','duration','caps','missing'):
        b=copy(original); assert b and b!=original
        assert rows(b)==baseline and data(b)==raw
        if variant=='missing':
            it=P(); m=iterate(b,C.byref(it),meta_type()); assert m and remove(b,m); expected=[]
        else:
            ref=othercap if variant=='caps' else basecap
            ts=stamp+1 if variant=='timestamp' else stamp
            d=dur+1 if variant=='duration' else dur
            assert add(b,ref,ts,d)
            expected=baseline+[(baseline[0][0] if variant!='caps' else b'timestamp/x-ntp, host=(string)fixture-b',ts,d)]
        assert rows(b)==expected,(variant,rows(b),expected)
        s=sample_new(b,rawcap,None,None); assert s
        unref(b)
        assert rows(sample_buffer(s))==expected and data(sample_buffer(s))==raw
        assert rows(original)==baseline and data(original)==raw
        unref(s)
        assert rows(original)==baseline and data(original)==raw
    unref(original)
for p in (basecap,othercap,rawcap): unref(p)
print(f'GStreamer local copy/lifetime control: iterations={N}, identical={N}, timestamp_conflict={N}, duration_conflict={N}, caps_conflict={N}, missing={N}, original_preserved={5*N}, sample_lifetime={5*N}')
