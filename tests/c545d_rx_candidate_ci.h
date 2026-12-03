/* CI receiver-only candidate evidence. Not physical source truth, not a stop/retry gate.
 * Finite sampled history, no allocation; thresholds are fixture-only. */
#ifndef C545D_RX_CANDIDATE_CI_H
#define C545D_RX_CANDIDATE_CI_H
#include <stdint.h>
#include <stdbool.h>
#define C545D_RX_HISTORY 16u
typedef struct {
    uint64_t tick, ingress[3], pulled[3], admitted[3];
    unsigned pressure, queued[3], pending;
} C545dRxRow;
typedef struct { C545dRxRow row[C545D_RX_HISTORY]; unsigned n; bool bad; } C545dRxHistory;
typedef struct { unsigned mask, valid; uint64_t span_ms; } C545dRxCandidate;
static inline bool c545d_rx_record(C545dRxHistory *h,const C545dRxRow *r){
    if(!h||!r||h->bad||h->n>C545D_RX_HISTORY)return false;
    if((r->pressure|r->pending)&~7u){h->bad=true;return false;}
    if(h->n){
        const C545dRxRow *p=&h->row[h->n-1];
        if(r->tick<p->tick){h->bad=true;return false;}
        for(unsigned k=0;k<3;k++)
            if(r->ingress[k]<p->ingress[k]||r->pulled[k]<p->pulled[k]||r->admitted[k]<p->admitted[k]){
                h->bad=true;return false;
            }
    }
    if(h->n==C545D_RX_HISTORY){
        for(unsigned j=1;j<h->n;j++)h->row[j-1]=h->row[j];
        h->n--;
    }
    h->row[h->n++]=*r;return true;
}
static inline C545dRxCandidate c545d_rx_candidate(const C545dRxHistory *h){
    C545dRxCandidate v={0};
    if(!h||h->bad||h->n<2||h->n>C545D_RX_HISTORY)return v;
    const C545dRxRow *b=&h->row[h->n-1];
    unsigned i=0;
    while(i+1<h->n&&b->tick-h->row[i].tick>2500)i++;
    const C545dRxRow *a=&h->row[i];
    v.span_ms=b->tick-a->tick;
    if(v.span_ms<2000)return v;
    for(unsigned j=i+1;j<h->n;j++)if(h->row[j].tick-h->row[j-1].tick>500)return v;
    v.valid=1;
    for(unsigned k=0;k<3;k++){
        unsigned bit=1u<<k;
        if(!a->ingress[k]||!a->pulled[k]||!a->admitted[k])continue;
        bool silent=true,peers=true;
        for(unsigned j=i;j<h->n;j++){
            const C545dRxRow *r=&h->row[j];
            if(((r->pressure|r->pending)&bit)||r->queued[k]||
               r->ingress[k]!=a->ingress[k]||r->pulled[k]!=a->pulled[k]||r->admitted[k]!=a->admitted[k])
                silent=false;
        }
        for(unsigned j=0;j<3;j++)if(j!=k&&b->ingress[j]<=a->ingress[j])peers=false;
        if(silent&&peers)v.mask|=bit;
    }
    return v;
}
#endif
