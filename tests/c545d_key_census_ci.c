/* Disposable hosted Windows x64 capability test only. No production target,
 * remote handle duplication, object names, registry writes, or raw addresses.
 * ProcessHandleInformation (51) is internal and may change; fail closed.
 * Calibrate Key type using an owned read-only key, validate in a child with
 * 64 extra keys. Compare observed total against documented handle count. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
typedef LONG (NTAPI *QUERY)(HANDLE,ULONG,PVOID,ULONG,PULONG);
typedef struct {
  HANDLE value; ULONG_PTR handle_count,pointer_count;
  ULONG access,type,attributes,reserved;
} Entry;
typedef struct {ULONG_PTR count,reserved; Entry e[1];} Snapshot;
typedef struct {DWORD total,keys,type; BOOL matched;} Census;
#define LIMIT (16u*1024u*1024u)
#define NKEYS 64
static QUERY query;
static int capture(HANDLE process,HANDLE known,ULONG key_type,Census *out){
  DWORD before=0,after=0; ULONG size=65536,used=0; LONG st;
  Snapshot *p=NULL;
  ZeroMemory(out,sizeof(*out));
  if(sizeof(void*)!=8||sizeof(Entry)!=40||offsetof(Entry,type)!=28||offsetof(Snapshot,e)!=16||
     !GetProcessHandleCount(process,&before))return 0;
  for(;;){
    if(size>LIMIT)return 0;
    p=(Snapshot*)VirtualAlloc(NULL,size,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    if(!p)return 0;
    used=0;st=query(process,51,p,size,&used);
    if(st==0)break;
    VirtualFree(p,0,MEM_RELEASE);p=NULL;
    if(st!=(LONG)0xc0000004u&&st!=(LONG)0xc0000023u&&st!=(LONG)0x80000005u)return 0;
    if(used>LIMIT||size>LIMIT/2)return 0;
    size=used>size*2?used:size*2;
  }
  int good=0;
  if(used<16||used>size||p->count>(used-16)/sizeof(Entry)||p->count>UINT32_MAX||
     !GetProcessHandleCount(process,&after)||before!=after||p->count!=after)goto done;
  out->total=(DWORD)p->count;
  for(ULONG_PTR i=0;i<p->count;i++){
    if(!p->e[i].type||p->e[i].type>255)goto done;
    if(known&&p->e[i].value==known){out->type=p->e[i].type;out->matched=TRUE;}
    if(key_type&&p->e[i].type==key_type)out->keys++;
  }
  good=!known||out->matched;
done:
  VirtualFree(p,0,MEM_RELEASE);return good;
}
static int hosted(void){
  wchar_t a[32],b[32],c[32];
  return GetEnvironmentVariableW(L"GITHUB_ACTIONS",a,32)&&!wcscmp(a,L"true")&&
    GetEnvironmentVariableW(L"RUNNER_OS",b,32)&&!wcscmp(b,L"Windows")&&
    GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT",c,32)&&!wcscmp(c,L"github-hosted");
}
static int child(wchar_t **argv){
  HANDLE ev[6];HKEY keys[NKEYS]={0};int ok=0;
  for(int i=0;i<6;i++)ev[i]=(HANDLE)(uintptr_t)_wcstoui64(argv[i+2],NULL,10);
  /* First HKCU access may initialize an additional process-local cached
   * root handle. Perform the exact same read-only open/close before taking
   * the baseline; retain strict +64 and return-to-baseline checks. */
  HKEY warm=NULL;
  if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&warm)!=ERROR_SUCCESS)goto done;
  if(RegCloseKey(warm)!=ERROR_SUCCESS)goto done;
  if(!SetEvent(ev[0])||WaitForSingleObject(ev[1],10000)!=WAIT_OBJECT_0)goto done;
  for(int i=0;i<NKEYS;i++)if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&keys[i])!=ERROR_SUCCESS)goto done;
  if(!SetEvent(ev[2])||WaitForSingleObject(ev[3],10000)!=WAIT_OBJECT_0)goto done;
  for(int i=0;i<NKEYS;i++){if(RegCloseKey(keys[i])!=ERROR_SUCCESS)goto done;keys[i]=NULL;}
  if(!SetEvent(ev[4])||WaitForSingleObject(ev[5],10000)!=WAIT_OBJECT_0)goto done;
  ok=1;
