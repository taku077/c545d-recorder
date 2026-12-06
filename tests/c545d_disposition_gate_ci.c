/* Deterministic lifecycle/disposition controls. No media or host I/O.
 * Values representing observed partial coverage are not production thresholds. */
#include "../native/recorder/c545d_disposition_gate.h"
#include <stdio.h>
#define CHECK(v) do { ++checks; if (!(v)) { fprintf(stderr,"FAIL line=%d\n",__LINE__); return 1; } } while(0)
#define CLASSIFY(x) c545d_media_disposition(&e,&f,&(x))
int main(void) {
    unsigned checks=0;
    C545dEpochGate e={0};
    C545dFragmentGate f={0};
    C545dMediaEvidence m={0},x;
    CHECK(c545d_epoch_begin(&e,3));
    CHECK(c545d_fragment_begin(&f,&e,"C:/fixture/segment-"));
    for (unsigned i=0;i<3;++i) {
        char path[64];
        int n=snprintf(path,sizeof path,"C:/fixture/segment-%010u.mp4",i);
        CHECK(n>0 && (size_t)n<sizeof path);
        uint64_t t=(uint64_t)i*UINT64_C(4000000000);
        CHECK(c545d_fragment_event(&f,&e,3,i,path,t,true));
        CHECK(c545d_fragment_event(&f,&e,3,i,path,t+UINT64_C(4000000000),false));
    }
    m.generation=3;m.fragment_id=2;
    m.identity_verified=true;m.bytes_verified=true;m.decoded_present_media=true;
    m.admitted_identity_coverage=true;m.interval_evidence_valid=true;
    m.fault_associated=true;m.video_present=true;m.observed_partial_coverage=true;
    CHECK(CLASSIFY(m)==C545D_RETAIN_UNQUALIFIED);
    C545dEpochGate active=e;
    CHECK(c545d_epoch_request(&e,C545D_E_STALL));
    /* An operator stop may supersede the reason, but not erase a separately
       observed source fault in this fragment. */
    CHECK(c545d_epoch_request(&e,C545D_E_OPERATOR));
    for(unsigned i=0;i<3;++i) CHECK(c545d_epoch_track_eos(&e,3,i));
    CHECK(c545d_epoch_output_eos(&e,3));
    CHECK(CLASSIFY(m)==C545D_RETAIN_UNQUALIFIED);
    CHECK(c545d_epoch_seal(&e,3,true,true));
    CHECK(CLASSIFY(m)==C545D_RETAIN_FAULT_PARTIAL_CANDIDATE);
    CHECK(!c545d_epoch_recoverable(&e));
    /* Empty-audio tail after admitted audio end. No missing admitted audio
       may be silently reclassified as a verified partial candidate. */
    x=m;x.admitted_audio_intersections=1;
    CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    /* Partial audio coverage in a file containing both tracks. */
    x=m;x.audio_present=true;x.admitted_audio_intersections=84;
    CHECK(CLASSIFY(x)==C545D_RETAIN_FAULT_PARTIAL_CANDIDATE);
    /* An earlier independently normal file in a fault-associated epoch
       is not automatically degraded; existing normal gate is necessary. */
    x=m;x.fragment_id=0;x.fault_associated=false;x.audio_present=true;
    x.observed_partial_coverage=false;x.strict_normal_pass=true;
    CHECK(CLASSIFY(x)==C545D_RETAIN_NORMAL_CANDIDATE);
    x.strict_normal_pass=false;
    CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.strict_normal_pass=true;
    CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.audio_present=true;x.strict_normal_pass=true;
    CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.fault_associated=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.generation=2;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.fragment_id=3;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.identity_verified=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.bytes_verified=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.decoded_present_media=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.admitted_identity_coverage=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.interval_evidence_valid=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.video_present=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    x=m;x.observed_partial_coverage=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
    C545dEpochGate before=e;
    C545dFragmentGate old=f;
    CHECK(CLASSIFY(m)==C545D_RETAIN_FAULT_PARTIAL_CANDIDATE);
    CHECK(!memcmp(&before,&e,sizeof e)&&!memcmp(&old,&f,sizeof f));
    /* Exercise the actual qualified audio reason APIs, not fabricated
       sealed states. Neither reason changes the strict normal predicate. */
    for(unsigned mode=0;mode<2;++mode){
        e=active;
        for(unsigned i=0;i<3;++i) CHECK(c545d_epoch_accept(&e,3,i));
        CHECK(mode?c545d_epoch_request_audio_ownership_loss(&e,3,4,true):
                   c545d_epoch_request_audio_loss(&e,3,4,true));
        CHECK(CLASSIFY(m)==C545D_RETAIN_UNQUALIFIED);
        for(unsigned i=0;i<3;++i) CHECK(c545d_epoch_track_eos(&e,3,i));
        CHECK(c545d_epoch_output_eos(&e,3));
        CHECK(CLASSIFY(m)==C545D_RETAIN_UNQUALIFIED);
        CHECK(c545d_epoch_seal(&e,3,true,true));
        CHECK(c545d_epoch_recoverable(&e));
        CHECK(CLASSIFY(m)==C545D_RETAIN_FAULT_PARTIAL_CANDIDATE);
        x=m;x.audio_present=true;x.admitted_audio_intersections=1;
        CHECK(CLASSIFY(x)==C545D_RETAIN_FAULT_PARTIAL_CANDIDATE);
        x=m;x.admitted_audio_intersections=1;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
        x=m;x.fault_associated=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
        x=m;x.admitted_identity_coverage=false;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
        x=m;x.strict_normal_pass=true;CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
        x=m;x.audio_present=true;x.strict_normal_pass=true;
        CHECK(CLASSIFY(x)==C545D_RETAIN_UNQUALIFIED);
        before=e;old=f;
        CHECK(CLASSIFY(m)==C545D_RETAIN_FAULT_PARTIAL_CANDIDATE);
        CHECK(!memcmp(&before,&e,sizeof e)&&!memcmp(&old,&f,sizeof f));
        /* A later mux failure overrides qualified audio recovery. */
        CHECK(c545d_epoch_request(&e,C545D_E_MUX_REFUSAL));
        CHECK(CLASSIFY(m)==C545D_RETAIN_UNQUALIFIED);
        CHECK(!c545d_epoch_recoverable(&e));
    }
    c545d_epoch_fail(&e);
    CHECK(CLASSIFY(m)==C545D_RETAIN_UNQUALIFIED);
    CHECK(c545d_media_disposition(NULL,&f,&m)==C545D_RETAIN_UNQUALIFIED);
    CHECK(c545d_media_disposition(&e,NULL,&m)==C545D_RETAIN_UNQUALIFIED);
    CHECK(c545d_media_disposition(&e,&f,NULL)==C545D_RETAIN_UNQUALIFIED);
    printf("C545D_DISPOSITION_GATE_PASS,checks=%u,publication=0,recovery_change=0,media_io=0\n",checks);
    return 0;
}
