/* CI-only compressed AU hold/replay, no RTSP or timestamp repair.
 * Two independently encoded synthetic tracks. Same decoder remains alive
 * across a mid-GOP pause; compare visible decoded planes and PTS with
 * uninterrupted feed of identical AUs. No production memory guarantee. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <string.h>
#define N 120u
#define PREFIX 45u
#define LIMIT (32u*1024u*1024u)
typedef struct {GstBuffer *b[N];GstCaps *caps;guint n;guint64 charge;} Input;
typedef struct {GMutex lock;GCond cond;guint n;gboolean bad;guint64 pts[N];gchar digest[N][65];} Output;
static void input_clear(Input *x){
  for(guint i=0;i<x->n;i++)gst_buffer_unref(x->b[i]);
  if(x->caps)gst_caps_unref(x->caps);
}
static gboolean capture(Input *x,guint track){
  gchar *desc=g_strdup_printf("videotestsrc num-buffers=120 pattern=%s ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! x264enc tune=zerolatency speed-preset=medium bitrate=4000 key-int-max=150 bframes=0 option-string=scenecut=0 ! h264parse config-interval=-1 ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=s sync=false max-buffers=8 drop=false",track?"ball":"smpte");
  GError *err=NULL;GstElement *p=gst_parse_launch(desc,&err);g_free(desc);
  gboolean ok=FALSE;GstElement *sink=NULL;
  if(err||!p){g_printerr("CAPTURE_PARSE track=%u error=%s\n",track,err?err->message:"null pipeline");goto done;}
  sink=gst_bin_get_by_name(GST_BIN(p),"s");
  if(!sink||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE){g_printerr("CAPTURE_STATE track=%u\n",track);goto done;}
  for(guint i=0;i<N;i++){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),10*GST_SECOND);
    if(!sample){g_printerr("CAPTURE_PULL track=%u index=%u eos=%u\n",track,i,gst_app_sink_is_eos(GST_APP_SINK(sink))?1u:0u);goto done;}
    GstBuffer *b=gst_sample_get_buffer(sample);GstCaps *caps=gst_sample_get_caps(sample);
    if(!b||!caps||!GST_BUFFER_PTS_IS_VALID(b)||!GST_BUFFER_DURATION_IS_VALID(b)||
       (x->caps&&!gst_caps_is_equal(x->caps,caps))){
      gchar *old_caps=x->caps?gst_caps_to_string(x->caps):g_strdup("none");
      gchar *new_caps=caps?gst_caps_to_string(caps):g_strdup("none");
      g_printerr("CAPTURE_SAMPLE track=%u index=%u buffer=%u pts_valid=%u duration_valid=%u old_caps=%s new_caps=%s\n",track,i,b?1u:0u,b&&GST_BUFFER_PTS_IS_VALID(b)?1u:0u,b&&GST_BUFFER_DURATION_IS_VALID(b)?1u:0u,old_caps,new_caps);
      g_free(old_caps);g_free(new_caps);gst_sample_unref(sample);goto done;
    }
    if(!x->caps)x->caps=gst_caps_ref(caps);
    x->b[x->n++]=gst_buffer_ref(b);
    if(i>=PREFIX)for(guint j=0;j<gst_buffer_n_memory(b);j++){
      gsize max=0;gst_memory_get_sizes(gst_buffer_peek_memory(b,j),NULL,&max);
      x->charge+=max;
    }
    gst_sample_unref(sample);
  }
  /* The pause begins on a dependent AU, not on an independently decodable IDR. */
  ok=GST_BUFFER_FLAG_IS_SET(x->b[PREFIX],GST_BUFFER_FLAG_DELTA_UNIT);
  guint keyframes=0;
  for(guint i=0;i<x->n;i++)if(!GST_BUFFER_FLAG_IS_SET(x->b[i],GST_BUFFER_FLAG_DELTA_UNIT))keyframes++;
  g_print("C545D_COMPRESSED_CAPTURE,track=%u,rows=%u,keyframes=%u,prefix_delta=%u,charge=%" G_GUINT64_FORMAT "\n",track,x->n,keyframes,ok?1u:0u,x->charge);
