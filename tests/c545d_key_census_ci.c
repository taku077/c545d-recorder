/* Disposable hosted Windows x64 capability test only. No production target,
 * remote handle duplication, object names, registry writes, or raw addresses.
 * ProcessHandleInformation (51) is internal and may change; fail closed.
 * Calibrate Key type using an owned read-only key, validate in a child with
 * 65536 extra keys (actual host scale). Compare observed total against documented handle count. */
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
#define NKEYS 65536
#define WAIT_MS 30000
#define CHURN_SAMPLES 128
#define RETRY_MAX 4u
#define RETRY_BUDGET_US 50000ull
static QUERY query;
static int capture(HANDLE process,HANDLE known,ULONG key_type,Census *out,BOOL *retryable){
  if(retryable)*retryable=FALSE;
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
     !GetProcessHandleCount(process,&after))goto done;
  if(before!=after||p->count!=after){if(retryable)*retryable=TRUE;goto done;}
  out->total=(DWORD)p->count;
  for(ULONG_PTR i=0;i<p->count;i++){
    if(!p->e[i].type||p->e[i].type>255)goto done;
    if(known&&p->e[i].value==known){out->type=p->e[i].type;out->matched=TRUE;}
    if(key_type&&p->e[i].type==key_type)out->keys++;
  }
  good=!known||out->matched;
done:
  if(!VirtualFree(p,0,MEM_RELEASE)){good=0;if(retryable)*retryable=FALSE;}
  if(!good)ZeroMemory(out,sizeof(*out));
  return good;
}
/* Query-only handles, never all-access, for the prospective observer path.
 * Reject stale process identity before collecting any type counts. */
