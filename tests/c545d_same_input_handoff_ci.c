/* CI-only proposed output handoff contract. No I/O or production authority.
 * The caller must establish input identity, clock/segment continuity, actual
 * output EOS and independent file integrity. Never call legacy epoch_seal
 * with a live input. This test deliberately leaves the old epoch DRAINING.
 */
#include "../native/recorder/c545d_epoch_gate.h"
#include <assert.h>
#include <stdio.h>

typedef struct {
    uint64_t generation, input_id, domain_id, started, budget;
    uint64_t accepted[3], end_ref[3];
    bool armed, consumed;
} Handoff;

typedef struct {
    uint64_t input_id, domain_id, now, next_generation, first_ref[3];
    bool input_healthy, continuity_proven, output_empty, output_null;
    bool hash_verified, stop, pressure;
    unsigned ready_mask;
} Evidence;

static bool handoff_begin(Handoff *h, const C545dEpochGate *e,
        uint64_t input_id, uint64_t domain_id, uint64_t now,
        uint64_t budget, const uint64_t end_ref[3]) {
    if (!h || h->armed || h->consumed || !e || !end_ref || !input_id || !domain_id ||
        !budget || budget > UINT64_MAX-now || e->generation == UINT64_MAX ||
        !e->generation || e->phase != C545D_E_DRAINING ||
        e->reason != C545D_E_AUDIO_OWNERSHIP_LOSS || e->stop_latched ||
        e->output_eos || !e->opened_fragments) return false;
    for (unsigned k=0;k<3;k++)
        if (!e->accepted[k] || !end_ref[k] || end_ref[k]==UINT64_MAX) return false;
    h->generation=e->generation; h->input_id=input_id; h->domain_id=domain_id;
    h->started=now; h->budget=budget;
    memcpy(h->accepted,e->accepted,sizeof h->accepted);
    memcpy(h->end_ref,end_ref,sizeof h->end_ref);
    h->armed=true; return true;
}

/* Single-use decision AFTER the old output was closed. A false result must
 * never authorize a new owner; dispose of held media and use normal cleanup.
 * The caller supplies the bounded hold budget from observed track headroom,
 * not from the ordinary output EOS timeout. This does not prove no loss. */
static bool handoff_take(Handoff *h, const C545dEpochGate *e, const Evidence *v) {
    if (!h || !h->armed || h->consumed) return false;
    h->armed=false; h->consumed=true;
    if (!e || !v || e->generation!=h->generation ||
        e->phase!=C545D_E_DRAINING || e->reason!=C545D_E_AUDIO_OWNERSHIP_LOSS ||
        e->stop_latched || v->stop || v->pressure || !v->input_healthy ||
        !v->continuity_proven || v->input_id!=h->input_id || v->domain_id!=h->domain_id ||
        v->next_generation!=h->generation+1 || v->now<h->started ||
        v->now-h->started>=h->budget || v->ready_mask!=7 ||
        !v->output_empty || !v->output_null || !v->hash_verified ||
        !e->output_eos || e->eos_mask!=C545D_EPOCH_ALL || !e->opened_fragments ||
        e->opened_fragments!=e->closed_fragments ||
        memcmp(e->accepted,h->accepted,sizeof h->accepted)) return false;
    for (unsigned k=0;k<3;k++)
        if (v->first_ref[k]<h->end_ref[k] || v->first_ref[k]==UINT64_MAX) return false;
    return true;
}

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
int main(void) {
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
