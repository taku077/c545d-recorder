/* CI-only Windows counter calibration. No GLib or recorder dependency.
 * Distinguish direct virtual memory, heap allocation, and LFH reclaim.
 * No addresses, raw data, or production changes. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdint.h>

#define N 16384
#define SIZE 128
#define VM_BYTES (1024u*1024u)
static void *blocks[N];
typedef struct {
    SIZE_T cb, allocated, committed, reserved, max_reserve;
} Summary;
typedef BOOL (WINAPI *SummaryFn)(HANDLE,DWORD,Summary *);
static SummaryFn summary;
static HANDLE heap;
typedef struct {
    unsigned long long priv, alloc, commit, reserve, vm_private, vm_mapped, vm_image, vm_reserved, heap_base_commit;
} Point;
static Point pts[7];

static int snapshot(unsigned i)
{
    SYSTEM_INFO sys;
    MEMORY_BASIC_INFORMATION mbi;
    PROCESS_MEMORY_COUNTERS_EX m={0};
    Summary h={0};
    uintptr_t addr, end, next;
    Point *p=&pts[i];
    GetSystemInfo(&sys);
    addr=(uintptr_t)sys.lpMinimumApplicationAddress;
    end=(uintptr_t)sys.lpMaximumApplicationAddress;
    while(addr<=end) {
        if(VirtualQuery((void *)addr,&mbi,sizeof(mbi))!=sizeof(mbi)) return 0;
        next=(uintptr_t)mbi.BaseAddress+mbi.RegionSize;
        if(next<=addr) return 0;
        if(mbi.State==MEM_COMMIT) {
            if(mbi.Type==MEM_PRIVATE) p->vm_private+=mbi.RegionSize;
            else if(mbi.Type==MEM_MAPPED) p->vm_mapped+=mbi.RegionSize;
            else if(mbi.Type==MEM_IMAGE) p->vm_image+=mbi.RegionSize;
            if(mbi.AllocationBase==(void *)heap) p->heap_base_commit+=mbi.RegionSize;
        } else if(mbi.State==MEM_RESERVE) p->vm_reserved+=mbi.RegionSize;
        addr=next;
    }
    h.cb=sizeof(h);
    m.cb=sizeof(m);
    if(!summary(heap,0,&h) || h.allocated>h.committed || h.committed>h.reserved ||
       !GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS *)&m,sizeof(m))) return 0;
    p->priv=m.PrivateUsage; p->alloc=h.allocated; p->commit=h.committed; p->reserve=h.reserved;
    printf("C545D_HEAP_CAL_POINT,index=%u,private=%llu,allocated=%llu,committed=%llu,reserved=%llu,vm_private=%llu,vm_mapped=%llu,vm_image=%llu,vm_reserved=%llu,heap_base_commit=%llu\n",
        i,p->priv,p->alloc,p->commit,p->reserve,p->vm_private,p->vm_mapped,p->vm_image,p->vm_reserved,p->heap_base_commit);
    fflush(stdout);
    return 1;
}

int main(void)
{
    unsigned i;
    ULONG mode=2, actual=0;
    SIZE_T returned=0;
    void *vm;
    HEAP_OPTIMIZE_RESOURCES_INFORMATION info={0};
    HMODULE k=GetModuleHandleW(L"kernel32.dll");
    if(!k) return 1;
    summary=(SummaryFn)GetProcAddress(k,"HeapSummary");
    heap=HeapCreate(0,0,0);
    if(!summary || !heap) return 2;
    if(!HeapSetInformation(heap,HeapCompatibilityInformation,&mode,sizeof(mode)) ||
       !HeapQueryInformation(heap,HeapCompatibilityInformation,&actual,sizeof(actual),&returned) || actual!=2) return 3;
    puts("C545D_HEAP_CAL_MODE,lfh=2,controlled_private_heap=1");
    if(!snapshot(0)) return 4;
    vm=VirtualAlloc(NULL,VM_BYTES,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    if(!vm) return 5;
    if(!snapshot(1)) return 6;
    if(!VirtualFree(vm,0,MEM_RELEASE) || !snapshot(2)) return 7;
    /* Direct VM changes must be visible independently of the private heap. */
    if(pts[1].vm_private < pts[0].vm_private+VM_BYTES ||
       pts[1].vm_private < pts[2].vm_private+VM_BYTES ||
       pts[0].alloc!=pts[1].alloc || pts[1].alloc!=pts[2].alloc ||
       pts[0].commit!=pts[1].commit || pts[1].commit!=pts[2].commit) return 8;
    for(i=0;i<N;i++) {
        blocks[i]=HeapAlloc(heap,0,SIZE);
        if(!blocks[i]) return 9;
    }
    if(!snapshot(3) || pts[3].alloc<pts[2].alloc+(unsigned long long)N*SIZE) return 10;
    for(i=0;i<N;i++) {
        if(i%128==0) continue; /* keep 128 live allocations */
        if(!HeapFree(heap,0,blocks[i])) return 11;
        blocks[i]=NULL;
    }
    if(!snapshot(4) || pts[4].alloc>=pts[3].alloc) return 12;
    Sleep(1000);
    if(!snapshot(5)) return 13;
    info.Version=HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION;
    if(!HeapSetInformation(heap,HeapOptimizeResources,&info,sizeof(info)) || !snapshot(6)) return 14;
    if(pts[5].alloc!=pts[6].alloc) return 15;
    for(i=0;i<N;i+=128) if(!HeapFree(heap,0,blocks[i])) return 16;
    if(!HeapDestroy(heap)) return 17;
    puts("C545D_HEAP_CAL_PASS,direct_vm=1,heap_alloc=1,heap_free=1,lfh_api=1,live_allocation_unchanged=1,ownership_proven=0");
    return 0;
}
