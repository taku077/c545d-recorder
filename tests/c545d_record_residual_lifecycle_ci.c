/* Hosted CI only. Reuse the already qualified recording lifecycle in ONE
 * process. Do not call gst_deinit between epochs or reset process caches.
 * Separate output directories ensure all fragments can be independently audited.
 */
#define main c545d_record_once
#include "c545d_appinfo_demand_record_ci.c"
#undef main
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
     g_strcmp0(g_getenv("C545D_CI_DEFER_APPINFO"),"1")||
     argc!=2||strcmp(argv[1],"control"))return 2;
  const char *mode=g_getenv("C545D_CI_RECORD_RESIDUAL");
  if(!mode||(strcmp(mode,"queue")&&strcmp(mode,"trace")))return 2;
  wchar_t root[32768];
  DWORD n=GetCurrentDirectoryW(G_N_ELEMENTS(root),root);
  if(!n||n>=G_N_ELEMENTS(root))return 3;
  for(unsigned epoch=1;epoch<=3;epoch++){
    wchar_t dir[32];
    _snwprintf_s(dir,G_N_ELEMENTS(dir),_TRUNCATE,L"epoch-%u",epoch);
    if(!CreateDirectoryW(dir,NULL)||!SetCurrentDirectoryW(dir))return 3;
    printf("C545D_LIFECYCLE_BEGIN,epoch=%u\n",epoch);fflush(stdout);
    char name[]="c545d-record",control[]="control";
    char *args[]={name,control,NULL};
    int rc=c545d_record_once(2,args);
    if(!SetCurrentDirectoryW(root))return 3;
    printf("C545D_LIFECYCLE_END,epoch=%u,rc=%d\n",epoch,rc);fflush(stdout);
    if(rc)return rc;
    /* Allow RTSP server teardown and late disposal to settle; no forced
     * heap trim, process restart, or explicit cache clearing. */
    if(epoch<3)Sleep(2000);
  }
  puts("C545D_LIFECYCLE_DONE,epochs=3,same_process=1");fflush(stdout);
  return 0;
}