static int capture_identity_ex(HANDLE process,DWORD pid,FILETIME expected,ULONG key_type,Census *out,BOOL *retryable){
  if(retryable)*retryable=FALSE;
  FILETIME created,exited,kernel,user;
  ZeroMemory(out,sizeof(*out));
  if(GetProcessId(process)!=pid||!GetProcessTimes(process,&created,&exited,&kernel,&user)||
     CompareFileTime(&created,&expected)!=0)return 0;
  /* GetExitCodeProcess is not a reliable liveness discriminator for exit
   * code STILL_ACTIVE. Use the separate SYNCHRONIZE right for an exit gate. */
  if(WaitForSingleObject(process,0)!=WAIT_TIMEOUT)return 0;
  if(!capture(process,NULL,key_type,out,retryable)){
    if(WaitForSingleObject(process,0)!=WAIT_TIMEOUT&&retryable)*retryable=FALSE;
    return 0;
  }
  if(WaitForSingleObject(process,0)!=WAIT_TIMEOUT){
    ZeroMemory(out,sizeof(*out));return 0;
  }
  return 1;
}
static int capture_identity(HANDLE process,DWORD pid,FILETIME expected,ULONG key_type,Census *out){
  return capture_identity_ex(process,pid,expected,key_type,out,NULL);
}
typedef struct {unsigned attempts;unsigned long long elapsed_us;} RetryInfo;
/* Soft inter-attempt budget, not cancellation of a synchronous OS query. */
static int capture_bounded(HANDLE process,DWORD pid,FILETIME expected,ULONG key_type,
                           Census *out,RetryInfo *info){
  LARGE_INTEGER freq,start,now;
  ZeroMemory(out,sizeof(*out));ZeroMemory(info,sizeof(*info));
  if(!QueryPerformanceFrequency(&freq)||freq.QuadPart<=0||!QueryPerformanceCounter(&start))return 0;
  for(unsigned i=0;i<RETRY_MAX;i++){
    if(!QueryPerformanceCounter(&now)||now.QuadPart<start.QuadPart)return 0;
    if(i&&(double)(now.QuadPart-start.QuadPart)*1000000.0/(double)freq.QuadPart>=RETRY_BUDGET_US)break;
    BOOL retryable=FALSE;
    info->attempts++;
    int good=capture_identity_ex(process,pid,expected,key_type,out,&retryable);
    if(!QueryPerformanceCounter(&now)||now.QuadPart<start.QuadPart){ZeroMemory(out,sizeof(*out));return 0;}
    info->elapsed_us=(unsigned long long)((double)(now.QuadPart-start.QuadPart)*1000000.0/(double)freq.QuadPart);
    if(good)return 1;
    if(!retryable||info->elapsed_us>=RETRY_BUDGET_US||i+1==RETRY_MAX)break;
    Sleep(2);
  }
  if(QueryPerformanceCounter(&now)&&now.QuadPart>=start.QuadPart)
    info->elapsed_us=(unsigned long long)((double)(now.QuadPart-start.QuadPart)*1000000.0/(double)freq.QuadPart);
  return 0;
}
static int hosted(void){
  wchar_t a[32],b[32],c[32];
  return GetEnvironmentVariableW(L"GITHUB_ACTIONS",a,32)&&!wcscmp(a,L"true")&&
    GetEnvironmentVariableW(L"RUNNER_OS",b,32)&&!wcscmp(b,L"Windows")&&
    GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT",c,32)&&!wcscmp(c,L"github-hosted");
}
static int child(wchar_t **argv){
  HANDLE ev[8];static HKEY keys[NKEYS];int ok=0;
  for(int i=0;i<8;i++)ev[i]=(HANDLE)(uintptr_t)_wcstoui64(argv[i+2],NULL,10);
  /* First HKCU access may initialize an additional process-local cached
   * root handle. Perform the exact same read-only open/close before taking
   * the baseline; retain strict expected delta and return-to-baseline checks. */
  HKEY warm=NULL;
  if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&warm)!=ERROR_SUCCESS)goto done;
  if(RegCloseKey(warm)!=ERROR_SUCCESS)goto done;
  if(!SetEvent(ev[0])||WaitForSingleObject(ev[1],WAIT_MS)!=WAIT_OBJECT_0)goto done;
  for(int i=0;i<NKEYS;i++)if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&keys[i])!=ERROR_SUCCESS)goto done;
  if(!SetEvent(ev[2])||WaitForSingleObject(ev[3],WAIT_MS)!=WAIT_OBJECT_0)goto done;
  for(int i=0;i<NKEYS;i++){if(RegCloseKey(keys[i])!=ERROR_SUCCESS)goto done;keys[i]=NULL;}
  if(!SetEvent(ev[4])||WaitForSingleObject(ev[5],WAIT_MS)!=WAIT_OBJECT_0)goto done;
  /* Recreate the real-report scale before starting active churn. */
  for(int i=0;i<NKEYS;i++)if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&keys[i])!=ERROR_SUCCESS)goto done;
  if(!SetEvent(ev[6]))goto done;
  ULONGLONG until=GetTickCount64()+WAIT_MS;
  while(GetTickCount64()<until){
    DWORD stop=WaitForSingleObject(ev[7],0);
    if(stop==WAIT_OBJECT_0){ok=1;break;}
    if(stop!=WAIT_TIMEOUT)goto done;
    HKEY rotating=NULL;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&rotating)!=ERROR_SUCCESS)goto done;
    Sleep(1);
    if(RegCloseKey(rotating)!=ERROR_SUCCESS)goto done;
    Sleep(1);
  }
  if(ok)for(int i=0;i<NKEYS;i++){
    if(RegCloseKey(keys[i])!=ERROR_SUCCESS){ok=0;goto done;}keys[i]=NULL;
  }
done:
  for(int i=0;i<NKEYS;i++)if(keys[i])RegCloseKey(keys[i]);
  return ok?0:3;
}
/* Hosted-only helper test. Only the allowlisted pipe writer is inherited.
 * Worker receives identity, not expected counts; parent verifies fixture truth.
 * No production invocation or arbitrary process termination. */
/* Fixed-size versioned numeric wire format; unavailable never means zero keys.
 * All values checked against the caller's expected process identity. */
