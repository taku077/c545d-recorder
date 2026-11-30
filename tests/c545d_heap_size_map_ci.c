/* Disposable Windows CI: match known owned allocation identities to HeapWalk
 * cbData. No addresses are printed. This is not recorder owner attribution. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#define FIRST 224u
#define LAST 288u
#define COUNT (LAST-FIRST+1)
int main(void){
  HANDLE h=GetProcessHeap();
  void *ptr[COUNT]={0};
  SIZE_T sizes[COUNT]={0};
  DWORD observed[COUNT]={0},seen[COUNT]={0};
  unsigned found=0,errors=0,matching256=0,different=0,locked=0;
  PROCESS_HEAP_ENTRY e={0};
  for(unsigned i=0;i<COUNT;i++){
    ptr[i]=HeapAlloc(h,0,FIRST+i);
    if(!ptr[i]){errors++;goto done;}
    sizes[i]=HeapSize(h,0,ptr[i]);
    if(sizes[i]==(SIZE_T)-1||sizes[i]<FIRST+i){errors++;goto done;}
  }
  if(!HeapLock(h)){errors++;goto done;}
  locked=1;
  while(HeapWalk(h,&e)){
    if(!(e.wFlags&PROCESS_HEAP_ENTRY_BUSY))continue;
    for(unsigned i=0;i<COUNT;i++)if(e.lpData==ptr[i]){
      if(seen[i]++)errors++;
      observed[i]=e.cbData;found++;
    }
  }
  if(GetLastError()!=ERROR_NO_MORE_ITEMS)errors++;
  if(!HeapUnlock(h))errors++;
  locked=0;
  if(found!=COUNT)errors++;
  for(unsigned i=0;i<COUNT;i++){
    if(seen[i]!=1||observed[i]<FIRST+i)errors++;
    if(observed[i]!=FIRST+i)different++;
    if(observed[i]==256)matching256++;
    printf("C545D_HEAP_SIZE_MAP,requested=%u,heap_size=%llu,walk_size=%lu,matched=%lu\n",
       FIRST+i,(unsigned long long)sizes[i],(unsigned long)observed[i],(unsigned long)seen[i]);
  }
done:
  if(locked&&!HeapUnlock(h))errors++;
  for(unsigned i=0;i<COUNT;i++)if(ptr[i]&&!HeapFree(h,0,ptr[i]))errors++;
  printf("C545D_HEAP_SIZE_MAP_RESULT,complete=%u,matched=%u,requested_classes=%u,walk256_classes=%u,walk_differs=%u,errors=%u,recorder_owner_proven=0\n",
    errors==0&&found==COUNT,found,COUNT,matching256,different,errors);
  return errors||found!=COUNT?3:0;
}