done:
  if(!ok&&p){
    GstBus *bus=gst_element_get_bus(p);GstMessage *m=NULL;
    if(bus){
      while((m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR))){
        GError *error=NULL;gchar *debug=NULL;gst_message_parse_error(m,&error,&debug);
        g_printerr("CAPTURE_BUS track=%u error=%s debug=%s\n",track,error?error->message:"none",debug?debug:"none");
        if(error)g_error_free(error);
        g_free(debug);gst_message_unref(m);
      }
      gst_object_unref(bus);
    }
  }
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(sink)gst_object_unref(sink);
  if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  return ok;
}
static GstFlowReturn receive(GstAppSink *sink,gpointer data){
  Output *o=data;GstSample *s=gst_app_sink_pull_sample(sink);
  if(!s)return GST_FLOW_ERROR;
  GstBuffer *b=gst_sample_get_buffer(s);GstVideoInfo vi;GstVideoFrame f={0};
  gboolean ok=b&&gst_video_info_from_caps(&vi,gst_sample_get_caps(s))&&
    GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&
    GST_VIDEO_INFO_WIDTH(&vi)==1280&&GST_VIDEO_INFO_HEIGHT(&vi)==720&&
    GST_BUFFER_PTS_IS_VALID(b)&&gst_video_frame_map(&f,&vi,b,GST_MAP_READ);
  g_mutex_lock(&o->lock);
  if(ok){
    if(o->n>=N)ok=FALSE;
    else{
      GChecksum *hash=g_checksum_new(G_CHECKSUM_SHA256);
      for(guint k=0;k<3;k++){
        guint width=k?640:1280,height=k?360:720;
        const guint8 *pixels=GST_VIDEO_FRAME_COMP_DATA(&f,k);
        gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&f,k);
        if(stride<(gint)width){ok=FALSE;break;}
        for(guint y=0;y<height;y++)g_checksum_update(hash,pixels+(gsize)y*stride,width);
      }
      if(ok){o->pts[o->n]=GST_BUFFER_PTS(b);
        g_strlcpy(o->digest[o->n],g_checksum_get_string(hash),65);o->n++;}
      g_checksum_free(hash);
    }
    gst_video_frame_unmap(&f);
  }
  if(!ok)o->bad=TRUE;
  g_cond_broadcast(&o->cond);g_mutex_unlock(&o->lock);
  gst_sample_unref(s);return ok?GST_FLOW_OK:GST_FLOW_ERROR;
}
static gboolean decode(Input *x,Output *o,gboolean pause){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("appsrc name=a format=time is-live=false block=true max-bytes=8388608 ! h264parse ! avdec_h264 max-threads=2 ! video/x-raw,format=I420 ! appsink name=s sync=false emit-signals=true",&err);
  GstElement *src=NULL,*sink=NULL;GstBus *bus=NULL;GstMessage *msg=NULL;
  gboolean ok=FALSE;
  if(err||!p)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"a");sink=gst_bin_get_by_name(GST_BIN(p),"s");
  if(!src||!sink)goto done;
  gst_app_src_set_caps(GST_APP_SRC(src),x->caps);
  g_signal_connect(sink,"new-sample",G_CALLBACK(receive),o);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=0;i<N;i++){
    if(pause&&i==PREFIX){
      gint64 deadline=g_get_monotonic_time()+10*G_TIME_SPAN_SECOND;
      g_mutex_lock(&o->lock);
      while(!o->bad&&o->n<PREFIX-8&&g_cond_wait_until(&o->cond,&o->lock,deadline)){}
      gboolean ready=!o->bad&&o->n>=PREFIX-8;
      g_mutex_unlock(&o->lock);
      if(!ready)goto done;
      /* No flush, reset, EOS or dropping dependent frames at this boundary. */
      g_usleep(200000);
    }
    if(gst_app_src_push_buffer(GST_APP_SRC(src),gst_buffer_ref(x->b[i]))!=GST_FLOW_OK)goto done;
  }
  if(gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  bus=gst_element_get_bus(p);
  msg=gst_bus_timed_pop_filtered(bus,30*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  ok=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS&&!o->bad&&o->n==N;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(msg)gst_message_unref(msg);
  if(bus)gst_object_unref(bus);
  if(src)gst_object_unref(src);
  if(sink)gst_object_unref(sink);
  if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  return ok;
}
int main(int argc,char **argv){
  gst_init(&argc,&argv);
  Input inputs[2]={0};
  Output *a=g_new0(Output,1),*b=g_new0(Output,1);
  g_mutex_init(&a->lock);g_cond_init(&a->cond);g_mutex_init(&b->lock);g_cond_init(&b->cond);
  gboolean ok=FALSE;guint64 charge=0;
  for(guint k=0;k<2;k++){
    if(!capture(&inputs[k],k)){g_printerr("CAPTURE_FAIL track=%u\n",k);goto done;}
    charge+=inputs[k].charge;
  }
  if(charge>LIMIT){g_printerr("HOLD_CAP\n");goto done;}
  for(guint k=0;k<2;k++){
    a->n=b->n=0;a->bad=b->bad=FALSE;
    if(!decode(&inputs[k],a,FALSE)||!decode(&inputs[k],b,TRUE)){
      g_printerr("DECODE_FAIL track=%u baseline=%u hold=%u\n",k,a->n,b->n);goto done;
    }
    for(guint i=0;i<N;i++)if(a->pts[i]!=b->pts[i]||strcmp(a->digest[i],b->digest[i])){
      g_printerr("CONTENT_MISMATCH track=%u row=%u\n",k,i);goto done;
    }
    g_print("C545D_COMPRESSED_HOLD_TRACK,track=%u,frames=%u,hash_match=%u,pts_match=%u,held_au=%u,charge=%" G_GUINT64_FORMAT ",mid_gop=1\n",k,N,N,N,N-PREFIX,inputs[k].charge);
  }
  g_print("C545D_COMPRESSED_HOLD_PASS,tracks=2,held_au=150,charge=%" G_GUINT64_FORMAT ",limit=%u,pause_ms=200,live_rtsp=0,av_sync_proof=0\n",charge,LIMIT);
  ok=TRUE;
done:
  for(guint k=0;k<2;k++)input_clear(&inputs[k]);
  g_cond_clear(&a->cond);g_mutex_clear(&a->lock);g_cond_clear(&b->cond);g_mutex_clear(&b->lock);g_free(a);g_free(b);
  gst_deinit();return ok?0:1;
}
