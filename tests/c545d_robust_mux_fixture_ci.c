/* Private hosted Windows fixture only: compare synchronous splitmuxsink
 * under normal EOS and an explicitly identified synthetic upstream error. */
#include <gst/gst.h>
#include <stdio.h>
#include <string.h>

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
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||argc!=4)return 2;
  if((strcmp(argv[1],"0")&&strcmp(argv[1],"1"))||
     (strcmp(argv[2],"0")&&strcmp(argv[2],"1"))||
     (strcmp(argv[3],"0")&&strcmp(argv[3],"1")))return 2;
  gboolean robust=argv[1][0]=='1',fault=argv[2][0]=='1',split=argv[3][0]=='1';
  if(fault&&split)return 2;
  gst_init(NULL,NULL);
  GError *err=NULL;
  gchar *desc=g_strdup_printf(
    "splitmuxsink name=mux location=record-%%02d.mp4 async-finalize=false send-keyframe-requests=true "
    "max-size-time=%" G_GUINT64_FORMAT " "
    "videotestsrc is-live=true num-buffers=150 pattern=ball ! "
    "video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! "
    "identity name=fault error-after=%d ! queue max-size-buffers=12 max-size-bytes=0 max-size-time=0 leaky=downstream ! "
    "x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! "
    "video/x-h264,profile=high ! h264parse ! h264timestamper ! mux.video "
    "audiotestsrc is-live=true num-buffers=469 samplesperbuffer=1024 wave=sine ! "
    "audio/x-raw,rate=48000,channels=1 ! audioconvert ! avenc_aac bitrate=192000 ! aacparse ! queue ! mux.audio_0",
    (guint64)(split?4:3600)*GST_SECOND,fault?120:-1);
  GstElement *pipeline=gst_parse_launch(desc,&err);
  g_free(desc);
  if(!pipeline||err){g_clear_error(&err);if(pipeline)gst_object_unref(pipeline);puts("C545D_ROBUST_SETUP_FAIL");return 3;}
  GstElement *sink=gst_bin_get_by_name(GST_BIN(pipeline),"mux");
  GstElement *inject=gst_bin_get_by_name(GST_BIN(pipeline),"fault");
  GstElement *mux=sink?find_active_mux(sink):NULL;
  if(!sink||!inject||!mux||!gst_object_has_as_parent(GST_OBJECT(mux),GST_OBJECT(sink)))return 3;
  if(robust){
    g_object_set(mux,"reserved-max-duration",(guint64)(split?4:3600)*GST_SECOND,
      "reserved-moov-update-period",(guint64)GST_SECOND,NULL);
    g_object_set(sink,"use-robust-muxing",TRUE,NULL);
  }
  gboolean enabled=FALSE;guint64 update=0,reserve=0;
  g_object_get(sink,"use-robust-muxing",&enabled,NULL);
  g_object_get(mux,"reserved-moov-update-period",&update,"reserved-max-duration",&reserve,NULL);
  if(enabled!=robust||(robust&&(update!=GST_SECOND||reserve!=(guint64)(split?4:3600)*GST_SECOND))||
      (!robust&&GST_CLOCK_TIME_IS_VALID(update)&&update!=0))return 3;
  printf("C545D_ROBUST_ACTIVE,robust=%d,split=%d,actual_child=1,update_ns=%" G_GUINT64_FORMAT ",reserve_ns=%" G_GUINT64_FORMAT "\n",robust,split,update,reserve);
  GstBus *bus=gst_element_get_bus(pipeline);
  gint result=3;
  if(gst_element_set_state(pipeline,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE){
    GstMessage *msg=gst_bus_timed_pop_filtered(bus,40*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg){
      gboolean eos=GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS;
      gboolean injected=GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR&&GST_MESSAGE_SRC(msg)==GST_OBJECT(inject);
      guint64 remaining=GST_CLOCK_TIME_NONE;
      g_object_get(mux,"reserved-duration-remaining",&remaining,NULL);
      printf("C545D_ROBUST_RUN,robust=%d,fault=%d,split=%d,eos=%d,injected=%d,reserve_remaining_ns=%" G_GUINT64_FORMAT "\n",
        robust,fault,split,eos,injected,remaining);
      GstElement *actual=find_active_mux(sink);
      guint64 final_update=0;
      if(actual)g_object_get(actual,"reserved-moov-update-period",&final_update,NULL);
      gboolean same=actual==mux;
      printf("C545D_ROBUST_FINAL_ACTIVE,same=%d,update_ns=%" G_GUINT64_FORMAT "\n",same,final_update);
      if(same&&(!robust||final_update==GST_SECOND)&&((fault&&injected)||(!fault&&eos)))result=0;
      if(actual)gst_object_unref(actual);
      gst_message_unref(msg);
    }
  }
  /* Match error shutdown, never send a synthetic EOS to rescue the error arm. */
  gst_element_set_state(pipeline,GST_STATE_NULL);
  gst_object_unref(bus);gst_object_unref(mux);gst_object_unref(inject);gst_object_unref(sink);gst_object_unref(pipeline);
  return result;
}