typedef struct {
  uint32_t version,pid,start_low,start_high,status,total,keys,attempts;
  uint64_t elapsed_us;
} HelperResult;
static int wire_valid(const HelperResult *r,DWORD pid,FILETIME start,DWORD code,DWORD bytes){
  if(bytes!=sizeof(*r)||r->version!=1||r->pid!=pid||
     r->start_low!=start.dwLowDateTime||r->start_high!=start.dwHighDateTime||
     r->attempts<1||r->attempts>RETRY_MAX)return 0;
  if(r->status==1)return code==0&&r->total>0&&r->keys<=r->total;
  return r->status==0&&code==4&&!r->total&&!r->keys;
}
static int wire_selftest(void){
  FILETIME t={123,456};
  HelperResult r={1,789,123,456,1,65613,65538,2,5000},bad;
  if(sizeof(r)!=40||!wire_valid(&r,789,t,0,sizeof(r)))return 0;
  if(wire_valid(&r,789,t,4,sizeof(r))||wire_valid(&r,789,t,0,sizeof(r)-1)||
     wire_valid(&r,789,t,0,sizeof(r)+1)||wire_valid(&r,790,t,0,sizeof(r)))return 0;
  bad=r;bad.version=2;if(wire_valid(&bad,789,t,0,sizeof(bad)))return 0;
  bad=r;bad.start_low++;if(wire_valid(&bad,789,t,0,sizeof(bad)))return 0;
  bad=r;bad.keys=bad.total+1;if(wire_valid(&bad,789,t,0,sizeof(bad)))return 0;
  bad=r;bad.attempts=5;if(wire_valid(&bad,789,t,0,sizeof(bad)))return 0;
  bad=r;bad.status=0;if(wire_valid(&bad,789,t,4,sizeof(bad)))return 0;
  bad.total=bad.keys=0;
  return wire_valid(&bad,789,t,4,sizeof(bad));
}
static int parse_number(const wchar_t *s,unsigned long long max,unsigned long long *v){
  unsigned long long n=0;
  if(!s||!*s)return 0;
  for(;*s;s++){
    if(*s<L'0'||*s>L'9')return 0;
    unsigned d=(unsigned)(*s-L'0');
    if(d>max||n>(max-d)/10)return 0;
    n=n*10+d;
  }
  *v=n;return 1;
}
static int helper(wchar_t **argv){
  unsigned long long pid64=0,lo=0,hi=0,out64=0;
  if(!parse_number(argv[2],UINT32_MAX,&pid64)||!pid64||
     !parse_number(argv[3],UINT32_MAX,&lo)||!parse_number(argv[4],UINT32_MAX,&hi)||
     !parse_number(argv[6],UINTPTR_MAX,&out64)||!out64)return 3;
  DWORD pid=(DWORD)pid64;
  FILETIME expected={(DWORD)lo,(DWORD)hi};
#ifdef C545D_KEY_CANDIDATE_ONLY
  /* Candidate accepts no injected delay or synthetic child mode. */
  if(wcscmp(argv[5],L"normal"))return 3;
#else
  int hang=!wcscmp(argv[5],L"hang");
  if(!hang&&wcscmp(argv[5],L"normal"))return 3;
#endif
  HANDLE output=(HANDLE)(uintptr_t)out64;
  if(GetFileType(output)!=FILE_TYPE_PIPE)return 3;
  query=(QUERY)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationProcess");
  HKEY key=NULL; Census cal={0},result={0};RetryInfo info={0};
  if(!query||RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&key)!=ERROR_SUCCESS)return 3;
  int valid=capture(GetCurrentProcess(),(HANDLE)key,0,&cal,NULL);
  if(RegCloseKey(key)!=ERROR_SUCCESS||!valid)return 3;
  HANDLE target=OpenProcess(PROCESS_QUERY_INFORMATION|SYNCHRONIZE,FALSE,pid);
  if(!target)return 3;
  wchar_t image[32768];DWORD image_len=32768;
  if(!QueryFullProcessImageNameW(target,0,image,&image_len)||
     CompareStringOrdinal(image,-1,argv[7],-1,TRUE)!=CSTR_EQUAL){
    CloseHandle(target);return 5;
  }
  int good=capture_bounded(target,pid,expected,cal.type,&result,&info);
  CloseHandle(target);
  /* Counts are discovered, never supplied by caller. */
  HelperResult r={1,pid,expected.dwLowDateTime,expected.dwHighDateTime,good?1u:0u,
    good?result.total:0,good?result.keys:0,info.attempts,info.elapsed_us};
  DWORD written=0;
  if(!WriteFile(output,&r,sizeof(r),&written,NULL)||written!=sizeof(r))return 3;
  CloseHandle(output);
#ifndef C545D_KEY_CANDIDATE_ONLY
  if(hang)Sleep(10000); /* injected hosted control only */
