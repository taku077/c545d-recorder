/* CI-only virtual address-space census. No address, stack, path or payload
 * exported. No heap lock, trim, target memory reads or process mutation.
 * Not allocation ownership: MEM_IMAGE/MEM_MAPPED can include private COW.
 * A live sweep is not atomic and need not equal process PrivateUsage.
 */
#ifndef C545D_RECORD_VM_CI_H
#define C545D_RECORD_VM_CI_H
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define C545D_VM_BINS 6
typedef struct {
  uint64_t commit[4], reserve[4], private_bins[C545D_VM_BINS];
  uint64_t private_regions[C545D_VM_BINS], regions;
} C545DVm;
static int c545d_vm_guard(void){
  char ci[16],os[16],host[32];
  return GetEnvironmentVariableA("GITHUB_ACTIONS",ci,sizeof ci)==4&&!strcmp(ci,"true")&&
    GetEnvironmentVariableA("RUNNER_OS",os,sizeof os)==7&&!strcmp(os,"Windows")&&
    GetEnvironmentVariableA("RUNNER_ENVIRONMENT",host,sizeof host)==13&&!strcmp(host,"github-hosted");
}
static unsigned c545d_vm_type(DWORD type){
  return type==MEM_PRIVATE?0:type==MEM_MAPPED?1:type==MEM_IMAGE?2:3;
}
static unsigned c545d_vm_bin(uint64_t n){
  return n<=4096?0:n<=65536?1:n<=1048576?2:n<=4194304?3:n<=16777216?4:5;
}
static int c545d_vm_snapshot(C545DVm *out){
  SYSTEM_INFO si;
  if(!out||!c545d_vm_guard())return 0;
  memset(out,0,sizeof *out);
  GetSystemInfo(&si);
  uintptr_t cursor=(uintptr_t)si.lpMinimumApplicationAddress;
  uintptr_t last=(uintptr_t)si.lpMaximumApplicationAddress;
  while(cursor<=last){
    MEMORY_BASIC_INFORMATION m;
    if(++out->regions>1000000)return 0;
    if(VirtualQuery((LPCVOID)cursor,&m,sizeof m)!=sizeof m)return 0;
    uintptr_t base=(uintptr_t)m.BaseAddress;
    if(base>cursor||!m.RegionSize||m.RegionSize>UINTPTR_MAX-base)return 0;
    uintptr_t next=base+m.RegionSize;
    if(next<=cursor)return 0;
    /* Count only the portion actually covered by this forward sweep.
     * An overlapping returned region can occur during live mapping changes. */
    uint64_t size=(uint64_t)(next-cursor);
    if(m.State==MEM_COMMIT){
      unsigned type=c545d_vm_type(m.Type);
      out->commit[type]+=size;
      if(type==0){
        unsigned bin=c545d_vm_bin(size);
        out->private_bins[bin]+=size;
        out->private_regions[bin]++;
      }
    }else if(m.State==MEM_RESERVE){
      out->reserve[c545d_vm_type(m.Type)]+=size;
    }else if(m.State!=MEM_FREE)return 0;
    cursor=next;
  }
  uint64_t sum=0;
  for(unsigned i=0;i<C545D_VM_BINS;i++)sum+=out->private_bins[i];
  return sum==out->commit[0];
}
static int c545d_vm_report(unsigned index){
  C545DVm s;
  if(!c545d_vm_snapshot(&s))return 0;
  printf("C545D_VM_TOTAL,index=%u,regions=%llu",index,(unsigned long long)s.regions);
  for(unsigned i=0;i<4;i++)printf(",commit%u=%llu,reserve%u=%llu",i,
    (unsigned long long)s.commit[i],i,(unsigned long long)s.reserve[i]);
  puts("");
  for(unsigned i=0;i<C545D_VM_BINS;i++)
    printf("C545D_VM_BIN,index=%u,bin=%u,bytes=%llu,regions=%llu\n",index,i,
      (unsigned long long)s.private_bins[i],(unsigned long long)s.private_regions[i]);
  fflush(stdout);
  return 1;
}
#endif
