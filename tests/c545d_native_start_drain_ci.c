/* Three concurrent real streaming branches. One stalls while the other
 * two drain startup, then all resume active retime and finish EOS. */
#include "c545d_native_terminal_track_eos_ci.h"
#include "c545d_native_retime_admission_ci.h"
#include <stdio.h>
#include <gst/app/gstappsink.h>
#include "c545d_retained_audio_fifo_ci.h"
#define STEP (20*GST_MSECOND)
#define REF0 (100*GST_SECOND)
#define RUN0 (2*GST_SECOND)
typedef struct { guint k;gboolean stall;gint seen,bad,entered,release,eos_seen; } Audit;
static guint64 offset(guint k){return k*5*GST_MSECOND;}
static guint64 bias(guint k){return k*17*GST_MSECOND;}
static GstPadProbeReturn probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Audit *a=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM){
    GstEvent *event=GST_PAD_PROBE_INFO_EVENT(info);
    if(event&&GST_EVENT_TYPE(event)==GST_EVENT_EOS)g_atomic_int_inc(&a->eos_seen);
    return GST_PAD_PROBE_OK;
  }
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  gint seq=g_atomic_int_add(&a->seen,1);guint64 pts=offset(a->k)+(guint64)seq*STEP;
  NtpAudit n;(void)pad;
  if(!b||GST_BUFFER_PTS(b)!=pts||GST_BUFFER_DTS(b)!=pts||GST_BUFFER_DURATION(b)!=STEP||
     gst_buffer_get_size(b)!=128||audit_ntp(b,&n)!=RT_OK||n.count!=1)g_atomic_int_set(&a->bad,1);
  if(a->stall&&seq==0){
    gint64 end=g_get_monotonic_time()+10*G_TIME_SPAN_SECOND;
    g_atomic_int_set(&a->entered,1);
    while(!g_atomic_int_get(&a->release)&&g_get_monotonic_time()<end)g_usleep(1000);
    if(!g_atomic_int_get(&a->release))g_atomic_int_set(&a->bad,1);
  }
  return GST_PAD_PROBE_OK;
}
static GstBuffer *make(guint k,guint i,GstCaps *caps){
  GstBuffer *b=gst_buffer_new_allocate(NULL,128,NULL);
  if(!b)return NULL;
  GST_BUFFER_PTS(b)=RUN0+offset(k)+bias(k)+(guint64)i*STEP;
  GST_BUFFER_DTS(b)=GST_BUFFER_PTS(b);GST_BUFFER_DURATION(b)=STEP;
  if(!gst_buffer_add_reference_timestamp_meta(b,caps,REF0+offset(k)+(guint64)i*STEP,GST_CLOCK_TIME_NONE)){
    gst_buffer_unref(b);return NULL;
  }
  return b;
}
static gboolean run(gboolean reject,gboolean early_eos){
  GError *err=NULL;GstElement *p=NULL,*elem[3]={0},*sink[3]={0};GstAppSrc *src[3]={0};
  GstPad *pad[3]={0};GstBus *bus=NULL;GstMessage *msg=NULL;GstCaps *caps=NULL;GstBuffer *b=NULL;
  Audit a[3]={{0}};StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain d={0};
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
  const guint64 limits[3]={2,2,2},bytes[3]={256,256,256};
  gboolean ok=FALSE;guint stage=1,stalled=reject?2:0;
  guint expected[3]={7,7,7};
  GstSample *pending[3]={0};gboolean eos[3]={0};
  guint64 now=gst_util_get_timestamp();start_init(&gate,1,now);
  caps=gst_caps_new_empty_simple("timestamp/x-ntp");if(!caps)goto done;
  for(guint i=0;i<6;i++)for(guint k=0;k<3;k++){
    b=make(k,i,caps);if(!b||start_add(&gate,k,1,now,&seg,b)!=RT_OK)goto done;
    gst_clear_buffer(&b);
  }
  if(start_activate(&gate,now,TRUE,TRUE,&clock,&batch)!=RT_OK||batch.inferred||
     !c545d_drain_init(&d,&batch)||d.origin!=RUN0||d.bytes!=2304)goto done;
  stage=2;
  p=gst_parse_launch(
    "appsrc name=s0 is-live=true format=time block=false max-buffers=2 max-bytes=0 max-time=0 ! fakesink name=f0 sync=false async=false "
    "appsrc name=s1 is-live=true format=time block=false max-buffers=2 max-bytes=0 max-time=0 ! fakesink name=f1 sync=false async=false "
    "appsrc name=s2 is-live=true format=time block=false max-buffers=2 max-bytes=0 max-time=0 ! fakesink name=f2 sync=false async=false",&err);
  if(!p||err)goto done;
  for(guint k=0;k<3;k++){
    gchar sn[8],fn[8];g_snprintf(sn,sizeof sn,"s%u",k);g_snprintf(fn,sizeof fn,"f%u",k);
    elem[k]=gst_bin_get_by_name(GST_BIN(p),sn);sink[k]=gst_bin_get_by_name(GST_BIN(p),fn);
    if(!elem[k]||!sink[k])goto done;
    src[k]=GST_APP_SRC(elem[k]);pad[k]=gst_element_get_static_pad(sink[k],"sink");if(!pad[k])goto done;
    a[k].k=k;a[k].stall=k==stalled;gst_pad_add_probe(pad[k],GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,probe,&a[k],NULL);
  }
  bus=gst_element_get_bus(p);
  if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  stage=3;
  if(c545d_drain_step(&d,&batch,src,limits,bytes)!=C545D_DRAIN_WAIT)goto done;
  gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while(!g_atomic_int_get(&a[stalled].entered)&&g_get_monotonic_time()<end)g_usleep(1000);
  if(!g_atomic_int_get(&a[stalled].entered))goto done;
  end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while((d.cursor[(stalled+1)%3]<6||d.cursor[(stalled+2)%3]<6)&&g_get_monotonic_time()<end){
    if(c545d_drain_step(&d,&batch,src,limits,bytes)!=C545D_DRAIN_WAIT)goto done;
    g_usleep(1000);
  }
  if(d.cursor[stalled]!=3||d.cursor[(stalled+1)%3]!=6||d.cursor[(stalled+2)%3]!=6||d.bytes!=384||
     gst_app_src_get_current_level_buffers(src[stalled])!=2||
     !batch.buf[stalled][3]||GST_BUFFER_PTS(batch.buf[stalled][3])!=RUN0+offset(stalled)+3*STEP)goto done;
  if(reject){
    /* Left active row accepted while audio startup is still blocked.
     * Right active row carries two competing references; actual retime
     * admission must reject without advancing its clock or queue. */
    b=make(0,6,caps);if(!b)goto done;
    end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
    C545dRtAdmission ar=C545D_RT_FULL;RtResult why;GstFlowReturn flow;
    while(ar==C545D_RT_FULL&&g_get_monotonic_time()<end){
      ar=c545d_retime_admit(&clock,0,1,&seg,b,d.origin,src[0],limits[0],bytes[0],&why,&flow);g_usleep(1000);
    }
    if(ar!=C545D_RT_PUSHED)goto done;
    gst_clear_buffer(&b);
    b=make(1,6,caps);
    if(!b||!gst_buffer_add_reference_timestamp_meta(b,caps,REF0+offset(1)+6*STEP+1399113u,GST_CLOCK_TIME_NONE))goto done;
    guint64 last_ref=clock.last_ref[1],last_run=clock.last_run[1];guint seen=clock.seen;
    ar=c545d_retime_admit(&clock,1,1,&seg,b,d.origin,src[1],limits[1],bytes[1],&why,&flow);
    if(ar!=C545D_RT_REJECT||why!=RT_DOMAIN||clock.last_ref[1]!=last_ref||clock.last_run[1]!=last_run||clock.seen!=seen||
       d.bytes!=384||d.cursor[2]!=3)goto done;
    gst_clear_buffer(&b);
    expected[1]=expected[2]=6;
    if(c545d_drain_finish_eos(&d,&batch,src,pending,eos)!=C545D_DRAIN_WAIT||eos[0]||eos[1]||eos[2])goto done;
    /* A pending unqualified sample must never be treated as drained. */
    pending[1]=gst_sample_new(NULL,NULL,NULL,NULL);if(!pending[1])goto done;
    C545dDrainResult blocked=c545d_drain_finish_eos(&d,&batch,src,pending,eos);
    gst_sample_unref(pending[1]);pending[1]=NULL;
    if(blocked!=C545D_DRAIN_ERROR||eos[0]||eos[1]||eos[2])goto done;
    /* Simulate the worker's admission freeze: only the approved startup
     * batch can be drained below; no further active row is supplied. */
  }
  if(early_eos){
    if(!reject||stalled!=2||d.bytes!=384)goto done;
    pending[1]=gst_sample_new(NULL,NULL,NULL,NULL);if(!pending[1])goto done;
    C545dDrainResult blocked=c545d_terminal_track_eos(&d,&batch,src,pending,eos);
    gst_sample_unref(pending[1]);pending[1]=NULL;
    if(blocked!=C545D_DRAIN_ERROR||eos[0]||eos[1]||eos[2])goto done;
    if(c545d_terminal_track_eos(&d,&batch,src,pending,eos)!=C545D_DRAIN_WAIT||
       !eos[0]||!eos[1]||eos[2]||d.bytes!=384)goto done;
    if(c545d_terminal_track_eos(&d,&batch,src,pending,eos)!=C545D_DRAIN_WAIT)goto done;
    end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
    while((!g_atomic_int_get(&a[0].eos_seen)||!g_atomic_int_get(&a[1].eos_seen))&&g_get_monotonic_time()<end)g_usleep(1000);
    if(g_atomic_int_get(&a[0].eos_seen)!=1||g_atomic_int_get(&a[1].eos_seen)!=1||
       g_atomic_int_get(&a[2].eos_seen)||g_atomic_int_get(&a[2].release)||
       d.cursor[2]!=3||gst_app_src_get_current_level_buffers(src[2])!=2)goto done;
  }
  stage=4;g_atomic_int_set(&a[stalled].release,1);
  end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  C545dDrainResult dr=C545D_DRAIN_WAIT;
  while(dr==C545D_DRAIN_WAIT&&g_get_monotonic_time()<end){
    dr=c545d_drain_step(&d,&batch,src,limits,bytes);g_usleep(1000);
  }
  if(dr!=C545D_DRAIN_DONE||d.bytes)goto done;
  stage=5;
  if(reject){
    if(c545d_drain_finish_eos(&d,&batch,src,pending,eos)!=C545D_DRAIN_DONE||!eos[0]||!eos[1]||!eos[2])goto done;
    if(c545d_drain_finish_eos(&d,&batch,src,pending,eos)!=C545D_DRAIN_DONE)goto done;
    for(guint k=0;k<3;k++)if(d.cursor[k]!=6)goto done;
  }else for(guint k=0;k<3;k++){
    b=make(k,6,caps);if(!b)goto done;
    end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
    C545dRtAdmission ar=C545D_RT_FULL;RtResult why;GstFlowReturn flow;
    while(ar==C545D_RT_FULL&&g_get_monotonic_time()<end){
      ar=c545d_retime_admit(&clock,k,1,&seg,b,d.origin,src[k],limits[k],bytes[k],&why,&flow);g_usleep(1000);
    }
    if(ar!=C545D_RT_PUSHED||gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK)goto done;
    gst_clear_buffer(&b);
  }
  stage=6;
  msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  for(guint k=0;k<3;k++)if(g_atomic_int_get(&a[k].seen)!=(gint)expected[k]||g_atomic_int_get(&a[k].bad)||
    gst_app_src_get_current_level_buffers(src[k])||gst_app_src_get_current_level_bytes(src[k]))goto done;
  if(early_eos)for(guint k=0;k<3;k++)if(g_atomic_int_get(&a[k].eos_seen)!=1)goto done;
  ok=TRUE;
done:
  g_atomic_int_set(&a[stalled].release,1);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  gst_clear_buffer(&b);start_batch_clear(&batch);start_clear(&gate);
  if(caps)gst_caps_unref(caps);if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);
  for(guint k=0;k<3;k++){if(pad[k])gst_object_unref(pad[k]);if(elem[k])gst_object_unref(elem[k]);if(sink[k])gst_object_unref(sink[k]);}
  if(p)gst_object_unref(p);if(err)g_error_free(err);
  if(!ok)printf("C545D_NATIVE_START_DRAIN_FAIL,stage=%u,cursor0=%u,cursor1=%u,cursor2=%u,seen0=%d,seen1=%d,seen2=%d\n",stage,d.cursor[0],d.cursor[1],d.cursor[2],g_atomic_int_get(&a[0].seen),g_atomic_int_get(&a[1].seen),g_atomic_int_get(&a[2].seen));
  return ok;
}
/* Real appsink and appsrc, deterministic queue pressure. The staged
 * arrival count represents five queued rows plus six nominal arrivals,
 * not a wall-time guarantee or a simulated successful handoff. */
