#include "../native/recorder/c545d_fragment_gate.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    C545dEpochGate e = {0}; C545dFragmentGate f = {0};
    const char *prefix = "C:/private/epoch-1/segment-";
    char path[C545D_FRAGMENT_PATH_CAP];
    assert(c545d_epoch_begin(&e, 1));
    assert(!c545d_fragment_begin(&f, &e, "C:/bad%/segment-"));
    assert(c545d_fragment_begin(&f, &e, prefix));
    assert(!c545d_fragment_begin(&f, &e, prefix));
    assert(!c545d_fragment_complete(&f, &e));
    for (unsigned i=0; i<8760; ++i) {
        uint64_t t = (uint64_t)i * UINT64_C(3600000000000);
        int n = snprintf(path, sizeof path, "%s%010d.mp4", prefix, (int)i);
        assert(n>0 && (size_t)n<sizeof path);
        assert(!c545d_fragment_event(&f,&e,1,i,path,t,false));
        assert(!c545d_fragment_event(&f,&e,2,i,path,t,true));
        assert(!c545d_fragment_event(&f,&e,1,i+1,path,t,true));
        assert(!c545d_fragment_event(&f,&e,1,i,"wrong.mp4",t,true));
        assert(!c545d_fragment_event(&f,&e,1,i,path,UINT64_MAX,true));
        assert(c545d_fragment_event(&f,&e,1,i,path,t,true));
        assert(!c545d_fragment_event(&f,&e,1,i,path,t,true));
        assert(!c545d_fragment_event(&f,&e,1,i,"wrong.mp4",t,false));
        if (t) assert(!c545d_fragment_event(&f,&e,1,i,path,t-1,false));
        assert(!c545d_fragment_complete(&f,&e));
        assert(c545d_fragment_event(&f,&e,1,i,path,t+UINT64_C(3599999999999),false));
        assert(!c545d_fragment_event(&f,&e,1,i,path,t,false));
    }
    assert(c545d_fragment_complete(&f,&e));
    assert(e.opened_fragments==8760 && e.closed_fragments==8760);
    assert(c545d_epoch_request(&e,C545D_E_TRANSPORT));
    for (unsigned t=0;t<3;++t) assert(c545d_epoch_track_eos(&e,1,t));
    assert(c545d_epoch_output_eos(&e,1));
    assert(c545d_epoch_seal(&e,1,true,true));
    assert(c545d_epoch_resume(&e,2));
    assert(!c545d_fragment_complete(&f,&e));
    assert(!c545d_fragment_event(&f,&e,1,8760,path,0,true));
    f=(C545dFragmentGate){0};
    assert(c545d_fragment_begin(&f,&e,"C:/private/epoch-2/segment-"));
    assert(!c545d_fragment_event(&f,&e,2,0,"C:/private/epoch-1/segment-0000000000.mp4",0,true));
    assert(c545d_fragment_event(&f,&e,2,0,"C:/private/epoch-2/segment-0000000000.mp4",0,true));
    assert(c545d_fragment_event(&f,&e,2,0,"C:/private/epoch-2/segment-0000000000.mp4",0,false));
    assert(c545d_fragment_complete(&f,&e));
    puts("C545D_FRAGMENT_GATE_PASS,simulated_fragments=8761,wrong_path=reject,stale=reject,publication=0");
}