#endif
  return good?0:4;
}
static int helper_case(const wchar_t *exe,const wchar_t *expected_image,DWORD pid,FILETIME created,Census known,
                       int mode,unsigned long long *elapsed_ms){
  wchar_t cmd[32768];PROCESS_INFORMATION p={0};STARTUPINFOEXW si={0};si.StartupInfo.cb=sizeof(si);
  SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE};
  HANDLE input=NULL,output=NULL;
  SIZE_T attr_size=0;
  DWORD code=99;int ok=0,initialized=0;
  ULONGLONG begin=GetTickCount64();
  if(mode==1)created.dwLowDateTime^=1;
  if(!CreatePipe(&input,&output,&sa,4096)||!SetHandleInformation(input,HANDLE_FLAG_INHERIT,0))goto finish;
  InitializeProcThreadAttributeList(NULL,1,0,&attr_size);
  if(!attr_size)goto finish;
  si.lpAttributeList=(LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(),0,attr_size);
  if(!si.lpAttributeList||!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&attr_size))goto finish;
  initialized=1;
  if(!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,&output,sizeof(output),NULL,NULL))goto finish;
  if(swprintf_s(cmd,32768,L"\"%s\" --helper %lu %lu %lu %s %llu \"%s\"",exe,
      (unsigned long)pid,(unsigned long)created.dwLowDateTime,(unsigned long)created.dwHighDateTime,
      (mode==2||mode==4)?L"hang":L"normal",
      (unsigned long long)(uintptr_t)output,mode==3?L"C:\\C545D_invalid_target.exe":expected_image)<0)goto finish;
  if(!CreateProcessW(exe,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,NULL,NULL,&si.StartupInfo,&p))goto finish;
  CloseHandle(output);output=NULL;
  DWORD wait=WaitForSingleObject(p.hProcess,mode==2?250:5000);
  if(wait==WAIT_OBJECT_0&&mode==4){
    ok=GetExitCodeProcess(p.hProcess,&code)&&code==3;
  }else if(wait==WAIT_OBJECT_0&&mode==3){
    ok=GetExitCodeProcess(p.hProcess,&code)&&code==5;
  }else if(wait==WAIT_OBJECT_0&&mode!=2){
    HelperResult r={0};DWORD available=0,read=0;
    /* No blocking read: accept only one exact-size record after child exit. */
    ok=GetExitCodeProcess(p.hProcess,&code)&&PeekNamedPipe(input,NULL,0,NULL,&available,NULL)&&
       available==sizeof(r)&&ReadFile(input,&r,sizeof(r),&read,NULL)&&wire_valid(&r,pid,created,code,read)&&
       ((mode==0&&r.status==1&&r.total==known.total&&r.keys==known.keys)||(mode==1&&r.status==0));
  }else if(wait==WAIT_TIMEOUT&&mode==2){
    /* Deliberately discard any already written result on timeout. */
    ok=TerminateProcess(p.hProcess,9)&&WaitForSingleObject(p.hProcess,5000)==WAIT_OBJECT_0&&
       GetExitCodeProcess(p.hProcess,&code)&&code==9;
  }
