/* CI-only concurrent first-use test for deferred Win32 AppInfo.
 * No registry mutations, no forced GIO loads, no real package data output.
 * Parent owns timeout; all GAppInfoMonitor refs freed in creating context.
 */
#include <windows.h>
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define WORKERS 8
#define ROUNDS 4
typedef struct {
  unsigned index, ready, ok, count, monitor_ok, file_ok;
  char hash[65];
  HANDLE gate, ready_event;
} Worker;
static gboolean identity(const wchar_t *name,const wchar_t *env){
  wchar_t a[32768],b[32768];
  HMODULE m=GetModuleHandleW(name);
  DWORD n=GetEnvironmentVariableW(env,b,G_N_ELEMENTS(b));
  DWORD k=m?GetModuleFileNameW(m,a,G_N_ELEMENTS(a)):0;
  return n>0&&n<G_N_ELEMENTS(b)&&k>0&&k<G_N_ELEMENTS(a)&&_wcsicmp(a,b)==0;
}
static gint cmp(gconstpointer a,gconstpointer b){
  return g_strcmp0(*(char*const*)a,*(char*const*)b);
}
static gboolean snapshot(unsigned *count,char out[65]){
  GList *apps=g_app_info_get_all();
  GPtrArray *ids=g_ptr_array_new_with_free_func(g_free);
  GChecksum *sum=g_checksum_new(G_CHECKSUM_SHA256);
  for(GList *p=apps;p;p=p->next){
    const char *id=g_app_info_get_id(G_APP_INFO(p->data));
    g_ptr_array_add(ids,g_strdup(id?id:""));
  }
  g_ptr_array_sort(ids,cmp);
  for(guint i=0;i<ids->len;i++){
    const char *id=g_ptr_array_index(ids,i);
    g_checksum_update(sum,(const guchar*)id,strlen(id)+1);
  }
  *count=ids->len;
  g_strlcpy(out,g_checksum_get_string(sum),65);
  g_checksum_free(sum);
  g_ptr_array_unref(ids);
  g_list_free_full(apps,g_object_unref);
  return *count>0;
}
static gboolean file_roundtrip(unsigned index){
  char path[96],payload[32];GError *err=NULL;
  gchar *back=NULL;gsize len=0;
  g_snprintf(path,sizeof path,"concurrent-%lu-%u.tmp",(unsigned long)GetCurrentProcessId(),index);
  g_snprintf(payload,sizeof payload,"worker-%u",index);
  GFile *f=g_file_new_for_path(path);
  gboolean ok=g_file_replace_contents(f,payload,strlen(payload),NULL,FALSE,G_FILE_CREATE_PRIVATE,NULL,NULL,&err);
  if(ok)ok=g_file_load_contents(f,NULL,&back,&len,NULL,&err);
  if(ok)ok=len==strlen(payload)&&memcmp(back,payload,len)==0;
  if(!g_file_delete(f,NULL,NULL))ok=FALSE;
  g_free(back);g_clear_error(&err);g_object_unref(f);
  return ok;
}
static gpointer worker_main(gpointer arg){
  Worker *w=arg;
  GMainContext *ctx=g_main_context_new();
  GAppInfoMonitor *monitor=NULL;
  g_main_context_push_thread_default(ctx);
  w->file_ok=file_roundtrip(w->index);
  w->ready=SetEvent(w->ready_event)!=0;
  if(!w->ready||WaitForSingleObject(w->gate,20000)!=WAIT_OBJECT_0)goto done;
  /* Even workers first enter monitor-only init; odd workers first query.
   * All have separate thread-default contexts and a common release gate. */
  if((w->index&1)==0){
    monitor=g_app_info_monitor_get();
    w->monitor_ok=monitor!=NULL;
    if(!w->monitor_ok)goto done;
  }
  if(!snapshot(&w->count,w->hash))goto done;
  if(!monitor){
    monitor=g_app_info_monitor_get();
    w->monitor_ok=monitor!=NULL;
    if(!w->monitor_ok)goto done;
  }
  for(unsigned i=1;i<ROUNDS;i++){
    char h[65];unsigned n=0;
    if(!snapshot(&n,h)||n!=w->count||strcmp(h,w->hash))goto done;
    /* Bounded dispatch; no assumptions about spurious external notifications. */
    for(unsigned k=0;k<32&&g_main_context_pending(ctx);k++)
      g_main_context_iteration(ctx,FALSE);
  }
  w->ok=w->file_ok;
done:
  if(monitor)g_object_unref(monitor);
  g_main_context_pop_thread_default(ctx);
  g_main_context_unref(ctx);
  return NULL;
}
int main(void){
  const char *ci=g_getenv("GITHUB_ACTIONS"),*os=g_getenv("RUNNER_OS");
  if(g_strcmp0(ci,"true")||g_strcmp0(os,"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  if(!identity(L"gio-2.0-0.dll",L"C545D_EXPECTED_GIO_DLL")||
     !identity(L"glib-2.0-0.dll",L"C545D_EXPECTED_GLIB_DLL"))return 3;
  puts("C545D_DEFER_CONCURRENT_IDENTITY,gio=1,glib=1");fflush(stdout);
  Worker workers[WORKERS]={0};
  GThread *threads[WORKERS]={0};
  HANDLE ready[WORKERS]={0};
  HANDLE gate=CreateEventW(NULL,TRUE,FALSE,NULL);
  if(!gate)return 4;
  unsigned created=0;int rc=0;
  for(unsigned i=0;i<WORKERS;i++){
    ready[i]=CreateEventW(NULL,TRUE,FALSE,NULL);
    if(!ready[i]){rc=5;break;}
    workers[i].index=i;workers[i].gate=gate;workers[i].ready_event=ready[i];
    GError *err=NULL;
    threads[i]=g_thread_try_new("demand-ci",worker_main,&workers[i],&err);
    g_clear_error(&err);
    if(!threads[i]){rc=6;break;}
    created++;
  }
  if(!rc&&WaitForMultipleObjects(WORKERS,ready,TRUE,20000)!=WAIT_OBJECT_0)rc=7;
  if(!rc){puts("C545D_DEFER_CONCURRENT_RELEASE,workers=8,monitor_first=4,query_first=4");fflush(stdout);}
  if(!SetEvent(gate))rc=8;
  for(unsigned i=0;i<created;i++)g_thread_join(threads[i]);
  for(unsigned i=0;i<WORKERS;i++)if(ready[i])CloseHandle(ready[i]);
  CloseHandle(gate);
  if(rc)return rc;
  for(unsigned i=0;i<WORKERS;i++){
    Worker *w=&workers[i];
    if(!w->ready||!w->ok||!w->file_ok||!w->monitor_ok||
       w->count!=workers[0].count||strcmp(w->hash,workers[0].hash))rc=9;
    printf("C545D_DEFER_CONCURRENT_WORKER,index=%u,ok=%u,monitor=%u,file=%u,count=%u,sha256=%s\n",
           i,w->ok,w->monitor_ok,w->file_ok,w->count,w->hash);
  }
  fflush(stdout);
  if(!rc){
    puts("C545D_DEFER_CONCURRENT_DONE,workers=8,queries=32,monitors=8,contexts_released=8,files=8");fflush(stdout);
  }
  return rc;
}
