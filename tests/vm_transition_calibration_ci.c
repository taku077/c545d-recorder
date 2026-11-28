/* Real page transitions, with deterministic split-region sweep test. */
#include "c545d_vm_transition_ci.h"
static CVSnapshot a,b;
static int check_range(const CVSnapshot *s,uintptr_t lo,uintptr_t hi,unsigned state,uintptr_t base)
{
    size_t i;
    uintptr_t pos=lo;
    for(i=0;i<s->n && pos<hi;i++){
        const CVRegion *r=&s->rows[i];
        if(r->hi<=pos) continue;
        if(r->lo>pos || r->state!=state || (state!=CV_FREE && r->base!=base)) return 0;
        pos=r->hi<hi?r->hi:hi;
    }
    return pos==hi;
}
int main(void)
{
    SYSTEM_INFO sys;
    uintptr_t base,end;
    void *vm;
    CVDelta d;
    size_t bytes;
    /* Two different region partitions, preserving exact private byte balance. */
    a.n=2; a.rows[0]=(CVRegion){0,4096,0,CV_FREE};
    a.rows[1]=(CVRegion){4096,16384,4096,CV_PRIVATE}; a.priv=12288;
    b.n=3; b.rows[0]=(CVRegion){0,4096,0,CV_PRIVATE};
    b.rows[1]=(CVRegion){4096,8192,4096,CV_RESERVE};
    b.rows[2]=(CVRegion){8192,16384,4096,CV_PRIVATE}; b.priv=12288;
    if(!cv_delta(&a,&b,&d) || d.add_other!=4096 || d.drop_reserve!=4096 ||
       d.add_same || d.drop_free || d.drop_other) return 1;
    GetSystemInfo(&sys); bytes=(size_t)sys.dwPageSize*16;
    vm=VirtualAlloc(NULL,bytes,MEM_RESERVE,PAGE_READWRITE);
    if(!vm) return 2;
    base=(uintptr_t)vm;end=base+bytes;
    if(!cv_snapshot(&a) || !check_range(&a,base,end,CV_RESERVE,base)) return 3;
    cv_print_point(0,&a);
    if(VirtualAlloc(vm,bytes,MEM_COMMIT,PAGE_READWRITE)!=vm ||
       !cv_snapshot(&b) || !check_range(&b,base,end,CV_PRIVATE,base) ||
       !cv_delta(&a,&b,&d) || d.add_same<bytes) return 4;
    cv_print_point(1,&b); if(!cv_print_delta(0,1,&a,&b)) return 5;
    if(!VirtualFree(vm,bytes,MEM_DECOMMIT) || !cv_snapshot(&a) ||
       !check_range(&a,base,end,CV_RESERVE,base) ||
       !cv_delta(&b,&a,&d) || d.drop_reserve<bytes) return 6;
    cv_print_point(2,&a); if(!cv_print_delta(1,2,&b,&a)) return 7;
    if(VirtualAlloc(vm,bytes,MEM_COMMIT,PAGE_READWRITE)!=vm ||
       !cv_snapshot(&b) || !check_range(&b,base,end,CV_PRIVATE,base)) return 8;
    cv_print_point(3,&b); if(!cv_print_delta(2,3,&a,&b)) return 9;
    if(!VirtualFree(vm,0,MEM_RELEASE) || !cv_snapshot(&a) ||
       !check_range(&a,base,end,CV_FREE,0) || !cv_delta(&b,&a,&d) ||
       d.drop_free<bytes) return 10;
    cv_print_point(4,&a); if(!cv_print_delta(3,4,&b,&a)) return 11;
    printf("C545D_VM_TRANS_CAL_PASS,split_test=1,commit=1,decommit=1,release=1,bytes=%zu,addresses_logged=0\n",bytes);
    return 0;
}
