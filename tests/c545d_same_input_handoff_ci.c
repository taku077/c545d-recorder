/* CI-only proposed output handoff contract. No I/O or production authority.
 * The caller must establish input identity, clock/segment continuity, actual
 * output EOS and independent file integrity. Never call legacy epoch_seal
 * with a live input. This test deliberately leaves the old epoch DRAINING.
 */
#include "c545d_same_input_handoff_ci.h"
#include "../native/recorder/c545d_bus_gate.h"
#include <assert.h>
#include <stdio.h>

static void seed(C545dEpochGate *e) {
    assert(c545d_epoch_begin(e,1));
    assert(c545d_epoch_fragment(e,1,true));
    for(unsigned k=0;k<3;k++) assert(c545d_epoch_accept(e,1,k));
    assert(c545d_epoch_request_audio_ownership_loss(e,1,4,true));
}
static void finish_output(C545dEpochGate *e) {
    for(unsigned k=0;k<3;k++) assert(c545d_epoch_track_eos(e,1,k));
    assert(c545d_epoch_fragment(e,1,false));
    assert(c545d_epoch_output_eos(e,1));
}
/* Exercise exact names at the owned bus boundary; no synthetic file or
 * permission to claim actual MP4 coverage. Default 10-digit path unchanged. */
static void fragment_width_selftest(void) {
    const char *prefix="C:\\fixture folder\\2026-12-09_21-55-00-123_";
    char name[C545D_FRAGMENT_PATH_CAP], wrong[C545D_FRAGMENT_PATH_CAP];
    int pipeline=0,mux=0,other=0;
    for(unsigned width=5; width<=10; width+=5) {
        C545dEpochGate e={0}; C545dBusGate b={0};
        assert(c545d_epoch_begin(&e,1));
        assert(!c545d_bus_bind_width(&b,&e,&pipeline,&mux,prefix,6));
        assert(width==10 ? c545d_bus_bind(&b,&e,&pipeline,&mux,prefix) :
                           c545d_bus_bind_width(&b,&e,&pipeline,&mux,prefix,width));
        assert(!c545d_bus_bind_width(&b,&e,&pipeline,&mux,prefix,width));
        assert(c545d_fragment_format(name,sizeof name,prefix,width,0));
        assert(!strcmp(name,width==5 ? "C:\\fixture folder\\2026-12-09_21-55-00-123_00000.mp4" :
                                       "C:\\fixture folder\\2026-12-09_21-55-00-123_0000000000.mp4"));
        assert(c545d_bus_event(&b,&e,1,&mux,C545D_BUS_OPEN,0,name,1));
        assert(c545d_bus_event(&b,&e,1,&mux,C545D_BUS_CLOSE,0,name,2));
        assert(c545d_fragment_format(name,sizeof name,prefix,width,1));
        assert(c545d_bus_event(&b,&e,1,&mux,C545D_BUS_OPEN,1,name,2));
        assert(c545d_bus_event(&b,&e,1,&mux,C545D_BUS_CLOSE,1,name,3));
        assert(c545d_fragment_complete(&b.fragments,&e));
        assert(c545d_epoch_request(&e,C545D_E_OPERATOR));
        for(unsigned k=0;k<3;k++)assert(c545d_epoch_track_eos(&e,1,k));
        assert(c545d_bus_event(&b,&e,1,&pipeline,C545D_BUS_EOS,0,NULL,0));
        assert(e.output_eos&&e.closed_fragments==2);
        for(unsigned fault=0;fault<4;fault++){
            C545dEpochGate x={0}; C545dBusGate y={0};
            assert(c545d_epoch_begin(&x,1));
            assert(c545d_bus_bind_width(&y,&x,&pipeline,&mux,prefix,width));
            assert(c545d_fragment_format(name,sizeof name,prefix,width,0));
            assert(c545d_fragment_format(wrong,sizeof wrong,prefix,width==5?10:5,0));
            assert(!c545d_bus_event(&y,&x,fault==1?2:1,fault==2?&other:&mux,
                     C545D_BUS_OPEN,fault==3?1:0,fault==0?wrong:name,1));
            assert(x.phase==C545D_E_FAILED&&x.opened_fragments==0);
        }
    }
    assert(c545d_fragment_format(name,sizeof name,prefix,5,99999));
    assert(!c545d_fragment_format(name,sizeof name,prefix,5,100000));
    assert(c545d_fragment_format(name,sizeof name,prefix,10,100000));
    assert(!c545d_fragment_format(name,sizeof name,"C:\\bad%prefix_",5,0));
    assert(!c545d_fragment_format(name,4,prefix,5,0));
    puts("C545D_FRAGMENT_WIDTH_CONTRACT_PASS,widths=5/10,closed_each=2,negative_bus=8,actual_mp4=0,publication=0");
}
int main(void) {
    fragment_width_selftest();
    const uint64_t end[3]={1000,1100,1200};
    unsigned rejected=0;
    for(unsigned i=0;i<=18;i++) {
        C545dEpochGate e={0}; Handoff h={0};
        seed(&e);
        assert(handoff_begin(&h,&e,7,9,100,240,end));
        assert(!handoff_begin(&h,&e,7,9,100,240,end));
        if(i!=1) finish_output(&e);
        Evidence v={0};
        v.input_id=7;v.domain_id=9;v.now=200;v.next_generation=2;
        v.first_ref[0]=1000;v.first_ref[1]=1100;v.first_ref[2]=1240;
        v.input_healthy=v.continuity_proven=v.output_empty=v.output_null=v.hash_verified=true;
        v.ready_mask=7;
        switch(i) {
        case 2:v.stop=true;break;
        case 3:v.pressure=true;break;
        case 4:v.now=340;break;
        case 5:v.now=99;break;
        case 6:v.input_id=8;break;
        case 7:v.domain_id=10;break;
        case 8:v.continuity_proven=false;break;
        case 9:v.input_healthy=false;break;
        case 10:v.output_empty=false;break;
        case 11:v.output_null=false;break;
        case 12:v.hash_verified=false;break;
        case 13:v.ready_mask=3;break;
        case 14:v.first_ref[2]=1199;break;
        case 15:v.next_generation=3;break;
        case 16:++e.accepted[2];break;
        case 17:assert(c545d_epoch_request(&e,C545D_E_DOMAIN));break;
        case 18:assert(c545d_epoch_request(&e,C545D_E_OPERATOR));break;
        }
        assert(!c545d_epoch_accept(&e,1,2));
        assert(!c545d_epoch_resume(&e,2));
        assert(!c545d_epoch_seal(&e,1,true,false));
        C545dEpochGate before=e;
        bool ready=handoff_take(&h,&e,&v);
        assert(ready==(i==0));
        if(!ready) rejected++;
        assert(!handoff_take(&h,&e,&v));
        assert(!memcmp(&before,&e,sizeof e));
        assert(e.phase==C545D_E_DRAINING);
    }
    C545dEpochGate e={0}; Handoff h={0};
    seed(&e);
    assert(!handoff_begin(&h,&e,0,9,100,240,end));
    assert(!handoff_begin(&h,&e,7,9,100,0,end));
    assert(!handoff_begin(&h,&e,7,9,UINT64_MAX-10,240,end));
    assert(c545d_epoch_request(&e,C545D_E_OPERATOR));
    assert(!handoff_begin(&h,&e,7,9,100,240,end));
    assert(rejected==18);
    puts("C545D_SAME_INPUT_CONTRACT_PASS,positive=1,negative=22,one_use=1,legacy_seal_unchanged=1,actual_rtsp=0,actual_mp4=0,publication=0");
    return 0;
}
