/* CI-only guarded transaction on actual appsrc queues. */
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

static gboolean guarded(RtClock *clock,C545dLeadGuard *guard,guint k,
    const GstSegment *seg,GstBuffer *b,GstAppSrc *src,gboolean waiting,
    guint64 since,guint64 now,C545dRtAdmission expected,RtResult expected_reason){
  RtClock prior=*clock;C545dLeadGuard old=*guard;
  GstFlowReturn flow=GST_FLOW_ERROR;RtResult reason=RT_WAIT;
  guint64 pts=GST_BUFFER_PTS(b),dts=GST_BUFFER_DTS(b),dur=GST_BUFFER_DURATION(b);
  guint64 queued=gst_app_src_get_current_level_buffers(src),bytes=gst_app_src_get_current_level_bytes(src);
  NtpAudit ntp;
  C545dRtAdmission result=c545d_retime_admit_guarded(clock,k,1,seg,b,ORIGIN,src,1,128,&reason,&flow,
      guard,waiting,since,now);
  if(result!=expected||reason!=expected_reason||GST_BUFFER_PTS(b)!=pts||
      GST_BUFFER_DTS(b)!=dts||GST_BUFFER_DURATION(b)!=dur||
      audit_ntp(b,&ntp)!=RT_OK||ntp.count!=2)return FALSE;
  if(result==C545D_RT_PUSHED){
    if(flow!=GST_FLOW_OK||clock->last_run[k]!=pts-GST_SECOND-receiver_bias(k)||
       guard->committed_end[k]!=clock->last_run[k]-ORIGIN+dur)return FALSE;
    old.committed_end[k]=guard->committed_end[k];
  }else if(!same_clock(clock,&prior)||flow!=GST_FLOW_ERROR||
       gst_app_src_get_current_level_buffers(src)!=queued||
       gst_app_src_get_current_level_bytes(src)!=bytes)return FALSE;
  return !memcmp(old.committed_end,guard->committed_end,sizeof old.committed_end)&&
    old.valid_mask==guard->valid_mask&&old.lead_limit==guard->lead_limit&&old.wait_limit==guard->wait_limit;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=FALSE;
  guint stage=0,checks=0;RtClock clock={0};C545dLeadGuard guard={0};
  GstElement *p[3]={0},*src[3]={0},*sink[3]={0};
  GstPad *pad[3]={0};Audit audit[3]={0};GstBuffer *b=NULL,*held=NULL;
  GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);seg.start=GST_SECOND;
  guint64 refs[3],runs[3];GstFlowReturn flow=GST_FLOW_ERROR;RtResult reason=RT_WAIT;
  for(guint k=0;k<3;k++){refs[k]=REF0+offset(k);runs[k]=ORIGIN+offset(k)+receiver_bias(k);}
  if(!caps||rt_begin(&clock,1,refs,runs,TRUE)!=RT_OK)goto done;
  /* Real seed admissions; first buffer held inside each downstream probe. */
  stage=1;
  for(guint k=0;k<3;k++){
    audit[k].track=k;
    p[k]=gst_parse_launch("appsrc name=src is-live=true format=time block=false max-buffers=8 max-bytes=0 max-time=0 ! fakesink name=sink sync=false async=false",NULL);
    if(!p[k])goto done;
    src[k]=gst_bin_get_by_name(GST_BIN(p[k]),"src");sink[k]=gst_bin_get_by_name(GST_BIN(p[k]),"sink");
    if(!src[k]||!sink[k])goto done;
    pad[k]=gst_element_get_static_pad(sink[k],"sink");
    if(!pad[k]||!gst_pad_add_probe(pad[k],GST_PAD_PROBE_TYPE_BUFFER,observe,&audit[k],NULL)||
       gst_element_set_state(p[k],GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
    b=input(k,0,caps);if(!b)goto done;
    if(c545d_retime_admit(&clock,k,1,&seg,b,ORIGIN,GST_APP_SRC(src[k]),1,128,&reason,&flow)!=C545D_RT_PUSHED||
       flow!=GST_FLOW_OK||!wait_for(&audit[k],GST_APP_SRC(src[k]),FALSE))goto done;
    guard.committed_end[k]=clock.last_run[k]-ORIGIN+STEP;
    guard.valid_mask|=1u<<k;gst_clear_buffer(&b);
  }
  guard.lead_limit=20*GST_MSECOND;guard.wait_limit=200*GST_MSECOND;
  stage=2;
  b=input(0,1,caps);if(!b||!guarded(&clock,&guard,0,&seg,b,GST_APP_SRC(src[0]),FALSE,0,1,C545D_RT_PUSHED,RT_OK))goto done;
  checks++;gst_clear_buffer(&b);
  held=input(0,2,caps);if(!held)goto done;
  if(!guarded(&clock,&guard,0,&seg,held,GST_APP_SRC(src[0]),FALSE,0,1,C545D_RT_DEFER,RT_OK))goto done;
  checks++;
  if(!guarded(&clock,&guard,0,&seg,held,GST_APP_SRC(src[0]),TRUE,1,guard.wait_limit,C545D_RT_DEFER,RT_OK))goto done;
  checks++;
  /* Counterfactual expiration branch on copies, never commit or enqueue.
   * The actual recovery branch below has NOT expired its original deadline. */
  RtClock expired_clock=clock;C545dLeadGuard expired_guard=guard;
  if(!guarded(&expired_clock,&expired_guard,0,&seg,held,GST_APP_SRC(src[0]),TRUE,1,guard.wait_limit+1,C545D_RT_WAIT_EXPIRED,RT_OK))goto done;
  checks++;
  stage=3;
  for(guint k=1;k<3;k++){
    b=input(k,1,caps);if(!b||!guarded(&clock,&guard,k,&seg,b,GST_APP_SRC(src[k]),FALSE,0,1,C545D_RT_PUSHED,RT_OK))goto done;
    checks++;gst_clear_buffer(&b);
  }
  if(!guarded(&clock,&guard,0,&seg,held,GST_APP_SRC(src[0]),TRUE,1,guard.wait_limit,C545D_RT_FULL,RT_OK))goto done;
  checks++;
  stage=4;
  for(guint k=0;k<3;k++)g_atomic_int_set(&audit[k].release,1);
  for(guint k=0;k<3;k++)if(!wait_for(&audit[k],GST_APP_SRC(src[k]),TRUE))goto done;
  if(!guarded(&clock,&guard,0,&seg,held,GST_APP_SRC(src[0]),TRUE,1,guard.wait_limit,C545D_RT_PUSHED,RT_OK))goto done;
  checks++;
  /* Duplicate retry must reject without changing the clock or endpoints.
   * No queue snapshot assertion here until previous push has drained. */
  if(!wait_for(&audit[0],GST_APP_SRC(src[0]),TRUE)||
     !guarded(&clock,&guard,0,&seg,held,GST_APP_SRC(src[0]),FALSE,0,guard.wait_limit,C545D_RT_REJECT,RT_ORDER))goto done;
  checks++;gst_clear_buffer(&held);
  stage=5;
  if(guard.committed_end[0]!=60*GST_MSECOND||guard.committed_end[1]!=45*GST_MSECOND||
     guard.committed_end[2]!=50*GST_MSECOND)goto done;
  for(guint k=0;k<3;k++){
    if(gst_app_src_end_of_stream(GST_APP_SRC(src[k]))!=GST_FLOW_OK)goto done;
    GstBus *bus=gst_element_get_bus(p[k]);
    GstMessage *m=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean clean=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
    if(m)gst_message_unref(m);gst_object_unref(bus);
    if(!clean||g_atomic_int_get(&audit[k].seen)!=(k==0?3:2)||g_atomic_int_get(&audit[k].bad)||
       gst_app_src_get_current_level_buffers(GST_APP_SRC(src[k])))goto done;
  }
  ok=checks==9;
done:
  for(guint k=0;k<3;k++)g_atomic_int_set(&audit[k].release,1);
  for(guint k=0;k<3;k++){
    if(p[k])gst_element_set_state(p[k],GST_STATE_NULL);
    if(pad[k])gst_object_unref(pad[k]);
    if(src[k])gst_object_unref(src[k]);
    if(sink[k])gst_object_unref(sink[k]);
    if(p[k])gst_object_unref(p[k]);
  }
  gst_clear_buffer(&b);gst_clear_buffer(&held);if(caps)gst_caps_unref(caps);
  gst_deinit();
  fprintf(stderr,"C545D_GUARDED_ADMISSION,stage=%u,checks=%u,delivered=%d/%d/%d,pass=%u,publication=0\n",
    stage,checks,g_atomic_int_get(&audit[0].seen),g_atomic_int_get(&audit[1].seen),
    g_atomic_int_get(&audit[2].seen),ok?1:0);
  return ok?0:3;
}
