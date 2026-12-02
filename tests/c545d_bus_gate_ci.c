#include "../native/recorder/c545d_bus_gate.h"
#include <assert.h>
#include <stdio.h>
/* Synthetic message values; no actual GStreamer ABI in this unit test. */
int main(void) {
    int pipeline=0,mux=0,other=0;
    const char *prefix="/private/epoch1/segment-", *path="/private/epoch1/segment-0000000000.mp4";
    for (unsigned arm=0;arm<8;arm++) {
        C545dEpochGate e={0}; C545dBusGate b={0};
        assert(c545d_epoch_begin(&e,1));
        assert(c545d_bus_bind(&b,&e,&pipeline,&mux,prefix));
        assert(c545d_bus_event(&b,&e,1,&other,C545D_BUS_OTHER,0,NULL,0));
        if (arm==1) assert(!c545d_bus_event(&b,&e,1,&other,C545D_BUS_OPEN,0,path,0));
        else if (arm==2) assert(!c545d_bus_event(&b,&e,2,&mux,C545D_BUS_OPEN,0,path,0));
        else if (arm==3) assert(!c545d_bus_event(&b,&e,1,&mux,C545D_BUS_OPEN,0,NULL,0));
        else if (arm==4) assert(!c545d_bus_event(&b,&e,1,&other,C545D_BUS_ERROR,0,NULL,0));
        else {
            assert(c545d_bus_event(&b,&e,1,&mux,C545D_BUS_OPEN,0,path,0));
            assert(c545d_epoch_request(&e,C545D_E_TRANSPORT));
            for(unsigned t=0;t<3;t++) assert(c545d_epoch_track_eos(&e,1,t));
            if (arm==5) assert(!c545d_bus_event(&b,&e,1,&pipeline,C545D_BUS_EOS,0,NULL,0));
            else {
                assert(c545d_bus_event(&b,&e,1,&mux,C545D_BUS_CLOSE,0,path,100));
                if(arm==6) assert(!c545d_bus_event(&b,&e,1,&other,C545D_BUS_EOS,0,NULL,0));
                else if(arm==7) assert(!c545d_bus_event(&b,&e,1,&mux,C545D_BUS_CLOSE,0,path,100));
                else {
                    assert(c545d_bus_event(&b,&e,1,&pipeline,C545D_BUS_EOS,0,NULL,0));
                    assert(c545d_epoch_seal(&e,1,true,true));
                    assert(c545d_epoch_recoverable(&e));
                }
            }
        }
        if(arm) {assert(e.phase==C545D_E_FAILED);assert(!c545d_epoch_recoverable(&e));}
    }
    puts("C545D_BUS_GATE_PASS,positive=1,negative=7,publication=0");
}
