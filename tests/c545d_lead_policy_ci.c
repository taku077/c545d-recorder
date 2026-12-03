/* CI-only deterministic lead policy controls. No media or host access. */
#include "c545d_lead_policy_ci.h"
#include <stdio.h>
#include <string.h>
#define CHECK(v) do { ++checks; if (!(v)) { fprintf(stderr,"FAIL line=%d\n",__LINE__); return 1; } } while(0)
#define DEC(k,p,d,w,s,n) c545d_lead_decide(end,7,k,p,d,500,w,s,n,2000)
int main(void) {
    unsigned checks=0;
    uint64_t end[3]={1000,1000,1000}, before[3];
    memcpy(before,end,sizeof end);
    CHECK(DEC(0,1000,500,false,0,10)==C545D_LEAD_ALLOW);
    CHECK(DEC(0,1000,501,false,0,10)==C545D_LEAD_DEFER);
    CHECK(DEC(0,1000,501,true,10,2009)==C545D_LEAD_DEFER);
    CHECK(DEC(0,1000,501,true,10,2010)==C545D_LEAD_WAIT_EXPIRED);
    CHECK(!memcmp(before,end,sizeof end));
    CHECK(DEC(2,1000,40,false,0,10)==C545D_LEAD_ALLOW);
    end[2]=1200;
    CHECK(DEC(0,1000,501,true,10,2010)==C545D_LEAD_WAIT_EXPIRED);
    end[1]=1200;
    CHECK(DEC(0,1000,501,true,10,2010)==C545D_LEAD_ALLOW);
    CHECK(end[0]==1000);
    CHECK(DEC(0,1000,0,false,0,10)==C545D_LEAD_INVALID);
    CHECK(DEC(0,900,100,false,0,10)==C545D_LEAD_INVALID);
    CHECK(DEC(0,UINT64_MAX-1,1,false,0,10)==C545D_LEAD_INVALID);
    CHECK(DEC(0,UINT64_MAX-1,2,false,0,10)==C545D_LEAD_INVALID);
    CHECK(DEC(0,1000,501,true,11,10)==C545D_LEAD_INVALID);
    CHECK(DEC(0,1000,501,false,1,10)==C545D_LEAD_INVALID);
    CHECK(DEC(3,1000,501,false,0,10)==C545D_LEAD_INVALID);
    CHECK(c545d_lead_decide(end,3,0,1000,1,500,false,0,10,2000)==C545D_LEAD_INVALID);
    CHECK(c545d_lead_decide(end,7,0,1000,1,0,false,0,10,2000)==C545D_LEAD_INVALID);
    CHECK(c545d_lead_decide(end,7,0,1000,1,500,false,0,10,0)==C545D_LEAD_INVALID);
    end[2]=0;
    CHECK(DEC(0,1000,1,false,0,10)==C545D_LEAD_INVALID);
    end[2]=UINT64_MAX;
    CHECK(DEC(0,1000,1,false,0,10)==C545D_LEAD_INVALID);
    /* Recovery of lagging peer is permitted, not blocked by the fast peer. */
    end[0]=1800;end[1]=1500;end[2]=1100;
    CHECK(DEC(2,1100,40,false,0,10)==C545D_LEAD_ALLOW);
    CHECK(DEC(1,1500,100,false,0,10)==C545D_LEAD_ALLOW);
    CHECK(DEC(0,1800,1,false,0,10)==C545D_LEAD_DEFER);
    /* A lead bound is NOT a split safety guarantee: audio ended at 3.7s,
       both video ends 3.9s, proposed frame starts at 4.0s. */
    end[0]=3900;end[1]=3900;end[2]=3700;
    CHECK(DEC(0,4000,66,false,0,10)==C545D_LEAD_ALLOW);
    printf("C545D_LEAD_POLICY_TEST,checks=%u,scope=pure_decision,publication=0\n",checks);
    return 0;
}
