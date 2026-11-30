/* Hosted Windows CI only. Same PID, one gst_init/deinit; autonomously
 * probe owned loopback TCP before fresh strict RTSP recording. Bounded
 * fixture backoff, not production retry policy or a GUI stop test. */
#define main c545d_fault_fixture_main
#include "c545d_native_fault_mp4_ci.c"
#undef main
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <gio/gio.h>
/* CI-only loopback TCP readiness probe. A successful TCP connect is
 * NOT RTSP readiness: the subsequent epoch still has all media gates.
 * No external readiness file, no forced process restart. */
static gboolean probe(void){
  GSocketClient *client=g_socket_client_new();GError *err=NULL;
  g_socket_client_set_enable_proxy(client,FALSE);
  g_socket_client_set_timeout(client,1);
  GSocketConnection *conn=g_socket_client_connect_to_host(client,"127.0.0.1",554,NULL,&err);
  gboolean ok=conn!=NULL;
  if(conn){ok=g_io_stream_close(G_IO_STREAM(conn),NULL,NULL);g_object_unref(conn);}
  g_clear_error(&err);g_object_unref(client);return ok;
}
static gboolean wait_recovery(void){
  gint64 end=g_get_monotonic_time()+90*G_TIME_SPAN_SECOND;
  guint delay=250,attempt=0,failed=0;
  while(g_get_monotonic_time()<end&&attempt<64){
    attempt++;
    gboolean connected=probe();
    fprintf(stderr,"C545D_NATIVE_RECONNECT_ATTEMPT,attempt=%u,connected=%u,delay_ms=%u\n",attempt,connected?1u:0u,connected?0u:delay);
    fflush(stderr);
    if(connected){
      fprintf(stderr,"C545D_NATIVE_RECONNECT_READY,failed=%u,attempts=%u\n",failed,attempt);
      fflush(stderr);return TRUE;
    }
    failed++;
    gint64 remaining=end-g_get_monotonic_time();
    if(remaining<=0)break;
    g_usleep((gulong)MIN(remaining,(gint64)delay*1000));
    delay=MIN(delay*2,4000u);
  }
  return FALSE;
}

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
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");
  gboolean ok=census(0)&&epoch(first,1);
  if(ok)ok=wait_recovery()&&epoch(second,2);
  checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");
  g_free(first);g_free(second);
  if(!ok)return 3;
  fprintf(stderr,"C545D_NATIVE_AUTORECOVERY_PASS,epochs=2,gst_init=1,gst_deinit=1,external_server_ready=0,real_camera=0\n");
  fflush(stderr);return 0;
}
