#include "../native/recorder/c545d_epoch_gate.h"
#include <assert.h>
#include <stdio.h>
static void finish(C545dEpochGate *g) {
    for (unsigned t=0;t<3;t++) assert(c545d_epoch_track_eos(g,g->generation,t));
    assert(!c545d_epoch_track_eos(g,g->generation,0));
    assert(!c545d_epoch_output_eos(g,g->generation));
    assert(c545d_epoch_fragment(g,g->generation,false));
    assert(c545d_epoch_output_eos(g,g->generation));
    assert(!c545d_epoch_fragment(g,g->generation,true));
    assert(!c545d_epoch_seal(g,g->generation,false,true));
    assert(!c545d_epoch_seal(g,g->generation,true,false));
    assert(c545d_epoch_seal(g,g->generation,true,true));
}
int main(void) {
    C545dEpochGate g={0};
    assert(!c545d_epoch_begin(&g,0));
    assert(c545d_epoch_begin(&g,1));
    assert(!c545d_epoch_accept(&g,2,0));
    assert(!c545d_epoch_accept(&g,1,3));
    assert(!c545d_epoch_fragment(&g,1,false));
    assert(c545d_epoch_fragment(&g,1,true));
    for (unsigned i=0;i<8760;i++) {
        for (unsigned t=0;t<3;t++) assert(c545d_epoch_accept(&g,1,t));
        assert(c545d_epoch_fragment(&g,1,true));
        assert(c545d_epoch_fragment(&g,1,false));
    }
    assert(c545d_epoch_request(&g,C545D_E_TRANSPORT));
    assert(!c545d_epoch_accept(&g,1,0));
    assert(!c545d_epoch_output_eos(&g,1));
    finish(&g);
    assert(g.closed_fragments==8761 && g.accepted[0]==8760);
    assert(c545d_epoch_recoverable(&g));
    assert(!c545d_epoch_begin(&g,2));
    assert(!c545d_epoch_resume(&g,1));
    assert(c545d_epoch_resume(&g,2));
    assert(!c545d_epoch_accept(&g,1,0));
    assert(c545d_epoch_fragment(&g,2,true));
    assert(c545d_epoch_request(&g,C545D_E_TRANSPORT));
    finish(&g);
    assert(c545d_epoch_request(&g,C545D_E_OPERATOR));
    assert(!c545d_epoch_recoverable(&g));
    assert(!c545d_epoch_resume(&g,3));
    assert(!c545d_epoch_begin(&g,3));
    for(unsigned reason=C545D_E_TRANSPORT;reason<=C545D_E_OPERATOR;reason++) {
        g=(C545dEpochGate){0};
        assert(c545d_epoch_begin(&g,reason+1));
        assert(!c545d_epoch_fragment(&g,1,true));
        assert(c545d_epoch_fragment(&g,g.generation,true));
        assert(c545d_epoch_request(&g,(C545dEpochReason)reason));
        finish(&g);
        assert(c545d_epoch_recoverable(&g)==(reason==C545D_E_TRANSPORT));
    }
    g=(C545dEpochGate){0};
    assert(c545d_epoch_begin(&g,5));
    assert(c545d_epoch_fragment(&g,5,true));
    assert(c545d_epoch_accept(&g,5,0));
    assert(c545d_epoch_request(&g,C545D_E_TRANSPORT));
    assert(c545d_epoch_track_eos(&g,5,0));
    /* An operator stop arriving during fault drain keeps the admitted
     * data and EOS progress, but prevents the next epoch from starting. */
    assert(c545d_epoch_request(&g,C545D_E_OPERATOR));
    assert(g.reason==C545D_E_OPERATOR && g.stop_latched);
    assert(g.accepted[0]==1 && g.eos_mask==1u);
    assert(!c545d_epoch_accept(&g,5,0));
    assert(c545d_epoch_track_eos(&g,5,1));
    assert(c545d_epoch_track_eos(&g,5,2));
    assert(c545d_epoch_fragment(&g,5,false));
    assert(c545d_epoch_output_eos(&g,5));
    assert(c545d_epoch_seal(&g,5,true,true));
    assert(!c545d_epoch_resume(&g,6));

    g=(C545dEpochGate){0};
    assert(c545d_epoch_begin(&g,6));
    g.accepted[0]=UINT64_MAX;
    assert(!c545d_epoch_accept(&g,6,0));
    c545d_epoch_fail(&g);
    assert(!c545d_epoch_recoverable(&g));
    assert(!c545d_epoch_request(&g,C545D_E_OPERATOR));
    puts("C545D_EPOCH_GATE_PASS,rollovers=8760,stop_precedence=1,stale_generation=1,eos_gate=1,publication=0");
}