finish:
  if(p.hProcess){
    if(WaitForSingleObject(p.hProcess,0)==WAIT_TIMEOUT){
      TerminateProcess(p.hProcess,9);WaitForSingleObject(p.hProcess,5000);ok=0;
    }
    CloseHandle(p.hThread);CloseHandle(p.hProcess);
  }
  if(initialized)DeleteProcThreadAttributeList(si.lpAttributeList);
  if(si.lpAttributeList)HeapFree(GetProcessHeap(),0,si.lpAttributeList);
  if(input)CloseHandle(input);if(output)CloseHandle(output);
  *elapsed_ms=GetTickCount64()-begin;
  return ok;
}
int wmain(int argc,wchar_t **argv){
#if defined(C545D_KEY_CANDIDATE_ONLY) && !defined(C545D_KEY_WORKER_ONLY)
#error Candidate must be worker only
#endif
#ifndef C545D_KEY_CANDIDATE_ONLY
  if(!hosted())return 2;
#endif
#ifndef C545D_KEY_WORKER_ONLY
  if(argc==10&&!wcscmp(argv[1],L"--child"))return child(argv);
#endif
  if(argc==8&&!wcscmp(argv[1],L"--helper"))return helper(argv);
#ifdef C545D_KEY_WORKER_ONLY
  return 2;
#else
  if(argc!=3)return 2;
  const wchar_t *worker_exe=argv[1],*hosted_worker_exe=argv[2];
  unsigned long long number=0;
  if(!parse_number(L"4294967295",UINT32_MAX,&number)||number!=UINT32_MAX||
     parse_number(L"4294967296",UINT32_MAX,&number)||parse_number(L"-1",UINT32_MAX,&number)||
     parse_number(L"1x",UINT32_MAX,&number)||parse_number(L"",UINT32_MAX,&number)||
     parse_number(L" 1",UINT32_MAX,&number)||parse_number(L"18446744073709551616",UINT64_MAX,&number))return 3;
  puts("C545D_KEY_HELPER_ARGS_PASS,positive=1,negative=6,expected_counts_supplied=0");
  if(!wire_selftest())return 3;
  puts("C545D_KEY_WIRE_SELFTEST,positive=2,negative=9,bytes=40");
  query=(QUERY)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationProcess");
  if(!query)return 3;
  HKEY key=NULL; Census cal={0},base={0},held={0},released={0};
  if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software",0,KEY_READ,&key)!=ERROR_SUCCESS)return 3;
  int calibrated=capture(GetCurrentProcess(),(HANDLE)key,0,&cal,NULL);
  RegCloseKey(key);
  if(!calibrated)return 3;
  SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE};
  HANDLE ev[8]={0};PROCESS_INFORMATION pi={0};STARTUPINFOW si={0};si.cb=sizeof(si);
  wchar_t exe[32768],cmd[32768];DWORD exit_code=3;int ok=0,stage=1;
  HANDLE read_query=NULL,limited=NULL;
  FILETIME created,exited,kernel,user,wrong;
  Census low={0},stale={0};int limited_ok=0,stale_rejected=0;
  unsigned accepted=0,rejected=0,seen_empty=0,seen_held=0;int exited_rejected=0;
  unsigned first_ok=0,attempt_total=0,attempt_max=0,soft_over=0;
  unsigned long long elapsed_sum=0,elapsed_max=0,cpu_delta=0;
  FILETIME self_c,self_e,self_k0,self_u0,self_k1,self_u1;
  DWORD self_handles0=0,self_handles1=0;
  unsigned long long helper_ms[5]={0};int helper_ok=0,helper_stale=0,helper_timeout=0,helper_wrong_image=0,target_unchanged=0,candidate_delay_rejected=0;
  RetryInfo stale_info={0},dead_info={0};
  LARGE_INTEGER freq={0},t0={0},t1={0};unsigned long long held_us=0;
  DWORD len=GetModuleFileNameW(NULL,exe,32768);
  if(!len||len>=32000)goto done;
  for(int i=0;i<8;i++)if(!(ev[i]=CreateEventW(&sa,TRUE,FALSE,NULL)))goto done;
  if(swprintf_s(cmd,32768,L"\"%s\" --child %llu %llu %llu %llu %llu %llu %llu %llu",exe,
    (unsigned long long)(uintptr_t)ev[0],(unsigned long long)(uintptr_t)ev[1],
    (unsigned long long)(uintptr_t)ev[2],(unsigned long long)(uintptr_t)ev[3],
    (unsigned long long)(uintptr_t)ev[4],(unsigned long long)(uintptr_t)ev[5],
    (unsigned long long)(uintptr_t)ev[6],(unsigned long long)(uintptr_t)ev[7])<0)goto done;
  if(!CreateProcessW(exe,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,NULL,&si,&pi))goto done;
  stage=2;
  if(WaitForSingleObject(ev[0],WAIT_MS)!=WAIT_OBJECT_0||
     !GetProcessTimes(pi.hProcess,&created,&exited,&kernel,&user))goto done;
  read_query=OpenProcess(PROCESS_QUERY_INFORMATION|SYNCHRONIZE,FALSE,pi.dwProcessId);
  limited=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pi.dwProcessId);
  if(!read_query||!capture_identity(read_query,pi.dwProcessId,created,cal.type,&base))goto done;
  wrong=created;wrong.dwLowDateTime^=1;
  stale_rejected=!capture_bounded(read_query,pi.dwProcessId,wrong,cal.type,&stale,&stale_info)&&
                 stale.total==0&&stale.keys==0&&stale_info.attempts==1;
  if(!stale_rejected)goto done;
  limited_ok=limited&&capture_identity(limited,pi.dwProcessId,created,cal.type,&low)&&
             low.total==base.total&&low.keys==base.keys;
  stage=3;
  if(!SetEvent(ev[1])||WaitForSingleObject(ev[2],WAIT_MS)!=WAIT_OBJECT_0||
     !QueryPerformanceFrequency(&freq)||!QueryPerformanceCounter(&t0)||
     !capture_identity(read_query,pi.dwProcessId,created,cal.type,&held)||
     !QueryPerformanceCounter(&t1)||freq.QuadPart<=0||t1.QuadPart<t0.QuadPart)goto done;
  held_us=(unsigned long long)((double)(t1.QuadPart-t0.QuadPart)*1000000.0/(double)freq.QuadPart);
  stage=8;
  helper_ok=helper_case(worker_exe,exe,pi.dwProcessId,created,held,0,&helper_ms[0]);
  helper_stale=helper_case(worker_exe,exe,pi.dwProcessId,created,held,1,&helper_ms[1]);
  helper_timeout=helper_case(hosted_worker_exe,exe,pi.dwProcessId,created,held,2,&helper_ms[2]);
  candidate_delay_rejected=helper_case(worker_exe,exe,pi.dwProcessId,created,held,4,&helper_ms[4]);
  helper_wrong_image=helper_case(worker_exe,exe,pi.dwProcessId,created,held,3,&helper_ms[3]);
  Census post_helper={0};
  target_unchanged=capture_identity(read_query,pi.dwProcessId,created,cal.type,&post_helper)&&
    post_helper.total==held.total&&post_helper.keys==held.keys;
  if(!helper_ok||!helper_stale||!helper_timeout||!helper_wrong_image||!candidate_delay_rejected||!target_unchanged)goto done;
  stage=4;
  if(!SetEvent(ev[3])||WaitForSingleObject(ev[4],WAIT_MS)!=WAIT_OBJECT_0||!capture_identity(read_query,pi.dwProcessId,created,cal.type,&released))goto done;
  stage=5;
  if(held.keys!=base.keys+NKEYS||held.total!=base.total+NKEYS||
     released.keys!=base.keys||released.total!=base.total)goto done;
  stage=6;
  if(!SetEvent(ev[5])||WaitForSingleObject(ev[6],WAIT_MS)!=WAIT_OBJECT_0)goto done;
  if(!GetProcessHandleCount(GetCurrentProcess(),&self_handles0)||!GetProcessTimes(GetCurrentProcess(),&self_c,&self_e,&self_k0,&self_u0))goto done;
  for(unsigned i=0;i<CHURN_SAMPLES;i++){
    Census live={0};
    RetryInfo ri={0};
    int good=capture_bounded(read_query,pi.dwProcessId,created,cal.type,&live,&ri);
    if(!ri.attempts||ri.attempts>RETRY_MAX)goto done;
    attempt_total+=ri.attempts;
    if(ri.attempts>attempt_max)attempt_max=ri.attempts;
    elapsed_sum+=ri.elapsed_us;
    if(ri.elapsed_us>elapsed_max)elapsed_max=ri.elapsed_us;
    if(ri.elapsed_us>RETRY_BUDGET_US)soft_over++;
    if(good){
      if(ri.attempts==1)first_ok++;
      if(live.total==held.total&&live.keys==held.keys)seen_empty++;
      else if(live.total==held.total+1&&live.keys==held.keys+1)seen_held++;
      else goto done;
      accepted++;
    }else{
      if(live.total||live.keys||live.type||live.matched)goto done;
      rejected++;
    }
    Sleep(1);
  }
  if(!GetProcessHandleCount(GetCurrentProcess(),&self_handles1)||!GetProcessTimes(GetCurrentProcess(),&self_c,&self_e,&self_k1,&self_u1))goto done;
  ULARGE_INTEGER k0,k1,u0,u1;k0.LowPart=self_k0.dwLowDateTime;k0.HighPart=self_k0.dwHighDateTime;k1.LowPart=self_k1.dwLowDateTime;k1.HighPart=self_k1.dwHighDateTime;
  u0.LowPart=self_u0.dwLowDateTime;u0.HighPart=self_u0.dwHighDateTime;u1.LowPart=self_u1.dwLowDateTime;u1.HighPart=self_u1.dwHighDateTime;
  if(k1.QuadPart<k0.QuadPart||u1.QuadPart<u0.QuadPart)goto done;
  cpu_delta=k1.QuadPart-k0.QuadPart+u1.QuadPart-u0.QuadPart;
  if(!accepted||accepted+rejected!=CHURN_SAMPLES||!seen_empty||!seen_held||self_handles0!=self_handles1)goto done;
  stage=7;
  if(!SetEvent(ev[7])||WaitForSingleObject(pi.hProcess,WAIT_MS)!=WAIT_OBJECT_0||
     !GetExitCodeProcess(pi.hProcess,&exit_code)||exit_code)goto done;
  Census dead={0};
  exited_rejected=!capture_bounded(read_query,pi.dwProcessId,created,cal.type,&dead,&dead_info)&&
                  !dead.total&&!dead.keys&&!dead.type&&!dead.matched&&dead_info.attempts==1;
  if(!exited_rejected)goto done;
  ok=1;stage=0;
