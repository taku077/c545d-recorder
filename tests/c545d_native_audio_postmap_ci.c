/* CI-only: actual PCM -> common reference retime -> output resample -> AAC.
 * Test both native 8kHz and native 48kHz, keep source rate until retime.
 * No invented reference metadata after resample, no RTCP/camera proof. */
#include "c545d_native_retime_admission_ci.h"
#include <stdio.h>
#define STEP (20*GST_MSECOND)
#define REF0 (100*GST_SECOND)
#define RUN0 (2*GST_SECOND)
#define OFFSET (35*GST_MSECOND)
#define BIAS (34*GST_MSECOND)
#define ROWS 25u
typedef struct {guint count,bad;guint64 samples,first,end,max_gap;} Audit;
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Audit *a=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  GstCaps *caps=gst_pad_get_current_caps(pad);
  gint rate=0,channels=0;const gchar *fmt=NULL,*layout=NULL;
  if(caps&&gst_caps_get_size(caps)==1){
    const GstStructure *s=gst_caps_get_structure(caps,0);
    gst_structure_get_int(s,"rate",&rate);gst_structure_get_int(s,"channels",&channels);
    fmt=gst_structure_get_string(s,"format");layout=gst_structure_get_string(s,"layout");
    if(!gst_structure_has_name(s,"audio/x-raw"))a->bad++;
  }
  if(rate!=48000||channels!=1||g_strcmp0(fmt,"S16LE")||g_strcmp0(layout,"interleaved"))a->bad++;
  if(caps)gst_caps_unref(caps);
  if(!b){a->bad++;return GST_PAD_PROBE_OK;}
  guint64 pts=GST_BUFFER_PTS(b),dur=GST_BUFFER_DURATION(b),size=gst_buffer_get_size(b);
  if(!size||size%2||!GST_CLOCK_TIME_IS_VALID(pts)||!GST_CLOCK_TIME_IS_VALID(dur)||!dur||
     dur>=GST_CLOCK_TIME_NONE-pts||rt_distance(dur,gst_util_uint64_scale(size/2,GST_SECOND,48000))>1){
    a->bad++;return GST_PAD_PROBE_OK;
  }
  if(!a->count)a->first=pts;else a->max_gap=MAX(a->max_gap,rt_distance(pts,a->end));
  a->end=pts+dur;a->count++;a->samples+=size/2;
  return GST_PAD_PROBE_OK;
}
static GstBuffer *make(guint rate,guint i,GstCaps *ref){
  guint samples=rate/50;GstBuffer *b=gst_buffer_new_allocate(NULL,samples*2,NULL);GstMapInfo m;
  if(!b)return NULL;
  if(!gst_buffer_map(b,&m,GST_MAP_WRITE)){gst_buffer_unref(b);return NULL;}
  for(guint j=0;j<samples;j++){
    gint16 value=(gint16)(((i*samples+j)%40)*200-4000);
    GST_WRITE_UINT16_LE(m.data+2*j,(guint16)value);
  }
  gst_buffer_unmap(b,&m);
  GST_BUFFER_PTS(b)=RUN0+OFFSET+BIAS+i*STEP;GST_BUFFER_DTS(b)=GST_BUFFER_PTS(b);GST_BUFFER_DURATION(b)=STEP;
  if(!gst_buffer_add_reference_timestamp_meta(b,ref,REF0+OFFSET+i*STEP,STEP)){gst_buffer_unref(b);return NULL;}
  return b;
}
static gboolean run(guint rate){
  GError *err=NULL;GstElement *p=NULL,*src=NULL,*enc=NULL,*sink=NULL;GstPad *pad=NULL;
  GstBus *bus=NULL;GstMessage *msg=NULL;GstCaps *caps=NULL,*ref=NULL,*outcaps=NULL;GstBuffer *b=NULL;
  Audit audit={0};RtClock clock={0};GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
  guint64 refs[3]={REF0,REF0,REF0+OFFSET},runs[3]={RUN0,RUN0,RUN0+OFFSET+BIAS};
  guint stage=1,sent=0;gboolean ok=FALSE;
  if(rt_begin(&clock,1,refs,runs,TRUE)!=RT_OK)goto done;
  p=gst_parse_launch("appsrc name=src is-live=true format=time block=false max-buffers=8 max-bytes=0 max-time=0 ! "
    "audioresample name=res ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! "
    "audioconvert ! avenc_aac name=enc bitrate=192000 aac-coder=twoloop ! aacparse ! fakesink name=sink sync=false async=false",&err);
  if(!p||err)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"src");enc=gst_bin_get_by_name(GST_BIN(p),"enc");sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  if(!src||!enc||!sink)goto done;
  /* Probe resampler output BEFORE audioconvert can change encoder format. */
  GstElement *res=gst_bin_get_by_name(GST_BIN(p),"res");
  if(!res)goto done;
  pad=gst_element_get_static_pad(res,"src");gst_object_unref(res);
  caps=gst_caps_new_simple("audio/x-raw","format",G_TYPE_STRING,"S16LE","layout",G_TYPE_STRING,"interleaved",
    "rate",G_TYPE_INT,(gint)rate,"channels",G_TYPE_INT,1,NULL);
  ref=gst_caps_new_empty_simple("timestamp/x-ntp");bus=gst_element_get_bus(p);
  if(!pad||!caps||!ref||!bus)goto done;
  gst_app_src_set_caps(GST_APP_SRC(src),caps);
  gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,observe,&audit,NULL);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  stage=2;
  for(guint i=0;i<ROWS;i++){
    b=make(rate,i,ref);if(!b)goto done;
    C545dRtAdmission a=C545D_RT_FULL;RtResult why;GstFlowReturn flow;
    gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
    while(a==C545D_RT_FULL&&g_get_monotonic_time()<end){
      a=c545d_retime_admit(&clock,2,1,&seg,b,RUN0,GST_APP_SRC(src),8,16384,&why,&flow);
      if(a==C545D_RT_FULL)g_usleep(1000);
    }
    if(a!=C545D_RT_PUSHED||GST_BUFFER_PTS(b)!=RUN0+OFFSET+BIAS+i*STEP)goto done;
    gst_clear_buffer(&b);sent++;
  }
  stage=3;if(gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  msg=gst_bus_timed_pop_filtered(bus,10*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  stage=4;
  GstPad *sp=gst_element_get_static_pad(sink,"sink");
  if(sp){outcaps=gst_pad_get_current_caps(sp);gst_object_unref(sp);}
  gint out_rate=0,out_channels=0,version=0,bitrate=0;
  if(!outcaps||gst_caps_get_size(outcaps)!=1)goto done;
  const GstStructure *s=gst_caps_get_structure(outcaps,0);
  gst_structure_get_int(s,"rate",&out_rate);gst_structure_get_int(s,"channels",&out_channels);
  gst_structure_get_int(s,"mpegversion",&version);g_object_get(enc,"bitrate",&bitrate,NULL);
  ok=gst_structure_has_name(s,"audio/mpeg")&&out_rate==48000&&out_channels==1&&version==4&&bitrate==192000&&
    sent==ROWS&&!audit.bad&&audit.count&&audit.first==OFFSET&&audit.max_gap<=1&&
    rt_distance(audit.samples,24000)<=8&&rt_distance(audit.end,OFFSET+ROWS*STEP)<=GST_MSECOND;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  printf("C545D_AUDIO_POSTMAP_ARM,rate=%u,stage=%u,sent=%u,raw_buffers=%u,samples=%llu,first=%llu,end=%llu,gap=%llu,bad=%u,pass=%u\n",
    rate,stage,sent,audit.count,(unsigned long long)audit.samples,(unsigned long long)audit.first,
    (unsigned long long)audit.end,(unsigned long long)audit.max_gap,audit.bad,ok?1:0);
  gst_clear_buffer(&b);if(caps)gst_caps_unref(caps);if(ref)gst_caps_unref(ref);if(outcaps)gst_caps_unref(outcaps);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(pad)gst_object_unref(pad);
  if(src)gst_object_unref(src);if(enc)gst_object_unref(enc);if(sink)gst_object_unref(sink);if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean a=run(8000),b=run(48000);gst_deinit();if(!a||!b)return 3;
  puts("C545D_AUDIO_POSTMAP_PASS,arms=2,rows=50,rate=48000,mono=1,aac=1,eos=2,real_camera=0,production_integrated=0");
  return 0;
}
