/* Hosted-only live integration of the existing worker and private mux pair.
 * One explicit synthetic refusal, no camera, no production runtime changes.
 * Compare original encoded input against closed files independently.
 * This is NOT an oracle for every raw admitted sample. */
#define build_output stock_build_output
#include "c545d_native_graph_v2_ci.h"
#undef build_output

static guint64 wire_count[2];
static gboolean wire_bad;
static GMutex wire_lock;
static gboolean expected_plugin(GstElement *e,const gchar *name){
  GstPlugin *p=e?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(gst_element_get_factory(e))):NULL;
  const gchar *actual=p?gst_plugin_get_filename(p):NULL,*expected=g_getenv(name);
  gboolean ok=actual&&expected&&!g_ascii_strcasecmp(actual,expected);
  if(p)gst_object_unref(p);
  return ok;
}
static void wire_buffer(guint track,GstBuffer *b){
  GstMapInfo map;
  g_mutex_lock(&wire_lock);
  if(!b||wire_count[track]>=1500||!gst_buffer_map(b,&map,GST_MAP_READ)){
    wire_bad=TRUE;g_mutex_unlock(&wire_lock);return;
  }
  if(!map.size||map.size>16*1024*1024)wire_bad=TRUE;
  else{
    gchar *h=g_compute_checksum_for_data(G_CHECKSUM_SHA256,map.data,map.size);
    if(!h)wire_bad=TRUE;
    else{
      g_print("C545D_REFUSAL_WIRE,track=%u,row=%" G_GUINT64_FORMAT ",sha256=%s\n",
        track,wire_count[track]++,h);
      g_free(h);
    }
  }
  gst_buffer_unmap(b,&map);
  g_mutex_unlock(&wire_lock);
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
    g_object_set_data(G_OBJECT(split),"c545d-ci-rollover-enable",GINT_TO_POINTER(1));
    g_object_set_data(G_OBJECT(inner),"c545d-ci-preserve-discont",GINT_TO_POINTER(1));
    g_object_set_data(G_OBJECT(inner),"c545d-ci-inject-prefix-refusal",GINT_TO_POINTER(1));
    ok=gst_pad_add_probe(a,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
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
#define main c545d_existing_worker_main
#include "c545d_native_sr_latch_recovery_ci.c"
#undef main

int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  const gchar *tags[]={NULL};
  setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
  gst_init(NULL,NULL);g_mutex_init(&wire_lock);
  gchar *path=g_build_filename(argv[1],"segment-%010d.mp4",NULL);
  C545dSession session={0};c545d_session_init(&session);
  gboolean ready=gst_meta_register_custom("C545dAACPrerollMeta",tags,NULL,NULL,NULL)&&
    proof_selftest()&&au_proof_selftest()&&census(0)&&c545d_epoch_begin(&session.epoch,3);
  gboolean ordinary=ready&&run(path,FALSE,3,&session,TRUE,NULL,STOP_AFTER_SPLIT);
  gboolean pass=ready&&!ordinary&&session.state==C545D_SESSION_FAILED&&
    session.epoch.phase==C545D_E_SEALED&&session.epoch.reason==C545D_E_MUX_REFUSAL&&
    session.epoch.output_eos&&session.epoch.eos_mask==C545D_EPOCH_ALL&&
    session.epoch.opened_fragments==2&&session.epoch.closed_fragments==2&&
    !c545d_epoch_recoverable(&session.epoch)&&!c545d_session_resume(&session,4)&&
    !wire_bad&&wire_count[0]>0&&wire_count[1]>0&&census(3);
  g_print("C545D_REFUSAL_WORKER_RESULT,closure=%u,audio_aus=%" G_GUINT64_FORMAT
    ",video_aus=%" G_GUINT64_FORMAT ",normal_av_pass=0,publication=0\n",
    pass?1u:0u,wire_count[0],wire_count[1]);
  c545d_session_clear(&session);g_free(path);gst_deinit();g_mutex_clear(&wire_lock);
  return pass?0:1;
}
