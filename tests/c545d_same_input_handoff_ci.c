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

static void fresh_contract_selftest(void) {
    const uint64_t end[3]={1000000000,1100000000,1200000000};
    unsigned refused=0;
    for(unsigned i=0;i<=23;i++){
        C545dEpochGate old={0};Handoff h={0};
        seed(&old);
        assert(handoff_begin(&h,&old,7,9,100,240,end));
        if(i!=14)finish_output(&old);
        Evidence v={0};
        v.input_id=7;v.domain_id=9;v.now=200;v.next_generation=2;
        v.ready_mask=7;v.input_healthy=v.output_empty=v.output_null=v.hash_verified=true;
        /* Old cadence did not pass. Supply independent prospective proof. */
        v.continuity_proven=false;
        FreshProof p={0};p.input_id=7;p.domain_id=9;p.generation=2;
        p.old_cadence_mask=4;p.source_same_mask=7;
        p.explicit_mask[0]=p.explicit_mask[1]=7;
        p.domain_verified=p.conflict_free=p.fixture_only=true;
        for(unsigned k=0;k<3;k++){
            uint64_t d=k==2?40000000:66666666;
            v.first_ref[k]=end[k]+(k==2?50000000:0);
            p.ref[k][0]=v.first_ref[k];p.ref[k][1]=p.ref[k][0]+d;
            p.duration[k][0]=p.duration[k][1]=d;
        }
        switch(i){
        case 1:p.old_cadence_mask=0;break;
        case 2:p.old_cadence_mask=5;break;
        case 3:p.source_same_mask=3;break;
        case 4:p.explicit_mask[1]=3;break;
        case 5:p.domain_verified=false;break;
        case 6:p.conflict_free=false;break;
        case 7:p.fixture_only=false;break;
        case 8:p.input_id=8;break;
        case 9:p.domain_id=10;break;
        case 10:p.generation=3;break;
        case 11:--p.ref[2][0];break;
        case 12:p.ref[2][0]=v.first_ref[2]=end[2]-1;break;
        case 13:p.ref[2][1]+=5000001;break;
        case 15:v.now=340;break;
        case 16:v.stop=true;break;
        case 17:v.pressure=true;break;
        case 18:v.hash_verified=false;break;
        case 19:++old.accepted[2];break;
        case 20:{Evidence invalid=v;invalid.domain_id=0;
                 assert(!handoff_take(&h,&old,&invalid));break;}
        case 21:p.ref[2][1]=UINT64_MAX;break;
        case 22:p.duration[2][1]=0;break;
        case 23:p.ref[2][1]=p.ref[2][0];break;
        }
        C545dEpochGate before=old;
        bool ok=handoff_take_fresh(&h,&old,&v,&p);
        assert(ok==(i==0));
        if(!ok)refused++;
        assert(h.consumed&&!h.armed);
        assert(!handoff_take_fresh(&h,&old,&v,&p));
        assert(!handoff_take(&h,&old,&v));
        assert(!memcmp(&before,&old,sizeof old));
    }
    assert(refused==23);
    puts("C545D_FRESH_PROOF_CONTRACT_PASS,positive=1,negative=23,old_cadence_only=1,consumed_reuse=0,actual_rtsp=0,actual_mp4=0,publication=0");
}
/* A positive preflight cannot authorize admission or bypass closure.
 * Re-evaluate all early and late conditions at the only consuming call.
 * This is a numeric contract test, not an actual RTSP observation. */
