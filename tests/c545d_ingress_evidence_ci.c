#include "c545d_ingress_evidence_ci.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    const C545dIngressWindow normal={20,20,0,20,20,20,true,true,false};
    const C545dIngressWindow suppressed={20,0,20,0,0,0,true,true,false};
    const C545dIngressWindow pressure={0,0,0,0,0,0,true,true,true};
    const C545dIngressWindow withheld={20,20,0,20,20,0,true,true,false};
    C545dIngressWindow r[3]={normal,normal,normal}; C545dIngressEvidence e;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.silent_ingress&&!e.ambiguous&&!e.missing_evidence);
    for(unsigned k=0;k<3;k++){
        r[k]=suppressed;
        assert(c545d_ingress_evidence(r,7,&e)&&e.source_suppression==(1u<<k)&&!e.ambiguous);
        r[(k+1)%3]=pressure;
        assert(c545d_ingress_evidence(r,7,&e)&&e.source_suppression==(1u<<k)&&e.pressure_observed==(1u<<((k+1)%3))&&e.ambiguous==e.pressure_observed);
        r[k]=normal;r[(k+1)%3]=normal;
    }
    r[0]=r[1]=r[2]=suppressed;
    assert(c545d_ingress_evidence(r,7,&e)&&e.source_suppression==7);
    r[0]=pressure;r[1]=normal;r[2]=normal;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.source_suppression&&e.ambiguous==1);
    r[0]=withheld;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.source_suppression&&e.pull_without_admission==1);
    r[0]=suppressed;r[0].source_valid=false;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.source_suppression&&e.missing_evidence==1&&e.ambiguous==1);
    r[0]=suppressed;r[0].receiver_valid=false;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.source_suppression&&e.missing_evidence==1);
    r[0]=suppressed;r[0].ingress=1;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.source_suppression&&e.ambiguous==1);
    r[0]=suppressed;r[0].pulled=1;
    assert(c545d_ingress_evidence(r,7,&e)&&!e.source_suppression);
    r[0]=suppressed;
    assert(c545d_ingress_evidence(r,6,&e)&&!e.source_suppression&&!e.ambiguous);
    r[0].source_dropped=19;
    assert(!c545d_ingress_evidence(r,7,&e));
    assert(!c545d_ingress_evidence(r,8,&e));
    assert(!c545d_ingress_evidence(r,0,&e));
    puts("C545D_INGRESS_EVIDENCE_SELFTEST_PASS,checks=18,publication=0");return 0;
}
