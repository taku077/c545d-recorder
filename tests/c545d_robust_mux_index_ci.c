/* Hosted CI only. Observe actual mp4mux sink arrivals and reserve capacity.
 * Compare direct muxing vs splitmuxsink; never manufacture EOS after error. */
#include <gst/gst.h>
#include <stdio.h>
#include <string.h>
typedef struct { gint video,audio,video_pads,audio_pads; } Counts;

static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  gint *count=data;
  (void)pad;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    g_atomic_int_inc(count);
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST)
    g_atomic_int_add(count,(gint)gst_buffer_list_length(GST_PAD_PROBE_INFO_BUFFER_LIST(info)));
  return GST_PAD_PROBE_OK;
}
static void attach(GstElement *mux,GstPad *pad,gpointer data){
  (void)mux;
  Counts *s=data;
  if(gst_pad_get_direction(pad)!=GST_PAD_SINK||
     g_object_get_data(G_OBJECT(pad),"c545d-index-probe"))return;
  const gchar *name=GST_PAD_NAME(pad);
  gint *count=NULL,*pads=NULL;
  if(g_str_has_prefix(name,"video_")){count=&s->video;pads=&s->video_pads;}
  if(g_str_has_prefix(name,"audio_")){count=&s->audio;pads=&s->audio_pads;}
  if(!count)return;
  if(gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,observe,count,NULL)){
    g_object_set_data(G_OBJECT(pad),"c545d-index-probe",GINT_TO_POINTER(1));
    g_atomic_int_inc(pads);
  }
}
static void sample(GstElement *mux,Counts *s,guint n){
  guint64 left=GST_CLOCK_TIME_NONE;
  g_object_get(mux,"reserved-duration-remaining",&left,NULL);
  printf("C545D_MUX_INDEX_POINT,index=%u,video_pads=%d,audio_pads=%d,video_buffers=%d,audio_buffers=%d,reserve_remaining_ns=%" G_GUINT64_FORMAT "\n",
    n,g_atomic_int_get(&s->video_pads),g_atomic_int_get(&s->audio_pads),
    g_atomic_int_get(&s->video),g_atomic_int_get(&s->audio),left);
  fflush(stdout);
}
/* The muxer property exposes provided_muxer, not the active child.
 * Pad requests during gst_parse_launch have already created the latter.
 * Identify the active mp4mux by factory and parent, never by property equality. */