static void preflight_selftest(void) {
    const uint64_t end[3]={1000,1100,1200};
    unsigned early=0,late=0;
    for(unsigned i=0;i<=21;i++){
        C545dEpochGate e={0};Handoff h={0};
        seed(&e);
        assert(handoff_begin(&h,&e,7,9,100,240,end));
        Evidence v={0};
        v.input_id=7;v.domain_id=9;v.now=200;v.next_generation=2;
        memcpy(v.first_ref,end,sizeof end);
        v.input_healthy=v.continuity_proven=true;v.ready_mask=7;
        C545dEpochGate before=e;Handoff saved=h;Evidence original=v;
        assert(handoff_preflight(&h,&e,&v));
        assert(!memcmp(&before,&e,sizeof e)&&!memcmp(&saved,&h,sizeof h)&&!memcmp(&original,&v,sizeof v));
        assert(!c545d_epoch_accept(&e,1,2));
        /* Early failures are observational only; neither old epoch nor
         * token changes. Restore evidence before testing the final call. */
        switch(i){
        case 1:v.domain_id=0;break;
        case 2:v.input_id=8;break;
        case 3:v.next_generation=3;break;
        case 4:v.now=340;break;
        case 5:v.now=99;break;
        case 6:v.stop=true;break;
        case 7:v.pressure=true;break;
        case 8:v.input_healthy=false;break;
        case 9:v.continuity_proven=false;break;
        case 10:v.ready_mask=3;break;
        case 11:v.first_ref[2]=1199;break;
        case 12:v.first_ref[2]=UINT64_MAX;break;
        case 13:++e.accepted[2];break;
        case 14:e.stop_latched=true;break;
        }
        bool input_ok=i==0||i>=15;
        C545dEpochGate changed=e;Evidence changed_v=v;
        assert(handoff_preflight(&h,&e,&v)==input_ok);
        assert(!memcmp(&changed,&e,sizeof e)&&!memcmp(&saved,&h,sizeof h)&&!memcmp(&changed_v,&v,sizeof v));
        if(!input_ok)early++;
        /* Freshly evaluate the same changed inputs after closure, unless
         * the case explicitly exercises premature take. */
        if(i!=15){
            e=before;finish_output(&e);
            if(i==13)++e.accepted[2];
            if(i==14)e.stop_latched=true;
        }
        v.output_empty=v.output_null=v.hash_verified=true;
        bool guard=i==20||i==21;
        if(i==16)v.output_empty=false;
        if(i==17)v.output_null=false;
        if(i==18)v.hash_verified=false;
        if(i==19)++e.opened_fragments;
        if(guard){v.hash_verified=i==21;v.closed_files_guarded=true;}
        bool expected=i==0||i==20;
        C545dEpochGate final_before=e;
        assert(handoff_take_impl(&h,&e,&v,guard)==expected);
        assert(!memcmp(&final_before,&e,sizeof e));
        assert(h.consumed&&!h.armed);
        assert(!handoff_preflight(&h,&e,&v)&&!handoff_take_impl(&h,&e,&v,guard));
        if(!expected)late++;
    }
    assert(early==14&&late==20);
    puts("C545D_HANDOFF_PREFLIGHT_PASS,cases=22,early_reject=14,final_reject=20,read_only=1,rechecked=1,one_use=1,actual_rtsp=0,actual_mp4=0,publication=0");
}
/* Actual no-discard graph integration is deliberately not claimed here.
 * All quantities are fixture evidence, tested without touching old bytes. */
