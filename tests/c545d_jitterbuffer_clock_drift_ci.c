/* Hosted-only differential RTP clock experiment. Timestamp acceleration, not elapsed wall-clock or real RTSP qualification. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <stdio.h>
#include <string.h>
#define N 1800
#define B 30
typedef struct { GstClockTime pts[N]; gint64 offset[N]; guint seen[N]; gboolean failed; guint arm; } Capture;
static const gint modes[]={0,0,0,1,1,1,1,1};
static const gint ppm[]={0,5000,-5000,0,5000,-5000,100,-100};
#define ARMS 8
static GstClockTime nominal(guint i){return gst_util_uint64_scale(i,GST_SECOND,15);}
static GstClockTime arrival(guint arm,guint i){(void)arm;return 100*GST_MSECOND+nominal(i);}
static guint32 stamp(guint arm,guint i){return 90000u+(guint32)(((gint64)i*6000*(1000000+ppm[arm]))/1000000);}
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Capture *c=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r)){c->failed=TRUE;return GST_PAD_PROBE_OK;}
  guint seq=gst_rtp_buffer_get_seq(&r),i=seq>=1000?seq-1000:N;
  if(i>=N||c->seen[i]||gst_rtp_buffer_get_timestamp(&r)!=stamp(c->arm,i)||!GST_BUFFER_PTS_IS_VALID(b))c->failed=TRUE;
  else{
    GstElement *e=gst_pad_get_parent_element(pad);
    if(!e)c->failed=TRUE;
    else{g_object_get(e,"ts-offset",&c->offset[i],NULL);gst_object_unref(e);}
    c->pts[i]=GST_BUFFER_PTS(b);c->seen[i]++;
  }
  gst_rtp_buffer_unmap(&r);return GST_PAD_PROBE_OK;
}
static GstBuffer *packet(guint arm,guint i){
  GstBuffer *b=gst_rtp_buffer_new_allocate(8,0,0);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_WRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gst_rtp_buffer_set_payload_type(&r,96);gst_rtp_buffer_set_ssrc(&r,1234);
  gst_rtp_buffer_set_seq(&r,(guint16)(1000+i));gst_rtp_buffer_set_timestamp(&r,stamp(arm,i));
  gst_rtp_buffer_set_marker(&r,TRUE);memset(gst_rtp_buffer_get_payload(&r),0,8);gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=arrival(arm,i);GST_BUFFER_DURATION(b)=nominal(i+1)-nominal(i);
  return b;
}
static gboolean run(guint arm,Capture *c){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("appsrc name=src is-live=true format=time block=false caps=\"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96\" ! rtpjitterbuffer name=jb mode=slave latency=50 drop-on-latency=false max-ts-offset-adjustment=1000000 ! appsink name=sink sync=false async=false",&err);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(p),"src"),*jb=gst_bin_get_by_name(GST_BIN(p),"jb"),*sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  gboolean ok=src&&jb&&sink;c->arm=arm;if(ok)g_object_set(jb,"mode",modes[arm],NULL);
  GstPad *pad=ok?gst_element_get_static_pad(jb,"src"):NULL;
  gulong probe=pad?gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,observe,c,NULL):0;
  ok=ok&&probe&&gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  gint mode=-1;guint64 limit=0;if(jb)g_object_get(jb,"mode",&mode,"max-ts-offset-adjustment",&limit,NULL);
  ok=ok&&mode==modes[arm]&&limit==1000000;
  for(guint base=0;ok&&base<N;base+=B){
    /* No external offset or RTCP target in this isolated experiment. */
    for(guint i=base;ok&&i<base+B;i++){
      GstBuffer *b=packet(arm,i);if(!b){ok=FALSE;break;}
      ok=gst_app_src_push_buffer(GST_APP_SRC(src),b)==GST_FLOW_OK;
    }
    /* Drain the prior block before setting the next target. */
    for(guint i=base;ok&&i<base+B;i++){
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),3*GST_SECOND);
      if(!s){ok=FALSE;break;}
      GstRTPBuffer r=GST_RTP_BUFFER_INIT;GstBuffer *b=gst_sample_get_buffer(s);
      if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r))ok=FALSE;
      else{ok=gst_rtp_buffer_get_seq(&r)==1000+i;gst_rtp_buffer_unmap(&r);}
      gst_sample_unref(s);
    }
  }
  if(ok){
    ok=gst_app_src_end_of_stream(GST_APP_SRC(src))==GST_FLOW_OK;
    GstBus *bus=gst_element_get_bus(p);GstMessage *m=bus?gst_bus_timed_pop_filtered(bus,3*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR):NULL;
    ok=ok&&m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
    if(m)gst_message_unref(m);if(bus)gst_object_unref(bus);
  }
  gst_element_set_state(p,GST_STATE_NULL);
  if(probe)gst_pad_remove_probe(pad,probe);
  if(pad)gst_object_unref(pad);if(src)gst_object_unref(src);if(jb)gst_object_unref(jb);if(sink)gst_object_unref(sink);gst_object_unref(p);
  ok=ok&&!c->failed;
  guint seen=0;for(guint i=0;i<N;i++){if(c->seen[i]!=1||c->offset[i]!=0||(i&&c->pts[i]<c->pts[i-1]))ok=FALSE;if(c->seen[i]==1)seen++;}
  printf("C545D_DRIFT_ARM,arm=%u,complete=%d,mode=%d,ppm=%d,packets=%u,limit_ns=%llu\n",arm,ok,mode,ppm[arm],seen,(unsigned long long)limit);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);static Capture c[ARMS];gboolean ok=TRUE;
  for(guint arm=0;arm<ARMS;arm++)if(!run(arm,&c[arm]))ok=FALSE;
  if(!ok)return 3;
  gint64 control_error=0;
  for(guint arm=0;arm<ARMS;arm++){
    guint baseline=modes[arm]==0?0:3;
    gint64 peak=0,minimum=0,maximum=0,final=0,expected=0;
    for(guint i=0;i<N;i++){
      gint64 actual=((gint64)c[arm].pts[i]-(gint64)c[arm].pts[0])-((gint64)c[baseline].pts[i]-(gint64)c[baseline].pts[0]);
      gint64 common=(gint64)nominal(i);
      gint64 raw=(gint64)gst_util_uint64_scale(stamp(arm,i)-stamp(arm,0),GST_SECOND,90000)-common;
      gint64 absolute=(gint64)c[arm].pts[i]-(gint64)c[arm].pts[0]-common;
      if(modes[arm]==0)control_error=MAX(control_error,ABS(actual-raw));
      if(ppm[arm]==0)control_error=MAX(control_error,ABS(absolute));
      minimum=MIN(minimum,actual);maximum=MAX(maximum,actual);peak=MAX(peak,ABS(actual));final=actual;expected=raw;
      if(i==0||i==N-1||(i+1)%300==0)
        printf("C545D_DRIFT_POINT,arm=%u,index=%u,elapsed_ns=%lld,raw_rtp_error_ns=%lld,paired_output_ns=%lld,absolute_error_ns=%lld\n",arm,i,(long long)common,(long long)raw,(long long)actual,(long long)absolute);
    }
    printf("C545D_DRIFT_RESULT,arm=%u,ppm=%d,mode=%d,expected_final_ns=%lld,actual_final_ns=%lld,min_ns=%lld,max_ns=%lld,peak_abs_ns=%lld\n",arm,ppm[arm],modes[arm],(long long)expected,(long long)final,(long long)minimum,(long long)maximum,(long long)peak);
  }
  printf("C545D_DRIFT_SUMMARY,arms=%u,packets_per_arm=%u,control_error_ns=%lld,actual_rtsp=0,wall_clock_long_run=0,release_HOLD=1\n",ARMS,N,(long long)control_error);
  if(control_error>1000)return 4;
  puts("C545D_DRIFT_DIAGNOSTIC_PASS,coverage=1,control_calibration=1,slave_sync_qualification_implied=0");
  return 0;
}