done:
  for(int i=0;i<NKEYS;i++)if(keys[i])RegCloseKey(keys[i]);
  return ok?0:3;
}
int wmain(int argc,wchar_t **argv){
  if(!hosted())return 2;
  if(argc==8&&!wcscmp(argv[1],L"--child"))return child(argv);
  if(argc!=1)return 2;
  query=(QUERY)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationProcess");
  if(!query)return 3;
  HKEY key=NULL; Census cal={0},base={0},held={0},released={0};
  if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&key)!=ERROR_SUCCESS)return 3;
  int calibrated=capture(GetCurrentProcess(),(HANDLE)key,0,&cal);
  RegCloseKey(key);
  if(!calibrated)return 3;
  SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE};
  HANDLE ev[6]={0};PROCESS_INFORMATION pi={0};STARTUPINFOW si={0};si.cb=sizeof(si);
  wchar_t exe[32768],cmd[32768];DWORD exit_code=3;int ok=0,stage=1;
  DWORD len=GetModuleFileNameW(NULL,exe,32768);
  if(!len||len>=32000)goto done;
  for(int i=0;i<6;i++)if(!(ev[i]=CreateEventW(&sa,TRUE,FALSE,NULL)))goto done;
  if(swprintf_s(cmd,32768,L"\"%s\" --child %llu %llu %llu %llu %llu %llu",exe,
    (unsigned long long)(uintptr_t)ev[0],(unsigned long long)(uintptr_t)ev[1],
    (unsigned long long)(uintptr_t)ev[2],(unsigned long long)(uintptr_t)ev[3],
    (unsigned long long)(uintptr_t)ev[4],(unsigned long long)(uintptr_t)ev[5])<0)goto done;
  if(!CreateProcessW(exe,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,NULL,&si,&pi))goto done;
  stage=2;
  if(WaitForSingleObject(ev[0],10000)!=WAIT_OBJECT_0||!capture(pi.hProcess,NULL,cal.type,&base))goto done;
  stage=3;
  if(!SetEvent(ev[1])||WaitForSingleObject(ev[2],10000)!=WAIT_OBJECT_0||!capture(pi.hProcess,NULL,cal.type,&held))goto done;
  stage=4;
  if(!SetEvent(ev[3])||WaitForSingleObject(ev[4],10000)!=WAIT_OBJECT_0||!capture(pi.hProcess,NULL,cal.type,&released))goto done;
  stage=5;
  if(held.keys!=base.keys+NKEYS||held.total!=base.total+NKEYS||
     released.keys!=base.keys||released.total!=base.total)goto done;
  if(!SetEvent(ev[5])||WaitForSingleObject(pi.hProcess,10000)!=WAIT_OBJECT_0||
     !GetExitCodeProcess(pi.hProcess,&exit_code)||exit_code)goto done;
  ok=1;stage=0;
done:
  if(pi.hProcess){
    /* Only disposable child created above, never a recorder. */
    if(WaitForSingleObject(pi.hProcess,0)==WAIT_TIMEOUT){TerminateProcess(pi.hProcess,3);WaitForSingleObject(pi.hProcess,5000);}
    CloseHandle(pi.hProcess);
  }
  if(pi.hThread)CloseHandle(pi.hThread);
  for(int i=0;i<6;i++)if(ev[i])CloseHandle(ev[i]);
  printf("C545D_KEY_CENSUS_CAPABILITY,complete=%d,stage=%d,base_total=%lu,held_total=%lu,released_total=%lu,base_keys=%lu,held_keys=%lu,released_keys=%lu,expected_delta=%d,host_qualified=0\n",
    ok,stage,(unsigned long)base.total,(unsigned long)held.total,(unsigned long)released.total,
    (unsigned long)base.keys,(unsigned long)held.keys,(unsigned long)released.keys,NKEYS);
  return ok?0:3;
}
