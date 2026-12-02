#include "../native/recorder/c545d_retry_policy.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    C545dRetryPolicy p={0};
    int64_t now=1000,until=0;
    assert(!c545d_retry_init(&p,now,0,0,0,4000));
    assert(!c545d_retry_init(&p,now,0,0,4001,4000));
    assert(c545d_retry_init(&p,now,90000000,64,250,4000));
    assert(!c545d_retry_init(&p,now,0,0,250,4000));
    const uint32_t delays[]={250,500,1000,2000,4000,4000};
    for(unsigned i=0;i<6;i++){
        assert(p.delay_ms==delays[i]);
        assert(c545d_retry_attempt(&p,now));
        assert(c545d_retry_backoff(&p,now,&until));
        assert(until-now==(int64_t)delays[i]*1000);
        now=until;
    }
    assert(!c545d_retry_available(&p,now-4000001));
    assert(!c545d_retry_available(&p,p.deadline_us));

    p=(C545dRetryPolicy){0};
    now=0;
    assert(c545d_retry_init(&p,now,0,64,250,4000));
    for(unsigned i=0;i<64;i++){
        assert(c545d_retry_attempt(&p,now));
        if(i<63){assert(c545d_retry_backoff(&p,now,&until));now=until;}
    }
    assert(!c545d_retry_attempt(&p,now));
    assert(!c545d_retry_backoff(&p,now,&until));

    p=(C545dRetryPolicy){0};
    now=0;
    assert(c545d_retry_init(&p,now,1000000,0,4000,4000));
    assert(c545d_retry_attempt(&p,now));
    assert(c545d_retry_backoff(&p,now,&until)&&until==1000000);
    assert(!c545d_retry_attempt(&p,until));

    p=(C545dRetryPolicy){0};
    now=0;
    assert(c545d_retry_init(&p,now,0,0,250,4000));
    /* A synthetic year of retry scheduling; no network calls or sleeps. */
    const int64_t year=INT64_C(365)*24*60*60*1000000;
    while(now<year){
        assert(c545d_retry_attempt(&p,now));
        assert(c545d_retry_backoff(&p,now,&until));
        assert(until>now&&until-now<=4000000);
        now=until;
    }
    assert(p.attempts>7884000&&c545d_retry_available(&p,now));
    unsigned long long year_attempts=(unsigned long long)p.attempts;
    p.attempts=UINT64_MAX;
    assert(!c545d_retry_attempt(&p,now));
    p=(C545dRetryPolicy){0};
    assert(!c545d_retry_init(&p,INT64_MAX-100,101,0,250,4000));
    assert(c545d_retry_init(&p,INT64_MAX-100,0,0,250,4000));
    assert(c545d_retry_attempt(&p,INT64_MAX-100));
    assert(c545d_retry_backoff(&p,INT64_MAX-100,&until)&&until==INT64_MAX);
    assert(!c545d_retry_attempt(&p,until));
    printf("C545D_RETRY_POLICY_PASS,simulated_year_attempts=%llu,finite_cap=64,deadline_clip=1,overflow_guard=1,publication=0\n",year_attempts);
}