static void pending_forward_selftest(bool guard_mode) {
    const uint64_t end[3]={1000000000,1100000000,1200000000};
    unsigned early=0,late=0;
    for(unsigned i=0;i<=(guard_mode?30u:28u);i++){
        C545dEpochGate e={0}; PendingForwardHandoff t={0};
        assert(c545d_epoch_begin(&e,1));assert(c545d_epoch_fragment(&e,1,true));
        for(unsigned k=0;k<3;k++)assert(c545d_epoch_accept(&e,1,k));
        PendingForwardProof p={0};
        p.last_audio_id=117;p.pending_id=118;p.pending_ref=end[2]+12111000;
        p.pending_duration=40000000;
        p.owned_unadmitted=p.exact_source=p.domain_verified=p.fixture_only=true;
        switch(i){
        case 1:p.pending_ref=end[2]-12111000;break;
        case 2:p.pending_id=119;break;
        case 3:p.owned_unadmitted=false;break;
        case 4:p.domain_verified=false;break;
        case 5:p.exact_source=false;break;
        case 6:p.fixture_only=false;break;
        case 7:p.pending_ref=end[2]+5000000;break;
        case 8:p.pending_duration=0;break;
        case 9:assert(c545d_epoch_request(&e,C545D_E_OPERATOR));break;
        }
        C545dEpochGate before=e;
        bool armed=pending_forward_begin(&t,&e,7,9,100,240000000,end,&p);
        assert(armed==(i==0||i>=10));
        if(!armed){assert(!memcmp(&before,&e,sizeof e));assert(!t.hold.armed);early++;continue;}
        assert(e.reason==C545D_E_CLOCK_FORWARD_PENDING);
        assert(!c545d_epoch_accept(&e,1,2));assert(!c545d_epoch_resume(&e,2));
        assert(!handoff_begin(&t.hold,&e,7,9,100,240000000,end));
        Evidence v={0};FreshProof f={0};
        v.input_id=7;v.domain_id=9;v.now=200;v.next_generation=2;
        v.ready_mask=7;v.input_healthy=v.output_empty=v.output_null=true;
        v.hash_verified=!guard_mode;v.closed_files_guarded=guard_mode;
        f.input_id=7;f.domain_id=9;f.generation=2;
        f.old_cadence_mask=4;f.source_same_mask=f.explicit_mask[0]=f.explicit_mask[1]=7;
        f.domain_verified=f.conflict_free=f.fixture_only=true;
        for(unsigned k=0;k<3;k++){
            uint64_t d=k==2?40000000:66666666;
            v.first_ref[k]=k==2?p.pending_ref:end[k];
            f.ref[k][0]=v.first_ref[k];f.ref[k][1]=f.ref[k][0]+d;
            f.duration[k][0]=f.duration[k][1]=d;
        }
        if(i!=10)finish_output(&e);
        uint64_t second=119;
        switch(i){
        case 11:v.stop=true;break;
        case 12:v.pressure=true;break;
        case 13:v.domain_id=0;break;
        case 14:f.source_same_mask=3;break;
        case 15:v.now=240000100;break;
        case 16:p.pending_id=119;break;
        case 17:second=120;break;
        case 18:p.owned_unadmitted=false;break;
        case 19:f.ref[2][0]++;v.first_ref[2]++;break;
        case 20:f.ref[2][1]--;break;
        case 21:if(guard_mode)v.closed_files_guarded=false;else v.hash_verified=false;break;
        case 22:++e.accepted[2];break;
        case 23:assert(c545d_epoch_request(&e,C545D_E_DOMAIN));break;
        case 24:assert(c545d_epoch_request(&e,C545D_E_TRANSPORT));break;
        case 25:assert(c545d_epoch_request(&e,C545D_E_OPERATOR));break;
        case 26:v.output_null=false;break;
        case 27:f.conflict_free=false;break;
        case 28:assert(c545d_epoch_seal(&e,1,true,true));
                assert(!c545d_epoch_resume(&e,2));break;
        case 29:v.hash_verified=true;break; /* both proofs claimed */
        case 30:v.hash_verified=true;v.closed_files_guarded=false;break; /* hash alone in guard mode */
        }
        before=e;
        assert(!handoff_take_fresh(&t.hold,&e,&v,&f));
        assert(t.hold.armed&&!t.hold.consumed);
        bool ok=guard_mode?pending_forward_take_impl(&t,&e,&v,&f,&p,second,true):pending_forward_take(&t,&e,&v,&f,&p,second);
        assert(ok==(i==0));if(!ok)late++;
        assert(t.hold.consumed&&!t.hold.armed);
        assert(!pending_forward_take(&t,&e,&v,&f,&p,second));
        assert(!pending_forward_take_impl(&t,&e,&v,&f,&p,second,true));
        assert(!memcmp(&before,&e,sizeof e));
    }
    assert(early==9&&late==(guard_mode?21u:19u));
    if(guard_mode)
        puts("C545D_PENDING_FORWARD_GUARD_CONTRACT_PASS,positive=1,early_reject=9,late_reject=21,one_use=1,actual_guard=0,actual_rtsp=0,actual_mp4=0,publication=0");
    else
        puts("C545D_PENDING_FORWARD_CONTRACT_PASS,positive=1,early_reject=9,late_reject=19,one_use=1,no_discard=fixture_contract,actual_rtsp=0,actual_mp4=0,publication=0");
}
/* Only classify the actual decision; no fresh authority is issued.
 * In particular a real epoch domain fault and a bad proposed domain
 * are different. Combined failures are never a sole mismatch. */
