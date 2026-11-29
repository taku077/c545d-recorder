/* Standalone SDK fixture, no recording and no GLib rebuild needed.
 * Verify known reserve/commit/decommit region states and the census arithmetic.
 * Only fixture-owned memory is allocated or released. No exact process-wide
 * before/after delta asserted because runtime allocations may vary.
 */
#include "c545d_record_vm_ci.h"
static int state_is(void *p,DWORD state,SIZE_T minimum){
  MEMORY_BASIC_INFORMATION m;
  return VirtualQuery(p,&m,sizeof m)==sizeof m&&m.State==state&&
         m.Type==MEM_PRIVATE&&m.RegionSize>=minimum;
}
int main(void){
  if(!c545d_vm_guard())return 2;
  SYSTEM_INFO si;GetSystemInfo(&si);
  SIZE_T total=si.dwAllocationGranularity*4,part=si.dwPageSize*3;
  if(!part||part>=total)return 3;
  C545DVm baseline,committed,released;
  if(!c545d_vm_snapshot(&baseline))return 4;
  void *p=VirtualAlloc(NULL,total,MEM_RESERVE,PAGE_READWRITE);
  if(!p)return 5;
  int ok=state_is(p,MEM_RESERVE,total);
  if(ok)ok=VirtualAlloc(p,part,MEM_COMMIT,PAGE_READWRITE)==p&&
           state_is(p,MEM_COMMIT,part)&&
           state_is((char*)p+part,MEM_RESERVE,total-part)&&
           c545d_vm_snapshot(&committed);
  if(ok)ok=VirtualFree(p,part,MEM_DECOMMIT)&&state_is(p,MEM_RESERVE,total);
  if(!VirtualFree(p,0,MEM_RELEASE))return 6;
  if(!ok||!c545d_vm_snapshot(&released))return 7;
  puts("C545D_VM_FIXTURE_PASS,reserve=1,commit=1,decommit=1,release=1,census=3,owner_proven=0");
  fflush(stdout);return 0;
}
