"""Linux shared-pipeline EOS fault induction control, no camera or recorder."""
import ctypes as C
from ctypes.util import find_library

P = C.c_void_p
G = C.CDLL(find_library('gstreamer-1.0'))
A = C.CDLL(find_library('gstapp-1.0'))

def api(lib, name, result, *args):
    f = getattr(lib, name)
    f.restype, f.argtypes = result, list(args)
    return f

init = api(G, 'gst_init', None, P, P)
parse = api(G, 'gst_parse_launch', P, C.c_char_p, C.POINTER(P))
get = api(G, 'gst_bin_get_by_name', P, P, C.c_char_p)
state = api(G, 'gst_element_set_state', C.c_int, P, C.c_int)
wait = api(G, 'gst_element_get_state', C.c_int, P, C.POINTER(C.c_int), C.POINTER(C.c_int), C.c_uint64)
unref = api(G, 'gst_object_unref', None, P)
new = api(G, 'gst_buffer_new_allocate', P, P, C.c_size_t, P)
push = api(A, 'gst_app_src_push_buffer', C.c_int, P, P)
eos = api(A, 'gst_app_src_end_of_stream', C.c_int, P)

def check_state(element, expected):
    current = C.c_int()
    assert wait(element, C.byref(current), None, 2_000_000_000) == 1
    assert current.value == expected, current.value

def trial(target):
    error = P()
    graph = parse(b' '.join(f'appsrc name=s{k} is-live=true format=time ! fakesink async=false sync=false'.encode() for k in range(3)), C.byref(error))
    assert graph and not error
    src = [get(graph, f's{k}'.encode()) for k in range(3)]
    try:
        assert all(src)
        assert state(graph, 4) != 0
        check_state(graph, 4)
        for s in src:
            check_state(s, 4)
            b = new(None, 64, None)
            assert b and push(s, b) == 0
        if target is not None:
            assert state(src[target], 1) != 0
            check_state(src[target], 1)
            for k, s in enumerate(src):
                if k != target:
                    check_state(s, 4)
            b = new(None, 64, None)
            assert b and push(src[target], b) == -2
        flow = [eos(s) for s in src]
        assert flow == [-2 if k == target else 0 for k in range(3)], flow
    finally:
        assert state(graph, 1) != 0
        check_state(graph, 1)
        for s in src:
            if s:
                check_state(s, 1)
                unref(s)
        unref(graph)

if __name__ == '__main__':
    init(None, None)
    for target in (None, 0, 1, 2):
        for _ in range(20):
            trial(target)
        print(f'C545D_GST_LIVE_EOS_CONTROL,target={target},pass=20/20,publication=0', flush=True)
