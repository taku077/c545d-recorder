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
    puts("C545D_TRACK_PROGRESS_PASS,isolated_stall=3,eos_excluded=3,clock_and_counter_guards=1,publication=0");
}
