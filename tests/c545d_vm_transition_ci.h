/* CI-only, numeric VirtualQuery transition accounting.
 * Same allocation base is an address-level observation, not allocation identity.
 * Fixed buffers; no addresses are printed, no target memory is read.
 */
#ifndef C545D_VM_TRANSITION_CI_H
#define C545D_VM_TRANSITION_CI_H
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

#define C545D_VM_CAP 8192
enum { CV_FREE, CV_RESERVE, CV_PRIVATE, CV_OTHER };
typedef struct { uintptr_t lo,hi,base; unsigned state; } CVRegion;
typedef struct {
    CVRegion rows[C545D_VM_CAP];
    size_t n;
    unsigned long long priv,reserve,mapped,image;
} CVSnapshot;
typedef struct {
    unsigned long long add_same,add_other,drop_reserve,drop_free,drop_other;
} CVDelta;

static int cv_snapshot(CVSnapshot *s)
{
    SYSTEM_INFO sys;
    MEMORY_BASIC_INFORMATION m;
    uintptr_t lo,end,hi;
    GetSystemInfo(&sys);
    lo=(uintptr_t)sys.lpMinimumApplicationAddress;
    end=(uintptr_t)sys.lpMaximumApplicationAddress;
    if(end==UINTPTR_MAX) return 0;
    ++end;
    s->n=0; s->priv=s->reserve=s->mapped=s->image=0;
    while(lo<end) {
        CVRegion *r;
        if(s->n==C545D_VM_CAP ||
           VirtualQuery((void *)lo,&m,sizeof(m))!=sizeof(m) ||
           (uintptr_t)m.BaseAddress!=lo || m.RegionSize>UINTPTR_MAX-lo) return 0;
        hi=lo+m.RegionSize;
        if(hi<=lo) return 0;
        if(hi>end) hi=end;
        r=&s->rows[s->n++];
        r->lo=lo; r->hi=hi; r->base=0;
        if(m.State==MEM_FREE) r->state=CV_FREE;
        else {
            r->base=(uintptr_t)m.AllocationBase;
            if(m.State==MEM_RESERVE) {r->state=CV_RESERVE;s->reserve+=hi-lo;}
            else if(m.State==MEM_COMMIT && m.Type==MEM_PRIVATE) {r->state=CV_PRIVATE;s->priv+=hi-lo;}
            else if(m.State==MEM_COMMIT && (m.Type==MEM_MAPPED || m.Type==MEM_IMAGE)) {
                r->state=CV_OTHER;
                if(m.Type==MEM_MAPPED) s->mapped+=hi-lo;
                else s->image+=hi-lo;
            } else return 0;
        }
        lo=hi;
    }
    return s->n>0;
}

static int cv_delta(const CVSnapshot *a,const CVSnapshot *b,CVDelta *d)
{
    size_t i=0,j=0;
    uintptr_t pos;
    unsigned long long add,drop;
    *d=(CVDelta){0};
    if(!a->n || !b->n || a->rows[0].lo!=b->rows[0].lo ||
       a->rows[a->n-1].hi!=b->rows[b->n-1].hi) return 0;
    pos=a->rows[0].lo;
    while(i<a->n && j<b->n) {
        const CVRegion *x=&a->rows[i],*y=&b->rows[j];
        uintptr_t end=x->hi<y->hi?x->hi:y->hi;
        unsigned long long n;
        if(pos<x->lo || pos<y->lo || end<=pos) return 0;
        n=end-pos;
        if(x->state!=CV_PRIVATE && y->state==CV_PRIVATE) {
            if(x->state==CV_RESERVE && x->base==y->base) d->add_same+=n;
            else d->add_other+=n;
        } else if(x->state==CV_PRIVATE && y->state!=CV_PRIVATE) {
            if(y->state==CV_RESERVE && x->base==y->base) d->drop_reserve+=n;
            else if(y->state==CV_FREE) d->drop_free+=n;
            else d->drop_other+=n;
        }
        pos=end;
        if(end==x->hi) ++i;
        if(end==y->hi) ++j;
    }
    add=d->add_same+d->add_other;
    drop=d->drop_reserve+d->drop_free+d->drop_other;
    return i==a->n && j==b->n && a->priv+add==b->priv+drop;
}

static void cv_print_point(unsigned i,const CVSnapshot *s)
{
    printf("C545D_VM_TRANS_POINT,index=%u,regions=%zu,private=%llu,reserve=%llu,mapped=%llu,image=%llu\n",
           i,s->n,s->priv,s->reserve,s->mapped,s->image);
}

static int cv_print_delta(unsigned i,unsigned j,const CVSnapshot *a,const CVSnapshot *b)
{
    CVDelta d;
    if(!cv_delta(a,b,&d)) return 0;
    printf("C545D_VM_TRANS_WINDOW,start=%u,end=%u,add_same_reserve=%llu,add_other=%llu,drop_same_reserve=%llu,drop_free=%llu,drop_other=%llu\n",
           i,j,d.add_same,d.add_other,d.drop_reserve,d.drop_free,d.drop_other);
    return 1;
}
#endif
