/* Disposable Windows CI only: use real queues, a shared synthetic sender
 * reference clock, nonzero source segment, three independent track offsets.
 * Not actual RTSP metadata propagation or production startup qualification. */
#include "c545d_native_retime_admission_ci.h"
#include <stdio.h>
#define STEP (20*GST_MSECOND)
#define ORIGIN (2*GST_SECOND)
#define REF0 (100*GST_SECOND)
typedef struct { gint entered,release,seen,bad; guint track; } Audit;
static guint64 offset(guint k){return k*5*GST_MSECOND;}
static guint64 receiver_bias(guint k){return k*17*GST_MSECOND;}
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Audit *a=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  gint seq=g_atomic_int_add(&a->seen,1);
  guint64 pts=offset(a->track)+(guint64)seq*STEP;
  gint64 end=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
  NtpAudit ntp;
  (void)pad;
  if(!b||GST_BUFFER_PTS(b)!=pts||GST_BUFFER_DTS(b)!=pts||
     GST_BUFFER_DURATION(b)!=STEP||gst_buffer_get_size(b)!=128||
     audit_ntp(b,&ntp)!=RT_OK||ntp.count!=1)g_atomic_int_set(&a->bad,1);
  if(seq==0){
    g_atomic_int_set(&a->entered,1);
    while(!g_atomic_int_get(&a->release)&&g_get_monotonic_time()<end)g_usleep(1000);
    if(!g_atomic_int_get(&a->release))g_atomic_int_set(&a->bad,1);
  }
  return GST_PAD_PROBE_OK;
}
static GstBuffer *input(guint k,guint seq,GstCaps *caps){
  GstBuffer *b=gst_buffer_new_allocate(NULL,128,NULL);
  if(!b)return NULL;
  GST_BUFFER_PTS(b)=3*GST_SECOND+offset(k)+receiver_bias(k)+(guint64)seq*STEP;
  GST_BUFFER_DTS(b)=GST_BUFFER_PTS(b);GST_BUFFER_DURATION(b)=STEP;
  guint64 ref=REF0+offset(k)+(guint64)seq*STEP;
  if(!gst_buffer_add_reference_timestamp_meta(b,caps,ref,GST_CLOCK_TIME_NONE)||
     !gst_buffer_add_reference_timestamp_meta(b,caps,ref,GST_CLOCK_TIME_NONE)){
    gst_buffer_unref(b);return NULL;
  }
  return b;
}
static gboolean wait_for(Audit *a,GstAppSrc *s,gboolean empty){
  gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<end){
    if(empty?gst_app_src_get_current_level_buffers(s)==0:g_atomic_int_get(&a->entered)!=0)return TRUE;
    g_usleep(1000);
  }
  return FALSE;
}
static gboolean same_clock(const RtClock *a,const RtClock *b){
  if(a->ref_anchor!=b->ref_anchor||a->run_anchor!=b->run_anchor||a->generation!=b->generation||
     a->seen!=b->seen||a->ready!=b->ready)return FALSE;
  for(guint k=0;k<RT_TRACKS;k++)if(a->last_ref[k]!=b->last_ref[k]||a->last_run[k]!=b->last_run[k])return FALSE;
  return TRUE;
}
static gboolean attempt(RtClock *clock,guint k,guint64 gen,const GstSegment *seg,GstBuffer *b,
    GstAppSrc *s,guint64 origin,C545dRtAdmission expected,RtResult expected_reason){
  RtClock prior=*clock;RtResult reason=RT_WAIT;GstFlowReturn flow=GST_FLOW_ERROR;
  guint64 pts=GST_BUFFER_PTS(b),dts=GST_BUFFER_DTS(b);
  NtpAudit ntp;
  C545dRtAdmission result=c545d_retime_admit(clock,k,gen,seg,b,origin,s,3,384,&reason,&flow);
  return result==expected&&reason==expected_reason&&GST_BUFFER_PTS(b)==pts&&GST_BUFFER_DTS(b)==dts&&
    audit_ntp(b,&ntp)==RT_OK&&ntp.count==2&&
    (result==C545D_RT_PUSHED?(flow==GST_FLOW_OK&&clock->last_run[k]==pts-GST_SECOND-receiver_bias(k)):same_clock(clock,&prior));
}
static gboolean run(RtClock *clock,guint k){
  Audit a={0};a.track=k;
  GError *err=NULL;GstElement *p=NULL,*src=NULL,*sink=NULL;GstPad *pad=NULL;GstBus *bus=NULL;
  GstMessage *msg=NULL;GstCaps *caps=NULL;GstBuffer *b=NULL;gboolean ok=FALSE;
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);seg.start=GST_SECOND;
  p=gst_parse_launch("appsrc name=src is-live=true format=time block=false max-buffers=8 max-bytes=0 max-time=0 ! fakesink name=sink sync=false async=false",&err);
  if(err||!p)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"src");sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  if(!src||!sink)goto done;
  pad=gst_element_get_static_pad(sink,"sink");bus=gst_element_get_bus(p);
  caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  if(!pad||!bus||!caps)goto done;
  gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,observe,&a,NULL);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=0;i<4;i++){
    b=input(k,i,caps);if(!b)goto done;
    if(!attempt(clock,k,1,&seg,b,GST_APP_SRC(src),ORIGIN,C545D_RT_PUSHED,RT_OK))goto done;
    gst_clear_buffer(&b);
    if(i==0&&!wait_for(&a,GST_APP_SRC(src),FALSE))goto done;
  }
  if(gst_app_src_get_current_level_buffers(GST_APP_SRC(src))!=3||
     gst_app_src_get_current_level_bytes(GST_APP_SRC(src))!=384)goto done;
  b=input(k,4,caps);if(!b)goto done;
  if(!attempt(clock,k,2,&seg,b,GST_APP_SRC(src),ORIGIN,C545D_RT_REJECT,RT_DISCONT)||
     !attempt(clock,k,1,&seg,b,GST_APP_SRC(src),ORIGIN+GST_SECOND,C545D_RT_REJECT,RT_RANGE)||
     !attempt(clock,k,1,&seg,b,GST_APP_SRC(src),ORIGIN,C545D_RT_FULL,RT_OK)||
     !attempt(clock,k,1,&seg,b,GST_APP_SRC(src),ORIGIN,C545D_RT_FULL,RT_OK))goto done;
  g_atomic_int_set(&a.release,1);
  if(!wait_for(&a,GST_APP_SRC(src),TRUE)||
     !attempt(clock,k,1,&seg,b,GST_APP_SRC(src),ORIGIN,C545D_RT_PUSHED,RT_OK)||
     !attempt(clock,k,1,&seg,b,GST_APP_SRC(src),ORIGIN,C545D_RT_REJECT,RT_ORDER))goto done;
  if(gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  ok=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS&&g_atomic_int_get(&a.seen)==5&&!g_atomic_int_get(&a.bad);
done:
  g_atomic_int_set(&a.release,1);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  gst_clear_buffer(&b);if(caps)gst_caps_unref(caps);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(pad)gst_object_unref(pad);
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  if(!ok)printf("C545D_NATIVE_RETIME_TRACK_FAIL,track=%u,seen=%d,bad=%d\n",k,g_atomic_int_get(&a.seen),g_atomic_int_get(&a.bad));
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);
  RtClock clock={0};guint64 refs[3],runs[3];
  for(guint k=0;k<3;k++){refs[k]=REF0+offset(k);runs[k]=ORIGIN+offset(k)+receiver_bias(k);}
  gboolean ok=rt_begin(&clock,1,refs,runs,FALSE)==RT_DOMAIN&&!clock.ready&&
    rt_begin(&clock,1,refs,runs,TRUE)==RT_OK;
  for(guint k=0;k<3&&ok;k++)ok=run(&clock,k);
  ok=ok&&clock.seen==7&&clock.last_run[1]-clock.last_run[0]==offset(1)&&
    clock.last_run[2]-clock.last_run[0]==offset(2);
  gst_deinit();
  if(!ok)return 3;
  puts("C545D_NATIVE_RETIME_ADMISSION_PASS,tracks=3,delivered=15,full_retries=6,clock_rollback=6,negative=10,eos=3,real_camera=0,production_integrated=0");
  return 0;
}