typedef struct {gint seen,bad,entered,release;} FifoAudit;
static GstPadProbeReturn fifo_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;FifoAudit *a=data;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstMapInfo map;NtpAudit n;
  guint i=(guint)g_atomic_int_add(&a->seen,1);
  if(!b||GST_BUFFER_PTS(b)!=(guint64)i*40*GST_MSECOND||
     GST_BUFFER_DURATION(b)!=40*GST_MSECOND||audit_ntp(b,&n)!=RT_OK||n.count!=1||
     !gst_buffer_map(b,&map,GST_MAP_READ))g_atomic_int_set(&a->bad,1);
  else{
    if(map.size!=640)g_atomic_int_set(&a->bad,1);
    for(gsize j=0;j<map.size;j++)if(map.data[j]!=(guint8)(i+1))g_atomic_int_set(&a->bad,1);
    gst_buffer_unmap(b,&map);
  }
  if(!i){
    g_atomic_int_set(&a->entered,1);
    gint64 end=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
    while(!g_atomic_int_get(&a->release)&&g_get_monotonic_time()<end)g_usleep(1000);
    if(!g_atomic_int_get(&a->release))g_atomic_int_set(&a->bad,1);
  }
  return GST_PAD_PROBE_OK;
}
static gboolean fifo_feed(GstAppSrc *src,GstCaps *ntp,guint i){
  GstBuffer *b=gst_buffer_new_allocate(NULL,640,NULL);if(!b)return FALSE;
  GST_BUFFER_PTS(b)=RUN0+(guint64)i*40*GST_MSECOND;
  GST_BUFFER_DURATION(b)=40*GST_MSECOND;
  if(gst_buffer_memset(b,0,(guint8)i,640)!=640||
     !gst_buffer_add_reference_timestamp_meta(b,ntp,REF0+(guint64)i*40*GST_MSECOND,GST_CLOCK_TIME_NONE)){
    gst_buffer_unref(b);return FALSE;
  }
  return gst_app_src_push_buffer(src,b)==GST_FLOW_OK;
}
static gboolean fifo_level(GstAppSink *sink,guint64 want){
  gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while(gst_app_sink_get_current_level_buffers(sink)!=want&&g_get_monotonic_time()<end)g_usleep(1000);
  return gst_app_sink_get_current_level_buffers(sink)==want;
}
static gboolean fifo_fixture(void){
  GError *err=NULL;GstElement *in=NULL,*out=NULL,*input=NULL,*sink=NULL,*output=NULL,*f=NULL;
  GstPad *pad=NULL;GstBus *bus=NULL;GstMessage *msg=NULL;GstCaps *ntp=NULL;
  GstSample *sample=NULL;RetainedAudioFifo q={0};FifoAudit a={0};RtClock clock={0};
  gboolean ok=FALSE;guint stage=1;
  in=gst_parse_launch("appsrc name=i is-live=true format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! appsink name=s sync=false async=false max-buffers=8 drop=false",&err);
  if(!in||err)goto done;
  out=gst_parse_launch("appsrc name=o is-live=true format=time block=false max-buffers=2 max-bytes=1280 max-time=0 caps=audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! fakesink name=f sync=false async=false",&err);
  if(!out||err)goto done;
  input=gst_bin_get_by_name(GST_BIN(in),"i");sink=gst_bin_get_by_name(GST_BIN(in),"s");
  output=gst_bin_get_by_name(GST_BIN(out),"o");f=gst_bin_get_by_name(GST_BIN(out),"f");
  ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  if(!input||!sink||!output||!f||!ntp)goto done;
  GstAppSrc *src=GST_APP_SRC(output);GstAppSink *rx=GST_APP_SINK(sink);
  pad=gst_element_get_static_pad(f,"sink");bus=gst_element_get_bus(out);
  if(!pad||!bus||!gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,fifo_probe,&a,NULL)||
     gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  /* Warmup only: first appsrc buffer may carry DISCONT. It is not one
   * of the twelve test samples and is never counted as retained. */
  if(!fifo_feed(GST_APP_SRC(input),ntp,0))goto done;
  sample=gst_app_sink_try_pull_sample(rx,3*GST_SECOND);if(!sample)goto done;
  gst_sample_unref(sample);sample=NULL;
  for(guint i=1;i<=6;i++)if(!fifo_feed(GST_APP_SRC(input),ntp,i))goto done;
  if(!fifo_level(rx,6))goto done;
  sample=gst_app_sink_try_pull_sample(rx,0);GstSample *original=sample;
  if(!sample||!retained_audio_append(&q,&sample)||sample||!fifo_level(rx,5))goto done;
  for(guint i=0;i<5;i++){
    sample=gst_app_sink_try_pull_sample(rx,0);
    if(!sample||!retained_audio_append(&q,&sample)||sample)goto done;
  }
  for(guint i=7;i<=12;i++)if(!fifo_feed(GST_APP_SRC(input),ntp,i))goto done;
  if(!fifo_level(rx,6))goto done;
  for(guint i=0;i<2;i++){
    sample=gst_app_sink_try_pull_sample(rx,0);
    if(!sample||!retained_audio_append(&q,&sample)||sample)goto done;
  }
  if(q.n!=8||q.bytes!=5120||retained_audio_head(&q)!=original||!fifo_level(rx,4))goto done;
  /* Full queue refuses ownership, without dropping or substituting the
   * caller's ninth sample. It will follow the first eight in order. */
  sample=gst_app_sink_try_pull_sample(rx,0);GstSample *ninth=sample;
  if(!sample||retained_audio_append(&q,&sample)||sample!=ninth||q.received!=8)goto done;
  stage=2;
  guint64 refs[3]={REF0+40*GST_MSECOND,REF0+40*GST_MSECOND,REF0+40*GST_MSECOND};
  guint64 runs[3]={RUN0+40*GST_MSECOND,RUN0+40*GST_MSECOND,RUN0+40*GST_MSECOND};
  if(rt_begin(&clock,2,refs,runs,TRUE)!=RT_OK||gst_element_set_state(out,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  RtResult why;GstFlowReturn flow;RtClock prior=clock;
  GstSample *head=retained_audio_head(&q);
  C545dRtAdmission ar=c545d_retime_admit(&clock,2,1,gst_sample_get_segment(head),gst_sample_get_buffer(head),runs[0],src,2,1280,&why,&flow);
  if(ar!=C545D_RT_REJECT||memcmp(&prior,&clock,sizeof clock)||
     retained_audio_retire(&q,head,ar)||retained_audio_head(&q)!=original||q.retired)goto done;
  for(guint i=0;i<3;i++){
    head=retained_audio_head(&q);
    ar=c545d_retime_admit(&clock,2,2,gst_sample_get_segment(head),gst_sample_get_buffer(head),runs[0],src,2,1280,&why,&flow);
    if(ar!=C545D_RT_PUSHED||!retained_audio_retire(&q,head,ar))goto done;
    if(!i){
      gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
      while(!g_atomic_int_get(&a.entered)&&g_get_monotonic_time()<end)g_usleep(1000);
      if(!g_atomic_int_get(&a.entered))goto done;
    }
  }
  prior=clock;head=retained_audio_head(&q);
  ar=c545d_retime_admit(&clock,2,2,gst_sample_get_segment(head),gst_sample_get_buffer(head),runs[0],src,2,1280,&why,&flow);
  if(ar!=C545D_RT_FULL||memcmp(&prior,&clock,sizeof clock)||retained_audio_retire(&q,head,ar)||
     retained_audio_head(&q)!=head||q.retired!=3||q.n!=5||q.bytes!=3200)goto done;
  if(!retained_audio_append(&q,&sample)||sample||q.n!=6)goto done;
  for(guint i=0;i<2;i++){
    sample=gst_app_sink_try_pull_sample(rx,0);
    if(!sample||!retained_audio_append(&q,&sample)||sample)goto done;
  }
  if(q.n!=8||!fifo_level(rx,1))goto done;
  stage=3;g_atomic_int_set(&a.release,1);
  gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while(q.retired<12&&g_get_monotonic_time()<end){
    if(q.n<RETAIN_AUDIO_SLOTS&&q.received<12){
      sample=gst_app_sink_try_pull_sample(rx,0);
      if(sample&&(!retained_audio_append(&q,&sample)||sample))goto done;
    }
    head=retained_audio_head(&q);if(!head){g_usleep(1000);continue;}
    ar=c545d_retime_admit(&clock,2,2,gst_sample_get_segment(head),gst_sample_get_buffer(head),runs[0],src,2,1280,&why,&flow);
    if(ar==C545D_RT_FULL){g_usleep(1000);continue;}
    if(ar!=C545D_RT_PUSHED||!retained_audio_retire(&q,head,ar))goto done;
  }
  if(q.received!=12||q.retired!=12||q.n||q.bytes||q.discarded||!fifo_level(rx,0)||
     gst_app_src_end_of_stream(src)!=GST_FLOW_OK)goto done;
  msg=gst_bus_timed_pop_filtered(bus,3*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS||g_atomic_int_get(&a.seen)!=12||g_atomic_int_get(&a.bad))goto done;
  /* No slot survives a successful drain. Explicit cleanup is distinct
   * from admission; a second cleanup must be idempotent. */
  retained_audio_clear(&q);retained_audio_clear(&q);
  if(q.discarded||q.received!=q.retired)goto done;
  ok=TRUE;
done:
  g_atomic_int_set(&a.release,1);
  if(in)gst_element_set_state(in,GST_STATE_NULL);if(out)gst_element_set_state(out,GST_STATE_NULL);
  if(sample)gst_sample_unref(sample);retained_audio_clear(&q);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(pad)gst_object_unref(pad);
  if(input)gst_object_unref(input);if(sink)gst_object_unref(sink);if(output)gst_object_unref(output);if(f)gst_object_unref(f);
  if(ntp)gst_caps_unref(ntp);if(in)gst_object_unref(in);if(out)gst_object_unref(out);if(err)g_error_free(err);
  if(!ok)printf("C545D_RETAINED_AUDIO_FIFO_FAIL,stage=%u,received=%u,retired=%u,discarded=%u,seen=%d\n",stage,q.received,q.retired,q.discarded,g_atomic_int_get(&a.seen));
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean normal=run(FALSE,FALSE),reject=run(TRUE,FALSE),early=run(TRUE,TRUE),fifo=fifo_fixture();gst_deinit();if(!normal||!reject||!early||!fifo)return 3;
  puts("C545D_NATIVE_START_DRAIN_PASS,tracks=3,startup=18,active=3,stalled=1,other_tracks_drained=2,eos=1,real_camera=0,production_integrated=0");
  puts("C545D_NATIVE_DOMAIN_DRAIN_FIXTURE_PASS,stalled_audio=1,remaining_rows=3,remaining_bytes=384,active_accepted=1,active_rejected=1,delivered=7/6/6,clock_unchanged=1,eos_wait=1,pending_rejected=1,eos_idempotent=1,eos=1,publication=0");
  puts("C545D_TERMINAL_TRACK_EOS_FIXTURE_PASS,peer_eos_before_release=2,audio_remaining=3,delivered=7/6/6,pending_rejected=1,eos_once=3,publication=0");
  puts("C545D_RETAINED_AUDIO_FIFO_PASS,rows=12,backlog=5,subsequent=6,slots=8,bytes=5120,full_kept=1,reject_kept=1,exact_payload=12,eos=1,actual_rtsp=0,actual_mp4=0,publication=0");
  return 0;
}
