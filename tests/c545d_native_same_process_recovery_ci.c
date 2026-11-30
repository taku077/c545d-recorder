/* Hosted Windows CI only. Same PID, one gst_init/deinit, fresh graph
 * and clock for each epoch. Fixture controller restores the owned server
 * and publishes readiness; not a production reconnect/backoff policy. */
#define main c545d_fault_fixture_main
#include "c545d_native_fault_mp4_ci.c"
#undef main
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
static gboolean census(guint epoch){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD handles=0;
  m.cb=sizeof m;
  if(!GetProcessHandleCount(GetCurrentProcess(),&handles)||
     !GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m))return FALSE;
  fprintf(stderr,"C545D_NATIVE_EPOCH_RESOURCE,epoch=%u,pid=%lu,handles=%lu,private=%llu,working_set=%llu\n",
    epoch,(unsigned long)GetCurrentProcessId(),(unsigned long)handles,
    (unsigned long long)m.PrivateUsage,(unsigned long long)m.WorkingSetSize);
  fflush(stderr);return TRUE;
}
static gboolean epoch(const gchar *path,guint n){
  if(!proof_selftest()||!au_proof_selftest())return FALSE;
  fprintf(stderr,"C545D_NATIVE_AU_SELFTEST_PASS,negative=11,wrap=1\n");fflush(stderr);
  puts("C545D_NATIVE_START_PROOF_SELFTEST_PASS,negative=9,wrap=1");
  if(!run(path,n==1)||!census(n))return FALSE;
  puts("C545D_NATIVE_FAULT_MP4_CANDIDATE_PASS,tracks=3,rtsp=1,eos=1,real_camera=0,production_integrated=0");
  fprintf(stderr,"C545D_NATIVE_SAME_PROCESS_DONE,epoch=%u,pid=%lu\n",n,(unsigned long)GetCurrentProcessId());
  fflush(stderr);return TRUE;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gchar *first=g_build_filename(argv[1],"fault","segment-%03d.mp4",NULL);
  gchar *second=g_build_filename(argv[1],"normal","segment-%03d.mp4",NULL);
  gchar *ready=g_build_filename(argv[1],"server.ready",NULL);
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");
  gboolean ok=!g_file_test(ready,G_FILE_TEST_EXISTS)&&census(0)&&epoch(first,1);
  if(ok){
    gint64 end=g_get_monotonic_time()+120*G_TIME_SPAN_SECOND;
    while(!g_file_test(ready,G_FILE_TEST_IS_REGULAR)&&g_get_monotonic_time()<end)g_usleep(50000);
    ok=g_file_test(ready,G_FILE_TEST_IS_REGULAR)&&epoch(second,2);
  }
  checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");
  g_free(first);g_free(second);g_free(ready);
  if(!ok)return 3;
  fprintf(stderr,"C545D_NATIVE_SAME_PROCESS_PASS,epochs=2,gst_init=1,gst_deinit=1,external_server_ready=1,real_camera=0\n");
  fflush(stderr);return 0;
}