static void proposal_outcome_selftest(void) {
    const uint64_t end[3]={1000000000,1100000000,1200000000};
    for(unsigned i=0;i<20;i++){
        C545dEpochGate e={0}; Handoff h={0}; Evidence v={0};
        seed(&e);
        assert(handoff_begin(&h,&e,7,9,100,240,end));
        assert(h.outcome==HANDOFF_UNDECIDED);
        if(i!=3)finish_output(&e);
        v.input_id=7;v.domain_id=i==0?9:0;v.now=200;v.next_generation=2;
        v.ready_mask=7;
        v.input_healthy=v.continuity_proven=v.output_empty=v.output_null=v.hash_verified=true;
        memcpy(v.first_ref,end,sizeof end);
        switch(i){
        case 2:assert(c545d_epoch_request(&e,C545D_E_DOMAIN));break;
        case 4:v.stop=true;break;
        case 5:v.pressure=true;break;
        case 6:v.now=340;break;
        case 7:v.input_id=8;break;
        case 8:v.continuity_proven=false;break;
        case 9:v.input_healthy=false;break;
        case 10:v.output_empty=false;break;
        case 11:v.output_null=false;break;
        case 12:v.hash_verified=false;break;
        case 13:v.ready_mask=3;break;
        case 14:v.first_ref[2]--;break;
        case 15:v.next_generation=3;break;
        case 16:++e.accepted[2];break;
        case 17:assert(c545d_epoch_request(&e,C545D_E_OPERATOR));break;
        case 18:++e.opened_fragments;break;
        case 19:e.eos_mask=3;break;
        }
        C545dEpochGate before=e;
        assert(handoff_take(&h,&e,&v)==(i==0));
        HandoffOutcome want=i==0?HANDOFF_ACCEPTED:
            i==1?HANDOFF_REJECTED_DOMAIN_PROPOSAL:HANDOFF_REJECTED_OTHER;
        assert(h.outcome==want&&h.consumed&&!h.armed);
        assert(!memcmp(&before,&e,sizeof e));
        v.domain_id=9;
        assert(!handoff_take(&h,&e,&v)&&h.outcome==want);
        assert(!handoff_begin(&h,&e,7,9,100,240,end));
    }
    /* A caller-side manual consume is not evidence of a decision. */
    Handoff unknown={0};unknown.consumed=true;
    assert(unknown.outcome==HANDOFF_UNDECIDED);
    puts("C545D_HANDOFF_PROPOSAL_OUTCOME_PASS,accepted=1,sole_mismatch=1,other_rejected=18,unknown=1,new_authority=0,publication=0");
}
/* Requalification only models a sole bad proposal on the same healthy
 * receiver, not a genuine clock-domain failure. No media or owner commit. */