static GstElement *find_active_mux(GstElement *sink){
  GstIterator *it=gst_bin_iterate_elements(GST_BIN(sink));
  GValue v=G_VALUE_INIT;
  GstElement *found=NULL;
  gboolean done=FALSE,valid=TRUE;
  guint count=0;
  while(!done){
    switch(gst_iterator_next(it,&v)){
      case GST_ITERATOR_OK:{
        GstElement *e=g_value_get_object(&v);
        GstElementFactory *f=gst_element_get_factory(e);
        if(f&&!g_strcmp0(GST_OBJECT_NAME(f),"mp4mux")){
          count++;
          if(!found)found=gst_object_ref(e);
        }
        g_value_reset(&v);break;
      }
      case GST_ITERATOR_DONE:done=TRUE;break;
      default:valid=FALSE;done=TRUE;break;
    }
  }
  if(G_VALUE_TYPE(&v))g_value_unset(&v);
  gst_iterator_free(it);
  if(!valid||count!=1){if(found)gst_object_unref(found);return NULL;}
  return found;
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
     argc!=3||(strcmp(argv[1],"direct")&&strcmp(argv[1],"split"))||
     (strcmp(argv[2],"8")&&strcmp(argv[2],"20")))return 2;
  gboolean direct=!strcmp(argv[1],"direct");
  gint fault_frames=!strcmp(argv[2],"8")?120:300;
  gst_init(NULL,NULL);
  GError *err=NULL;
  gchar *desc=g_strdup_printf(
    "%s "
    "videotestsrc is-live=true num-buffers=345 pattern=ball ! "
    "video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! "
    "identity name=fault error-after=%d ! queue max-size-buffers=12 max-size-bytes=0 max-size-time=0 leaky=downstream ! "
    "x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! "
    "video/x-h264,profile=high ! h264parse ! h264timestamper ! mux.%s "
    "audiotestsrc is-live=true num-buffers=1080 samplesperbuffer=1024 wave=sine ! "
    "audio/x-raw,rate=48000,channels=1 ! audioconvert ! avenc_aac bitrate=192000 ! aacparse ! queue ! mux.audio_0",
    direct?"mp4mux name=mux ! filesink location=record-00.mp4":
      "splitmuxsink name=mux location=record-%02d.mp4 async-finalize=false send-keyframe-requests=true max-size-time=3600000000000",
    fault_frames,direct?"video_0":"video");
  GstElement *pipeline=gst_parse_launch(desc,&err);
  g_free(desc);
  if(!pipeline||err){g_clear_error(&err);if(pipeline)gst_object_unref(pipeline);return 3;}
  GstElement *sink=gst_bin_get_by_name(GST_BIN(pipeline),"mux");
  GstElement *inject=gst_bin_get_by_name(GST_BIN(pipeline),"fault");
  GstElement *mux=sink?(direct?gst_object_ref(sink):find_active_mux(sink)):NULL;
  if(!sink||!inject||!mux)return 3;
  if(!direct&&!gst_object_has_as_parent(GST_OBJECT(mux),GST_OBJECT(sink)))return 3;
  g_object_set(mux,"reserved-max-duration",(guint64)3600*GST_SECOND,
      "reserved-moov-update-period",(guint64)GST_SECOND,NULL);
  if(!direct)g_object_set(sink,"use-robust-muxing",TRUE,NULL);
  guint64 update=0,reserved=0;
  g_object_get(mux,"reserved-moov-update-period",&update,"reserved-max-duration",&reserved,NULL);
  if(update!=GST_SECOND||reserved!=3600*GST_SECOND)return 3;
  printf("C545D_MUX_INDEX_ACTIVE,actual_child=1,update_ns=%" G_GUINT64_FORMAT ",reserve_ns=%" G_GUINT64_FORMAT "\n",update,reserved);
  Counts counts={0};
  g_signal_connect(mux,"pad-added",G_CALLBACK(attach),&counts);
  GstIterator *it=gst_element_iterate_sink_pads(mux);
  GValue v=G_VALUE_INIT;
  gboolean done=FALSE,valid=TRUE;
  while(!done){
    switch(gst_iterator_next(it,&v)){
      case GST_ITERATOR_OK:attach(mux,g_value_get_object(&v),&counts);g_value_reset(&v);break;
      case GST_ITERATOR_RESYNC:gst_iterator_resync(it);break;
      case GST_ITERATOR_DONE:done=TRUE;break;
      default:valid=FALSE;done=TRUE;break;
    }
  }
  if(G_VALUE_TYPE(&v))g_value_unset(&v);
  gst_iterator_free(it);
  GstBus *bus=gst_element_get_bus(pipeline);
  gint result=3;
  if(valid&&counts.video_pads==1&&counts.audio_pads==1&&gst_element_set_state(pipeline,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE){
    for(guint i=0;i<35;i++){
      GstMessage *msg=gst_bus_timed_pop_filtered(bus,GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
      sample(mux,&counts,i);
      if(msg){
        gboolean expected=GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR&&GST_MESSAGE_SRC(msg)==GST_OBJECT(inject);
        GstElement *actual=NULL;
        if(!direct)actual=find_active_mux(sink);
        gboolean same=direct||actual==mux;
        printf("C545D_MUX_INDEX_STOP,injected=%d,mux_identity=%d,video_buffers=%d,audio_buffers=%d\n",
          expected,same,g_atomic_int_get(&counts.video),g_atomic_int_get(&counts.audio));
        if(actual)gst_object_unref(actual);
        if(expected&&same&&g_atomic_int_get(&counts.video)>0&&g_atomic_int_get(&counts.audio)>0)result=0;
        gst_message_unref(msg);break;
      }
    }
  }
  gst_element_set_state(pipeline,GST_STATE_NULL);
  g_signal_handlers_disconnect_by_data(mux,&counts);
  gst_object_unref(bus);gst_object_unref(mux);gst_object_unref(inject);gst_object_unref(sink);gst_object_unref(pipeline);
  return result;
}
