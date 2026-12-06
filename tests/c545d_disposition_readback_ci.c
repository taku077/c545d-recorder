/* CI-only consumer of numeric lifecycle facts and independently verified
 * same-file evidence from the controlled hosted fixture. Not an I/O API. */
#include "../native/recorder/c545d_disposition_gate.h"
#include <errno.h>
#include <stdlib.h>
static bool number(const char *s,uint64_t *out) {
    char *end=NULL;
    if(!s||!*s)return false;
    for(const char *p=s;*p;++p)if(*p<'0'||*p>'9')return false;
    errno=0;unsigned long long v=strtoull(s,&end,10);
    if(errno||!end||*end)return false;
    *out=(uint64_t)v;return true;
}
int main(int argc,char **argv) {
    uint64_t a[20]={0};
    if(argc!=21)return 2;
    for(int i=0;i<20;++i)if(!number(argv[i+1],&a[i]))return 2;
    /* Only the explicitly supported fixture generation/reason pairs. */
    bool stalled=a[0]==3&&a[4]==C545D_E_STALL;
    bool recovery=a[0]==1&&(a[4]==C545D_E_AUDIO_SOURCE_LOSS||
        (a[4]==C545D_E_AUDIO_OWNERSHIP_LOSS&&a[1]==1));
    if((!stalled&&!recovery)||a[1]<1||a[1]>4||a[1]!=a[2]||
       a[3]!=C545D_EPOCH_ALL||a[5]!=0||
       a[6]!=a[0]||a[7]!=a[2]||a[8]!=1||a[9]!=C545D_E_SEALED||
       a[10]!=0||a[11]!=1||a[12]>=a[2]||a[13]>1||a[14]>1||
       a[15]>1||a[16]>2048||a[17]>1||a[18]>1||a[19]>1)return 2;
    C545dEpochGate e={0};C545dFragmentGate f={0};C545dMediaEvidence m={0};
    e.generation=a[0];e.opened_fragments=a[1];e.closed_fragments=a[2];
    e.eos_mask=(unsigned)a[3];e.reason=(C545dEpochReason)a[4];
    e.stop_latched=a[5]!=0;e.output_eos=a[8]!=0;e.phase=(C545dEpochPhase)a[9];
    f.generation=a[6];f.next_id=a[7];f.pending=a[10]!=0;f.initialized=a[11]!=0;
    m.generation=a[0];m.fragment_id=a[12];
    m.video_present=a[13]!=0;m.audio_present=a[14]!=0;
    m.observed_partial_coverage=a[15]!=0;m.admitted_audio_intersections=a[16];
    m.fault_associated=a[17]!=0;m.admitted_identity_coverage=a[18]!=0;
    m.interval_evidence_valid=a[19]!=0;
    /* Caller establishes file/ordinal, hash before and after independent
       decode and all present tracks decoded. No ordinary playback PASS. */
    m.identity_verified=true;m.bytes_verified=true;m.decoded_present_media=true;
    m.strict_normal_pass=false;
    C545dMediaDisposition result=c545d_media_disposition(&e,&f,&m);
    if(result==C545D_RETAIN_NORMAL_CANDIDATE)return 3;
    printf("%u\n",(unsigned)result);return 0;
}
