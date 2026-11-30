/* Hosted loopback RTSP only: bounded, serialized bridge from decoded
 * appsinks to appsrc. No production changes, no physical-clock claims.
 * This first bridge deliberately fails closed on startup/retiming rejects. */
#include <string.h>
#include "c545d_reference_startup_ci.h"
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>
#define OUT_LIMIT 8u
typedef struct {guint count,invalid;guint64 last;} Census;
static void sink_handoff(GstElement *e,GstBuffer *b,GstPad *pad,gpointer user){
  (void)e;(void)pad;Census *s=user;
  guint64 pts=GST_BUFFER_PTS(b);
  if(!GST_CLOCK_TIME_IS_VALID(pts)||(s->count&&pts<=s->last))s->invalid++;
  s->last=pts;s->count++;
}
static gboolean push(GstAppSrc *src,GstBuffer *b,const GstSegment *seg){
  guint64 t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  if(!GST_CLOCK_TIME_IS_VALID(t)||gst_app_src_get_current_level_buffers(src)>=OUT_LIMIT){gst_buffer_unref(b);return FALSE;}
  b=gst_buffer_make_writable(b);
  GST_BUFFER_PTS(b)=t;
  if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=t;
  return gst_app_src_push_buffer(src,b)==GST_FLOW_OK;
}
static gboolean run(void){
  gboolean ok=FALSE,active=FALSE;GError *err=NULL;
  GstElement *in=NULL,*out=NULL,*sink[3]={NULL},*src[3]={NULL},*dst[3]={NULL};
  GstBus *ib=NULL,*ob=NULL;GstMessage *msg=NULL;
  GstSample *sample=NULL;GstBuffer *mapped=NULL;
  GstSegment segments[3];gboolean have_seg[3]={FALSE,FALSE,FALSE};
  StartGate gate={0};StartBatch batch={0};RtClock clock={0};Census census[3]={{0}};
  guint received[3]={0},sent[3]={0},valid[3]={0},first_ref[3]={0},peak[3]={0};
  guint inferred=0,reason=0,failed_track=3,failed_stage=0;
  guint64 peak_bytes=0;
  in=gst_parse_launch(
    "rtspsrc name=w location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! avdec_h264 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720 ! appsink name=v0 sync=false async=false max-buffers=8 drop=false "
    "w. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay2 ! alawdec ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! appsink name=a sync=false async=false max-buffers=8 drop=false "
    "rtspsrc name=t location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! avdec_h264 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720 ! appsink name=v1 sync=false async=false max-buffers=8 drop=false "
    "t. ! application/x-rtp,media=audio,encoding-name=PCMA ! fakesink sync=false async=false",&err);
  if(!in||err){failed_stage=1;goto done;}
  out=gst_parse_launch(
    "appsrc name=o0 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! fakesink name=d0 signal-handoffs=true sync=false async=false "
    "appsrc name=o1 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! fakesink name=d1 signal-handoffs=true sync=false async=false "
    "appsrc name=o2 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! fakesink name=d2 signal-handoffs=true sync=false async=false",&err);
  if(!out||err){failed_stage=2;goto done;}
  const gchar *names[]={"v0","v1","a"},*onames[]={"o0","o1","o2"},*dnames[]={"d0","d1","d2"};
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);
    src[k]=gst_bin_get_by_name(GST_BIN(out),onames[k]);
    dst[k]=gst_bin_get_by_name(GST_BIN(out),dnames[k]);
    if(!sink[k]||!src[k]||!dst[k]){failed_stage=3;goto done;}
    g_signal_connect(dst[k],"handoff",G_CALLBACK(sink_handoff),&census[k]);
  }
  ib=gst_element_get_bus(in);ob=gst_element_get_bus(out);
  if(!ib||!ob||gst_element_set_state(out,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE||
     gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE){failed_stage=4;goto done;}
  guint64 wall=gst_util_get_timestamp(),start=GST_CLOCK_TIME_NONE;
  while(gst_util_get_timestamp()-wall<40*GST_SECOND){
    gboolean progress=FALSE,all_eos=TRUE;
    msg=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR);
    if(msg){failed_stage=5;goto done;}
    msg=gst_bus_pop_filtered(ob,GST_MESSAGE_ERROR);
    if(msg){failed_stage=6;goto done;}
    for(guint k=0;k<3;k++){
      if(!gst_app_sink_is_eos(GST_APP_SINK(sink[k])))all_eos=FALSE;
      sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
      if(!sample)continue;
      progress=TRUE;failed_track=k;received[k]++;
      GstBuffer *b=gst_sample_get_buffer(sample);
      const GstSegment *seg=gst_sample_get_segment(sample);
      if(!b||!seg){failed_stage=7;goto done;}
      guint64 ref;RtResult rc=start_ref(b,&ref);
      if(rc!=RT_OK){failed_stage=8;reason=rc;goto done;}
      if(GST_CLOCK_TIME_IS_VALID(ref)){valid[k]++;if(!first_ref[k])first_ref[k]=received[k];}
      if(!GST_CLOCK_TIME_IS_VALID(start)){start=gst_util_get_timestamp();start_init(&gate,1,start);}
      if(!active){
        rc=start_add(&gate,k,1,gst_util_get_timestamp(),seg,b);
        if(rc!=RT_OK){failed_stage=9;reason=rc;goto done;}
        segments[k]=*seg;have_seg[k]=TRUE;
        peak[k]=MAX(peak[k],gate.n[k]);peak_bytes=MAX(peak_bytes,gate.bytes);
      }else{
        if(!have_seg[k]||seg->start!=segments[k].start||seg->stop!=segments[k].stop||seg->base!=segments[k].base||
           seg->offset!=segments[k].offset||seg->time!=segments[k].time||seg->rate!=segments[k].rate||
           seg->applied_rate!=segments[k].applied_rate){failed_stage=10;goto done;}
        rc=rt_buffer(&clock,k,1,seg,b,&mapped);
        if(rc!=RT_OK){failed_stage=11;reason=rc;goto done;}
        GstBuffer *take=mapped;mapped=NULL;
        if(!push(GST_APP_SRC(src[k]),take,seg)){failed_stage=12;goto done;}sent[k]++;
      }
      gst_sample_unref(sample);sample=NULL;
    }
    if(!active&&GST_CLOCK_TIME_IS_VALID(start)){
      /* Only the known shared synthetic server is trusted. Continuity
       * remains provisional and must pass existing startup guards. */
      RtResult rc=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);
      if(rc==RT_OK){
        inferred=batch.inferred;
        for(guint k=0;k<3;k++)for(guint j=0;j<batch.n[k];j++){
          guint64 until=gst_util_get_timestamp()+GST_SECOND;
          while(gst_app_src_get_current_level_buffers(GST_APP_SRC(src[k]))>=OUT_LIMIT&&gst_util_get_timestamp()<until)g_usleep(1000);
          GstBuffer *take=batch.buf[k][j];batch.buf[k][j]=NULL;
          if(!push(GST_APP_SRC(src[k]),take,&segments[k])){failed_stage=13;failed_track=k;goto done;}sent[k]++;
        }
        start_batch_clear(&batch);active=TRUE;
        printf("C545D_RTSP_BRIDGE_ACTIVE,inferred=%u,wait_ns=%llu,held_bytes=%llu\n",inferred,(unsigned long long)(gst_util_get_timestamp()-start),(unsigned long long)peak_bytes);
      }else if(rc!=RT_WAIT){failed_stage=14;reason=rc;goto done;}
    }
    if(all_eos&&!progress)break;
    if(!progress)g_usleep(1000);
  }
  if(!active){failed_stage=15;goto done;}
  for(guint k=0;k<3;k++){
    if(!gst_app_sink_is_eos(GST_APP_SINK(sink[k]))||gst_app_src_end_of_stream(GST_APP_SRC(src[k]))!=GST_FLOW_OK){failed_stage=16;failed_track=k;goto done;}
  }
  msg=gst_bus_timed_pop_filtered(ob,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS){failed_stage=17;goto done;}
  for(guint k=0;k<3;k++)if(received[k]!=(k==2?550:330)||sent[k]!=received[k]||census[k].count!=sent[k]||census[k].invalid){failed_stage=18;failed_track=k;goto done;}
  ok=TRUE;
done:
  if(sample)gst_sample_unref(sample);gst_clear_buffer(&mapped);start_batch_clear(&batch);start_clear(&gate);
  if(in)gst_element_set_state(in,GST_STATE_NULL);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  for(guint k=0;k<3;k++){
    printf("C545D_RTSP_BRIDGE_TRACK,track=%u,received=%u,valid=%u,first_ref=%u,sent=%u,output=%u,invalid=%u,peak_held=%u\n",k,received[k],valid[k],first_ref[k],sent[k],census[k].count,census[k].invalid,peak[k]);
    if(sink[k])gst_object_unref(sink[k]);if(src[k])gst_object_unref(src[k]);if(dst[k])gst_object_unref(dst[k]);
  }
  printf("C545D_RTSP_BRIDGE_RESULT,complete=%d,active=%d,stage=%u,reason=%u,track=%u,peak_held_bytes=%llu,production_qualification_implied=0\n",ok,active,failed_stage,reason,failed_track,(unsigned long long)peak_bytes);
  if(msg)gst_message_unref(msg);if(ib)gst_object_unref(ib);if(ob)gst_object_unref(ob);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);if(err)g_error_free(err);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);return run()?0:3;
}
