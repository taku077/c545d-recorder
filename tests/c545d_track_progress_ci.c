#include "../native/recorder/c545d_track_progress.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    for(unsigned missing=0;missing<3;missing++){
        C545dTrackProgress p={0};uint64_t n[3]={100,100,100};unsigned stalled=9;
        assert(c545d_track_poll(&p,0,n,7,5,&stalled)&&!stalled);
        for(uint64_t t=1;t<=5;t++){
            for(unsigned k=0;k<3;k++)if(k!=missing)++n[k];
            assert(c545d_track_poll(&p,t,n,7,5,&stalled));
            assert(stalled==(t==5?1u<<missing:0));
        }
        ++n[missing];
        assert(c545d_track_poll(&p,6,n,7,5,&stalled)&&!stalled);
        for(uint64_t t=7;t<=20;t++){
            for(unsigned k=0;k<3;k++)if(k!=missing)++n[k];
            assert(c545d_track_poll(&p,t,n,7u^(1u<<missing),5,&stalled)&&!stalled);
        }
        assert(!c545d_track_poll(&p,19,n,7,5,&stalled));
        n[missing]--;
        assert(!c545d_track_poll(&p,21,n,7,5,&stalled));
    }
    C545dTrackProgress p={0};uint64_t n[3]={1,1,1};unsigned stalled=0;
    assert(!c545d_track_poll(&p,0,n,8,5,&stalled));
    assert(!c545d_track_poll(&p,0,n,7,0,&stalled));
    assert(c545d_track_poll(&p,UINT64_MAX-5,n,7,5,&stalled)&&!stalled);
    assert(c545d_track_poll(&p,UINT64_MAX,n,7,5,&stalled)&&stalled==7);
    C545dTrackInput input[3]={{9,6,3},{9,9,0},{9,9,0}};
    C545dTrackCause cause=c545d_track_cause(input,10,7,0,2,3,5);
    assert(cause.withheld==1&&!cause.starved);
    C545dTrackInput swap=input[0];input[0]=input[1];input[1]=swap;
    cause=c545d_track_cause(input,10,7,0,1,3,5);
    assert(cause.withheld==2&&!cause.starved);
    cause=c545d_track_cause(input,10,5,0,1,3,5);
    assert(!cause.withheld&&!cause.starved); /* intentional EOS */
    input[0]=(C545dTrackInput){4,4,0};
    input[1]=(C545dTrackInput){9,9,0};
    cause=c545d_track_cause(input,10,7,1,0,3,5);
    assert(!cause.withheld&&cause.starved==1); /* isolated input silence */
    cause=c545d_track_cause(input,10,7,1,6,3,5);
    assert(!cause.withheld&&!cause.starved); /* pressure obscures ingress */
    input[1]=input[2]=input[0];
    cause=c545d_track_cause(input,10,7,7,0,3,5);
    assert(!cause.withheld&&cause.starved==7); /* global ingress silence */
    puts("C545D_TRACK_CAUSE_PASS,withholding=2,source_silence=1,global=1,pressure=1,eos=1");
    puts("C545D_TRACK_PROGRESS_PASS,isolated_stall=3,eos_excluded=3,clock_and_counter_guards=1,publication=0");
}
