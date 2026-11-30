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
/* CI-only cancellation latch: owner joins any stop requester before clear.
 * Wake the monotonic backoff without polling; cancel GIO outside the lock. */
typedef struct { GMutex lock; GCond cond; GCancellable *cancel; gboolean stopped,waiting; } RetryStop;
typedef enum { RECOVERY_READY, RECOVERY_STOPPED, RECOVERY_FAILED } RecoveryResult;
static void stop_init(RetryStop *s){
  g_mutex_init(&s->lock);g_cond_init(&s->cond);s->cancel=g_cancellable_new();
}
static void stop_clear(RetryStop *s){
  g_clear_object(&s->cancel);g_cond_clear(&s->cond);g_mutex_clear(&s->lock);
}
static gboolean stopped(RetryStop *s){
  g_mutex_lock(&s->lock);gboolean v=s->stopped;g_mutex_unlock(&s->lock);return v;
}
static void request_stop(RetryStop *s){
  g_mutex_lock(&s->lock);s->stopped=TRUE;g_cond_broadcast(&s->cond);g_mutex_unlock(&s->lock);
  g_cancellable_cancel(s->cancel);
}
static gboolean retry_wait(RetryStop *s,gint64 until){
  g_mutex_lock(&s->lock);
  s->waiting=TRUE;g_cond_broadcast(&s->cond);
  while(!s->stopped&&g_get_monotonic_time()<until)
    if(!g_cond_wait_until(&s->cond,&s->lock,until))break;
  s->waiting=FALSE;
  gboolean keep=!s->stopped;g_mutex_unlock(&s->lock);return keep;
}
static gboolean probe(RetryStop *s){
  if(stopped(s))return FALSE;
  GSocketClient *client=g_socket_client_new();GError *err=NULL;
  g_socket_client_set_enable_proxy(client,FALSE);
  g_socket_client_set_timeout(client,1);
  GSocketConnection *conn=g_socket_client_connect_to_host(client,"127.0.0.1",554,s->cancel,&err);
  gboolean ok=conn!=NULL;
  /* Always attempt cleanup even when the operation has been cancelled. */
  if(conn){ok=g_io_stream_close(G_IO_STREAM(conn),NULL,NULL);g_object_unref(conn);}
  g_clear_error(&err);g_object_unref(client);return ok&&!stopped(s);
}
static RecoveryResult wait_recovery(RetryStop *s,guint delay,guint *attempts){
  gint64 end=g_get_monotonic_time()+90*G_TIME_SPAN_SECOND;
  guint attempt=0,failed=0;
  *attempts=0;
  while(!stopped(s)&&g_get_monotonic_time()<end&&attempt<64){
    attempt++;*attempts=attempt;
    gboolean connected=probe(s);
    if(stopped(s))return RECOVERY_STOPPED;
    fprintf(stderr,"C545D_NATIVE_RECONNECT_ATTEMPT,attempt=%u,connected=%u,delay_ms=%u\n",attempt,connected?1u:0u,connected?0u:delay);
    fflush(stderr);
    if(connected){
      fprintf(stderr,"C545D_NATIVE_RECONNECT_READY,failed=%u,attempts=%u\n",failed,attempt);
      fflush(stderr);return RECOVERY_READY;
    }
    failed++;
    gint64 now=g_get_monotonic_time();
    if(now>=end)break;
    if(!retry_wait(s,MIN(end,now+(gint64)delay*1000)))return RECOVERY_STOPPED;
    delay=MIN(delay*2,4000u);
  }
  return stopped(s)?RECOVERY_STOPPED:RECOVERY_FAILED;
}
/* Independent CI stop arm after both servers have exited. Synchronize on
 * actual backoff entry, not a guessed sleep; use the maximum fixture delay. */