static void post_reject_selftest(bool guard_mode) {
    const uint64_t end[3]={1000000000,1100000000,1200000000};
    unsigned passed=0,denied=0;
    for(unsigned i=0;i<(guard_mode?38u:34u);i++){
        C545dEpochGate e={0}; Handoff h={0}; Evidence v={0};
        PostRejectProof p={0};
        seed(&e);
        assert(handoff_begin(&h,&e,7,9,100000000,240000000,end));
        finish_output(&e);
        v.input_id=7;v.domain_id=i==1?9:0;v.now=200000000;v.next_generation=2;
        v.ready_mask=7;
        bool original_guard=guard_mode&&i!=37,requested_guard=guard_mode;
        v.input_healthy=v.continuity_proven=v.output_empty=v.output_null=true;
        v.hash_verified=!original_guard;v.closed_files_guarded=original_guard;
        memcpy(v.first_ref,end,sizeof end);
        if(i==2)v.pressure=true;
        if(i==3){h.armed=false;h.consumed=true;}
        else assert(handoff_take_impl(&h,&e,&v,original_guard)==(i==1));
        v.domain_id=9;v.pressure=false;v.now=230000000;v.continuity_proven=false;
        p.checked_at=220000000;
        p.old_source_mask=p.retained_first_mask=p.retained_second_mask=7;
        p.receiver_unchanged=p.fresh_mapping_verified=true;
        FreshProof *f=&p.fresh;
        f->input_id=7;f->domain_id=9;f->generation=2;
        f->source_same_mask=f->explicit_mask[0]=f->explicit_mask[1]=7;
        f->fixture_only=f->domain_verified=f->conflict_free=true;
        for(unsigned k=0;k<3;k++){
            uint64_t d=k==2?40000000:66666666;
            f->ref[k][0]=end[k];f->ref[k][1]=end[k]+d;
            f->duration[k][0]=f->duration[k][1]=d;
        }
        switch(i){
        case 4:assert(c545d_epoch_request(&e,C545D_E_DOMAIN));break;
        case 5:assert(c545d_epoch_request(&e,C545D_E_OPERATOR));break;
        case 6:v.stop=true;break;
        case 7:v.pressure=true;break;
        case 8:v.now=340000000;break;
        case 9:p.checked_at=200000000;break;
        case 10:p.checked_at=v.now+1;break;
        case 11:p.receiver_unchanged=false;break;
        case 12:p.fresh_mapping_verified=false;break;
        case 13:p.old_source_mask=3;break;
        case 14:p.retained_first_mask=3;break;
        case 15:p.retained_second_mask=3;break;
        case 16:f->domain_verified=false;break;
        case 17:f->source_same_mask=3;break;
        case 18:f->explicit_mask[1]=3;break;
        case 19:f->conflict_free=false;break;
        case 20:v.input_id=8;f->input_id=8;break;
        case 21:v.domain_id=8;f->domain_id=8;break;
        case 22:v.next_generation=3;f->generation=3;break;
        case 23:f->ref[2][0]++;f->ref[2][1]++;v.first_ref[2]++;break;
        case 24:f->ref[2][1]--;break;
        case 25:f->ref[2][1]+=6000000;break;
        case 26:if(guard_mode)v.closed_files_guarded=false;else v.hash_verified=false;break;
        case 27:if(guard_mode)v.hash_verified=true;else v.closed_files_guarded=true;break;
        case 28:v.output_null=false;break;
        case 29:++e.accepted[2];break;
        case 30:++e.opened_fragments;++e.closed_fragments;break;
        case 31:e.eos_mask=3;break;
        case 32:f->old_cadence_mask=4;break;
        case 33:f->fixture_only=false;break;
        case 34:requested_guard=false;v.closed_files_guarded=false;v.hash_verified=true;break;
        case 35:requested_guard=false;break;
        case 36:v.closed_files_guarded=false;v.hash_verified=true;break;
        case 37:v.closed_files_guarded=true;v.hash_verified=false;break;
        }
        C545dEpochGate before=e;
        HandoffOutcome outcome=h.outcome;
        bool ready=guard_mode?post_reject_candidate_once_impl(&h,&e,&v,&p,requested_guard):
            post_reject_candidate_once(&h,&e,&v,&p);
        assert(ready==(i==0));
        if(ready)passed++;else denied++;
        assert(h.consumed&&!h.armed&&h.outcome==outcome);
        if(outcome==HANDOFF_REJECTED_DOMAIN_PROPOSAL)
            assert(h.requalification_spent);
        assert(!post_reject_candidate_once_impl(&h,&e,&v,&p,requested_guard));
        assert(!post_reject_candidate_once_impl(&h,&e,&v,&p,!requested_guard));
        assert(!post_reject_candidate_once(&h,&e,&v,&p));
        assert(!handoff_take(&h,&e,&v));
        assert(!handoff_begin(&h,&e,7,9,100000000,240000000,end));
        assert(!memcmp(&before,&e,sizeof e));
    }
    assert(passed==1&&denied==(guard_mode?37u:33u));
    if(guard_mode)puts("C545D_POST_REJECT_GUARD_CONTRACT_PASS,positive=1,negative=37,mode_bound=1,one_attempt=1,old_epoch_unchanged=1,actual_guard=0,actual_rtsp=0,publication=0");
    else puts("C545D_POST_REJECT_CANDIDATE_PASS,positive=1,negative=33,one_attempt=1,old_epoch_unchanged=1,new_owner=0,actual_rtsp=0,publication=0");
}
static void final_snapshot_selftest(void) {
    C545dEpochGate e={0}; Handoff h={0};
    const uint64_t end[3]={1000,1100,1200};
    seed(&e);
    assert(handoff_begin(&h,&e,7,9,100,240,end));
    finish_output(&e);
    h.armed=false;h.consumed=true;h.outcome=HANDOFF_REJECTED_DOMAIN_PROPOSAL;
    h.requalification_spent=true;h.rejected_guard_mode=true;
    C545dEpochGate same_e=e; Handoff same_h=h;
    assert(handoff_epoch_same(&e,&same_e)&&handoff_ticket_same(&h,&same_h));
    assert(!handoff_epoch_same(NULL,&e)&&!handoff_epoch_same(&e,NULL));
    assert(!handoff_ticket_same(NULL,&h)&&!handoff_ticket_same(&h,NULL));
    { C545dEpochGate changed=e; ++changed.generation; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; ++changed.accepted[0]; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; ++changed.accepted[1]; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; ++changed.accepted[2]; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; ++changed.closed_fragments; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; ++changed.opened_fragments; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; ++changed.eos_mask; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; changed.stop_latched=!changed.stop_latched; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; changed.output_eos=!changed.output_eos; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; changed.phase=C545D_E_FAILED; assert(!handoff_epoch_same(&e,&changed)); }
    { C545dEpochGate changed=e; changed.reason=C545D_E_DOMAIN; assert(!handoff_epoch_same(&e,&changed)); }
    { Handoff changed=h; ++changed.generation; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.input_id; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.domain_id; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.started; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.budget; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.accepted[0]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.accepted[1]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.accepted[2]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.end_ref[0]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.end_ref[1]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.end_ref[2]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; changed.armed=!changed.armed; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; changed.consumed=!changed.consumed; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; changed.reason=C545D_E_DOMAIN; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; changed.outcome=HANDOFF_REJECTED_OTHER; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.rejected_at; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.rejected_fragments; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.rejected_first_ref[0]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.rejected_first_ref[1]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; ++changed.rejected_first_ref[2]; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; changed.requalification_spent=!changed.requalification_spent; assert(!handoff_ticket_same(&h,&changed)); }
    { Handoff changed=h; changed.rejected_guard_mode=!changed.rejected_guard_mode; assert(!handoff_ticket_same(&h,&changed)); }
    puts("C545D_FINAL_SNAPSHOT_CONTRACT_PASS,epoch_fields=11,ticket_fields=22,actual_rtsp=0,publication=0");
}
int main(void) {
    final_snapshot_selftest();
    post_reject_selftest(false);
    post_reject_selftest(true);
    proposal_outcome_selftest();
    pending_forward_selftest(false);
    pending_forward_selftest(true);
    preflight_selftest();
    fresh_contract_selftest();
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
