/* Hosted-only live integration of the existing worker and private mux pair.
 * One explicit synthetic refusal, no camera, no production runtime changes.
 * Compare original encoded input against closed files independently.
 * This is NOT an oracle for every raw admitted sample. */
#include <string.h>
#include <stdarg.h>
#define build_output stock_build_output
#include "c545d_native_graph_v2_ci.h"
#include "c545d_mux_pressure_ci.h"
#undef build_output

enum { WIRE_CAP=1500 };
static guint64 wire_count[2];
static gchar wire_digest[2][WIRE_CAP][65];
static gboolean wire_bad;
static GMutex wire_lock;
static gboolean inject_refusal,private_mux;
static gboolean expected_plugin(GstElement *e,const gchar *name){
  GstPlugin *p=e?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(gst_element_get_factory(e))):NULL;
  const gchar *actual=p?gst_plugin_get_filename(p):NULL,*expected=g_getenv(name);
  gboolean ok=actual&&expected&&!g_ascii_strcasecmp(actual,expected);
  if(p)gst_object_unref(p);
  return ok;
}
static void wire_buffer(guint track,GstBuffer *b){
  GstMapInfo map;
  gchar *hash=NULL;
  if(b&&gst_buffer_map(b,&map,GST_MAP_READ)){
    if(map.size&&map.size<=16*1024*1024)
      hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,map.data,map.size);
    gst_buffer_unmap(b,&map);
  }
  g_mutex_lock(&wire_lock);
  if(!hash||wire_count[track]>=WIRE_CAP)wire_bad=TRUE;
  else memcpy(wire_digest[track][wire_count[track]++],hash,65);
  g_mutex_unlock(&wire_lock);
  g_free(hash);
}
static GstPadProbeReturn wire_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  guint track=GPOINTER_TO_UINT(data);
  (void)pad;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    wire_buffer(track,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    for(guint i=0;l&&i<gst_buffer_list_length(l);i++)wire_buffer(track,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static GstElement *build_output(void){
  GstElement *out=stock_build_output();
  GstElement *split=out?gst_bin_get_by_name(GST_BIN(out),"mux"):NULL;
  GstElement *inner=split?gst_bin_get_by_name(GST_BIN(split),"muxer"):NULL;
  GstPad *a=split?gst_element_get_static_pad(split,"audio_0"):NULL;
  GstPad *v=split?gst_element_get_static_pad(split,"video"):NULL;
  const guint64 generation=3;
  gboolean ok=expected_plugin(split,"C545D_SPLIT_EXPECT")&&
    expected_plugin(inner,"C545D_QTMUX_EXPECT")&&a&&v;
  if(ok){
    g_object_set(inner,"movie-timescale",48000u,"start-gap-threshold",(guint64)0,NULL);
    g_object_set_data_full(G_OBJECT(split),"c545d-ci-recording-generation",
      g_memdup2(&generation,sizeof generation),g_free);
    if(private_mux){
      g_object_set_data(G_OBJECT(split),"c545d-ci-rollover-enable",GINT_TO_POINTER(1));
      g_object_set_data(G_OBJECT(inner),"c545d-ci-preserve-discont",GINT_TO_POINTER(1));
    }
    if(inject_refusal)g_object_set_data(G_OBJECT(inner),"c545d-ci-inject-prefix-refusal",GINT_TO_POINTER(1));
    gboolean rollover_on=!!g_object_get_data(G_OBJECT(split),"c545d-ci-rollover-enable");
    gboolean preserve_on=!!g_object_get_data(G_OBJECT(inner),"c545d-ci-preserve-discont");
    gboolean refusal_on=!!g_object_get_data(G_OBJECT(inner),"c545d-ci-inject-prefix-refusal");
    g_print("C545D_MUX_FEATURES,rollover=%u,preserve=%u,refusal=%u,publication=0\n",
      (guint)rollover_on,(guint)preserve_on,(guint)refusal_on);
    if(rollover_on!=private_mux||preserve_on!=private_mux||refusal_on!=inject_refusal)ok=FALSE;
    pressure_bind("qtmux_output",inner,FALSE,NULL,"src");
    ok=ok&&gst_pad_add_probe(a,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
          wire_probe,GUINT_TO_POINTER(0),NULL)!=0&&
       gst_pad_add_probe(v,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
          wire_probe,GUINT_TO_POINTER(1),NULL)!=0;
  }
  if(a)gst_object_unref(a);if(v)gst_object_unref(v);
  if(inner)gst_object_unref(inner);if(split)gst_object_unref(split);
  if(!ok){if(out)gst_object_unref(out);return NULL;}
  g_print("C545D_REFUSAL_WORKER_PLUGINS,selected=1,publication=0\n");
  return out;
}
/* The finite worker has one serialized admission owner. Keep numeric
 * evidence only and move formatted, flushed writes past graph teardown. */
enum { IDENTITY_CAP=2*330+256 };
typedef struct {
  guint64 generation,row,pts,duration;
  guint track,phase;
  gint id;
} DeferredIdentity;
static DeferredIdentity identities[IDENTITY_CAP];
static guint identity_count;
static gboolean identity_overflow;

static void store_identity(guint track,guint64 generation,guint64 row,
                           guint phase,gint id,guint64 pts,guint64 duration){
  if(identity_count==IDENTITY_CAP){identity_overflow=TRUE;return;}
  identities[identity_count++]=(DeferredIdentity){generation,row,pts,duration,track,phase,id};
}
static void write_identities(void){
  for(guint i=0;i<identity_count;i++){
    const DeferredIdentity *m=&identities[i];
    if(m->track==2)
      fprintf(stderr,"C545D_AUDIO_ID_ADMITTED,generation=%llu,row=%llu,phase=%u,id=%d,pts_ns=%llu,duration_ns=%llu\n",
        (unsigned long long)m->generation,(unsigned long long)m->row,m->phase,m->id,
        (unsigned long long)m->pts,(unsigned long long)m->duration);
    else
      fprintf(stderr,"C545D_VIDEO_ID_ADMITTED,generation=%llu,track=%u,row=%llu,phase=%u,id=%d,pts_ns=%llu\n",
        (unsigned long long)m->generation,m->track,(unsigned long long)m->row,m->phase,m->id,
        (unsigned long long)m->pts);
  }
  fprintf(stderr,"C545D_IDENTITY_WRITE,rows=%u,overflow=%u\n",identity_count,identity_overflow?1u:0u);
}
/* Hosted diagnostic comparator only. Keep the worker's fprintf/fflush
 * evidence in call order, without file I/O during the finite graph run.
 * Other libraries' logging and stdout are not intercepted. */
enum { WORKER_LOG_CAP=1024*1024 };
static char worker_log[WORKER_LOG_CAP];
static GMutex worker_log_lock;
static gboolean worker_log_active,worker_log_bad;
static gsize worker_log_used;
static guint worker_log_calls,worker_log_flushes;
static int worker_log_fprintf(FILE *file,const char *format,...){
  va_list args;va_start(args,format);
  if(file!=stderr){
    int n=vfprintf(file,format,args);va_end(args);return n;
  }
  g_mutex_lock(&worker_log_lock);
  if(!worker_log_active){
    g_mutex_unlock(&worker_log_lock);
    int n=vfprintf(file,format,args);va_end(args);return n;
  }
  worker_log_calls++;
  gsize remaining=sizeof worker_log-worker_log_used;
  int n=vsnprintf(worker_log+worker_log_used,remaining,format,args);
  va_end(args);
  if(n<0||(gsize)n>=remaining){worker_log_bad=TRUE;n=-1;}
  else worker_log_used+=(gsize)n;
  g_mutex_unlock(&worker_log_lock);return n;
}
static int worker_log_fflush(FILE *file){
  if(file==stderr){
    g_mutex_lock(&worker_log_lock);
    if(worker_log_active){
      worker_log_flushes++;
      g_mutex_unlock(&worker_log_lock);return 0;
    }
    g_mutex_unlock(&worker_log_lock);
  }
  return fflush(file);
}
static gboolean worker_log_finish(gboolean enabled){
  g_mutex_lock(&worker_log_lock);
  worker_log_active=FALSE;
  gsize bytes=worker_log_used;
  guint calls=worker_log_calls,flushes=worker_log_flushes;
  gboolean bad=worker_log_bad;
  g_mutex_unlock(&worker_log_lock);
  gboolean ok=!bad;
  if(enabled){
    ok=fwrite(worker_log,1,bytes,stderr)==bytes&&fflush(stderr)==0&&
      !ferror(stderr)&&ok&&calls>0&&flushes>0&&bytes>0;
  }
  g_print("C545D_WORKER_LOG_COMPARE,enabled=%u,calls=%u,flushes=%u,bytes=%llu,overflow=%u,write_ok=%u,publication=0\n",
    enabled?1u:0u,calls,flushes,(unsigned long long)bytes,bad?1u:0u,ok?1u:0u);
  return ok;
}
#define fprintf(...) worker_log_fprintf(__VA_ARGS__)
#define fflush(file) worker_log_fflush(file)
#define main c545d_existing_worker_main
#include "c545d_native_sr_latch_recovery_ci.c"
#undef main
#undef fflush
#undef fprintf

int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  const gchar *arm=g_getenv("C545D_MUX_ARM");
  inject_refusal=!g_strcmp0(arm,"refusal");
  private_mux=inject_refusal||!g_strcmp0(arm,"private");
  if(!private_mux&&g_strcmp0(arm,"stock")&&g_strcmp0(arm,"private-off"))return 2;
  const gchar *tags[]={NULL};
  setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
  gst_init(NULL,NULL);
  if(inject_refusal&&!g_strcmp0(g_getenv("C545D_MUX_BOUND_CALLS"),"true"))bound_register();
  g_mutex_init(&wire_lock);g_mutex_init(&pressure.events_lock);
  gchar *path=g_build_filename(argv[1],"segment-%010d.mp4",NULL);
  C545dSession session={0};c545d_session_init(&session);
  gboolean ready=gst_meta_register_custom("C545dAACPrerollMeta",tags,NULL,NULL,NULL)&&
    proof_selftest()&&au_proof_selftest()&&census(0)&&c545d_epoch_begin(&session.epoch,3);
  gboolean deferred=!g_strcmp0(g_getenv("C545D_DEFER_WORKER_LOGS"),"true");
  g_mutex_lock(&worker_log_lock);worker_log_active=deferred;g_mutex_unlock(&worker_log_lock);
  gboolean ordinary=ready&&run(path,FALSE,3,&session,TRUE,NULL,STOP_AFTER_SPLIT);
  gboolean log_ok=worker_log_finish(deferred);
  gboolean trace_written=pressure_finish(argv[1]);
  write_identities();
  /* Emit the same ordered per-track evidence after graph cleanup. Do not
   * hold the streaming lock across file-backed stdout writes. */
  guint64 count[2];gboolean evidence_bad;
  g_mutex_lock(&wire_lock);
  memcpy(count,wire_count,sizeof count);evidence_bad=wire_bad;
  g_mutex_unlock(&wire_lock);
  for(guint track=0;track<2;track++)
    for(guint64 i=0;i<count[track];i++)
      g_print("C545D_REFUSAL_WIRE,track=%u,row=%" G_GUINT64_FORMAT ",sha256=%s\n",
        track,i,wire_digest[track][i]);
  gboolean pass=ready&&!ordinary&&session.state==C545D_SESSION_FAILED&&
    session.epoch.phase==C545D_E_SEALED&&session.epoch.reason==C545D_E_MUX_REFUSAL&&
    session.epoch.output_eos&&session.epoch.eos_mask==C545D_EPOCH_ALL&&
    session.epoch.opened_fragments==2&&session.epoch.closed_fragments==2&&
    !c545d_epoch_recoverable(&session.epoch)&&!c545d_session_resume(&session,4)&&
    !evidence_bad&&count[0]>0&&count[1]>0&&census(3);
  g_print("C545D_REFUSAL_WORKER_RESULT,closure=%u,audio_aus=%" G_GUINT64_FORMAT
    ",video_aus=%" G_GUINT64_FORMAT ",normal_av_pass=0,publication=0\n",
    pass?1u:0u,count[0],count[1]);
  gboolean normal=ordinary&&session.epoch.output_eos&&
    session.epoch.eos_mask==C545D_EPOCH_ALL&&!evidence_bad&&count[0]&&count[1];
  g_print("C545D_MUX_ARM_RESULT,arm=%s,normal=%u,refusal_closure=%u,trace=%u,closed=%llu\n",
    arm,normal?1u:0u,pass?1u:0u,trace_written?1u:0u,
    (unsigned long long)session.epoch.closed_fragments);
  c545d_session_clear(&session);g_free(path);gst_deinit();g_mutex_clear(&wire_lock);
  g_mutex_clear(&pressure.events_lock);
  return log_ok&&trace_written&&!identity_overflow&&(inject_refusal?pass:normal)?0:1;
}