typedef struct {RetryStop *s;gboolean observed;gint64 requested_at;} StopTrial;
static gpointer stop_thread(gpointer arg){
  StopTrial *t=arg;RetryStop *s=t->s;
  gint64 deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
  g_mutex_lock(&s->lock);
  while(!s->waiting&&!s->stopped)
    if(!g_cond_wait_until(&s->cond,&s->lock,deadline))break;
  t->observed=s->waiting;g_mutex_unlock(&s->lock);
  t->requested_at=g_get_monotonic_time();request_stop(s);return NULL;
}
static gboolean stop_trial(void){
  RetryStop s={0};stop_init(&s);
  StopTrial t={&s,FALSE,0};
  GThread *thread=g_thread_new("stop-fixture",stop_thread,&t);
  guint n=0;RecoveryResult rc=wait_recovery(&s,4000,&n);
  gint64 returned=g_get_monotonic_time();g_thread_join(thread);
  gint64 elapsed=returned-t.requested_at;
  gboolean backoff=t.observed&&rc==RECOVERY_STOPPED&&n==1&&elapsed>=0&&elapsed<=G_TIME_SPAN_SECOND;
  /* Once stopped, a fresh retry call must not issue another probe. */
  guint again=99;gboolean latched=wait_recovery(&s,250,&again)==RECOVERY_STOPPED&&again==0;
  /* Exercise actual GIO API with a pre-cancelled token. No claim about
   * cancellation of an in-flight DNS/TCP operation on a physical network. */
  GSocketClient *client=g_socket_client_new();GError *err=NULL;
  g_socket_client_set_enable_proxy(client,FALSE);g_socket_client_set_timeout(client,1);
  GSocketConnection *conn=g_socket_client_connect_to_host(client,"127.0.0.1",554,s.cancel,&err);
  gboolean cancelled=!conn&&g_error_matches(err,G_IO_ERROR,G_IO_ERROR_CANCELLED);
  if(conn){g_io_stream_close(G_IO_STREAM(conn),NULL,NULL);g_object_unref(conn);}
  g_clear_error(&err);g_object_unref(client);stop_clear(&s);
  printf("C545D_NATIVE_STOP_TRIAL,backoff=%u,attempts=%u,latched=%u,pre_cancel=%u,latency_us=%lld\n",
    backoff?1u:0u,n,latched?1u:0u,cancelled?1u:0u,(long long)elapsed);
  return backoff&&latched&&cancelled;
}

/* Verify actual loaded module paths, not just DLL files on disk.
 * The CI controller independently checks staged hashes before and after. */
static gboolean frozen_modules(guint epoch){
  const gchar *dir=g_getenv("C545D_NATIVE_FROZEN_WORKER_DIR");
  if(!dir||!*dir)return FALSE;
  const wchar_t *names[2]={L"gio-2.0-0.dll",L"glib-2.0-0.dll"};
  const gchar *utf8[2]={"gio-2.0-0.dll","glib-2.0-0.dll"};
  for(guint k=0;k<2;k++){
    HMODULE module=GetModuleHandleW(names[k]);
    wchar_t actual[32768],expected[32768];
    gchar *path=g_build_filename(dir,utf8[k],NULL);
    gunichar2 *wide=g_utf8_to_utf16(path,-1,NULL,NULL,NULL);
    g_free(path);
    if(!wide)return FALSE;
    DWORD n=GetFullPathNameW((LPCWSTR)wide,G_N_ELEMENTS(expected),expected,NULL);
    g_free(wide);
    DWORD m=module?GetModuleFileNameW(module,actual,G_N_ELEMENTS(actual)):0;
    if(!n||n>=G_N_ELEMENTS(expected)||!m||m>=G_N_ELEMENTS(actual)||
       CompareStringOrdinal(actual,-1,expected,-1,TRUE)!=CSTR_EQUAL)return FALSE;
  }
  fprintf(stderr,"C545D_NATIVE_FROZEN_MODULES,epoch=%u,loaded_paths=2\n",epoch);fflush(stderr);
  return TRUE;
}

static gboolean census(guint epoch){
  if(!frozen_modules(epoch))return FALSE;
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
  if(!g_strcmp0(argv[1],"--stop-test")){
    gst_init(NULL,NULL);gboolean ok=frozen_modules(3)&&stop_trial();gst_deinit();return ok?0:4;
  }
  gchar *first=g_build_filename(argv[1],"fault","segment-%03d.mp4",NULL);
  gchar *second=g_build_filename(argv[1],"normal","segment-%03d.mp4",NULL);
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");
  gboolean ok=census(0)&&epoch(first,1);
  RetryStop stop={0};stop_init(&stop);guint attempts=0;
  if(ok)ok=wait_recovery(&stop,250,&attempts)==RECOVERY_READY&&!stopped(&stop)&&epoch(second,2);
  stop_clear(&stop);
  checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");
  g_free(first);g_free(second);
  if(!ok)return 3;
  fprintf(stderr,"C545D_NATIVE_AUTORECOVERY_PASS,epochs=2,gst_init=1,gst_deinit=1,external_server_ready=0,real_camera=0\n");
  fflush(stderr);return 0;
}