done:
  if(limited)CloseHandle(limited);
  if(read_query)CloseHandle(read_query);
  if(pi.hProcess){
    /* Only disposable child created above, never a recorder. */
    if(WaitForSingleObject(pi.hProcess,0)==WAIT_TIMEOUT){TerminateProcess(pi.hProcess,3);WaitForSingleObject(pi.hProcess,5000);}
    CloseHandle(pi.hProcess);
  }
  if(pi.hThread)CloseHandle(pi.hThread);
  for(int i=0;i<8;i++)if(ev[i])CloseHandle(ev[i]);
  printf("C545D_KEY_CANDIDATE_MODE,delay_rejected=%d,timeout_control_separate=1,production_install_approved=0\n",candidate_delay_rejected);
  printf("C545D_KEY_SEPARATE_WORKER,external_binary=1,wrong_image_rejected=%d,host_qualified=0\n",helper_wrong_image);
  printf("C545D_KEY_HELPER_ISOLATION,normal=%d,stale_rejected=%d,timeout_reaped=%d,target_unchanged=%d,normal_ms=%llu,stale_ms=%llu,timeout_total_ms=%llu,wait_budget_ms=250,host_qualified=0\n",
    helper_ok,helper_stale,helper_timeout,target_unchanged,helper_ms[0],helper_ms[1],helper_ms[2]);
  printf("C545D_KEY_CENSUS_ACTIVE_SCALE,held_total=%lu,samples=%u,self_handles_before=%lu,self_handles_after=%lu,self_cpu_100ns=%llu,host_qualified=0\n",
    (unsigned long)held.total,CHURN_SAMPLES,(unsigned long)self_handles0,(unsigned long)self_handles1,cpu_delta);
  printf("C545D_KEY_CENSUS_RETRY,samples=%u,first_ok=%u,accepted=%u,rescued=%u,unavailable=%u,attempt_total=%u,attempt_max=%u,elapsed_sum_us=%llu,elapsed_max_us=%llu,soft_budget_over=%u,stale_attempts=%u,exited_attempts=%u,host_qualified=0\n",
    CHURN_SAMPLES,first_ok,accepted,accepted-first_ok,rejected,attempt_total,attempt_max,elapsed_sum,elapsed_max,soft_over,stale_info.attempts,dead_info.attempts);
  printf("C545D_KEY_CENSUS_CHURN,samples=%u,accepted=%u,rejected=%u,empty=%u,held=%u,exited_rejected=%d,host_qualified=0\n",
    CHURN_SAMPLES,accepted,rejected,seen_empty,seen_held,exited_rejected);
  printf("C545D_KEY_CENSUS_SCALE,expected_delta=%d,held_snapshot_us=%llu,buffer_cap_bytes=%u,host_qualified=0\n",NKEYS,held_us,LIMIT);
  printf("C545D_KEY_CENSUS_ACCESS,query_only_complete=%d,limited_baseline_match=%d,stale_start_rejected=%d,host_qualified=0\n",
    ok,limited_ok,stale_rejected);
  printf("C545D_KEY_CENSUS_CAPABILITY,complete=%d,stage=%d,base_total=%lu,held_total=%lu,released_total=%lu,base_keys=%lu,held_keys=%lu,released_keys=%lu,expected_delta=%d,host_qualified=0\n",
    ok,stage,(unsigned long)base.total,(unsigned long)held.total,(unsigned long)released.total,
    (unsigned long)base.keys,(unsigned long)held.keys,(unsigned long)released.keys,NKEYS);
  return ok?0:3;
#endif
}
