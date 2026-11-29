/* Hosted-only RTP timing fixture, no network or production graph. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <stdio.h>
#include <string.h>
#define N 90
#define B 30
typedef struct { GstClockTime pts[N]; gint64 offset[N]; guint seen[N]; gboolean failed; } Capture;
static GstClockTime nominal(guint i){return gst_util_uint64_scale(i,GST_SECOND,15);}
static GstClockTime arrival(guint arm,guint i){return nominal(i)+(arm==2&&i<B?20*GST_MSECOND:0);}
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Capture *c=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r)){c->failed=TRUE;return GST_PAD_PROBE_OK;}
  guint seq=gst_rtp_buffer_get_seq(&r),i=seq>=1000?seq-1000:N;
  if(i>=N||c->seen[i]||gst_rtp_buffer_get_timestamp(&r)!=90000+i*6000||!GST_BUFFER_PTS_IS_VALID(b))c->failed=TRUE;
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
  gst_rtp_buffer_set_seq(&r,(guint16)(1000+i));gst_rtp_buffer_set_timestamp(&r,90000+i*6000);
  gst_rtp_buffer_set_marker(&r,TRUE);memset(gst_rtp_buffer_get_payload(&r),0,8);gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=arrival(arm,i);GST_BUFFER_DURATION(b)=nominal(i+1)-nominal(i);
  return b;
}
static gboolean run(guint arm,Capture *c){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("appsrc name=src is-live=true format=time block=false caps=\"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96\" ! rtpjitterbuffer name=jb mode=slave latency=50 drop-on-latency=false max-ts-offset-adjustment=1000000 ! appsink name=sink sync=false async=false",&err);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(p),"src"),*jb=gst_bin_get_by_name(GST_BIN(p),"jb"),*sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  gboolean ok=src&&jb&&sink;GstPad *pad=ok?gst_element_get_static_pad(jb,"src"):NULL;
  gulong probe=pad?gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,observe,c,NULL):0;
  ok=ok&&probe&&gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  gint mode=-1;guint64 limit=0;if(jb)g_object_get(jb,"mode",&mode,"max-ts-offset-adjustment",&limit,NULL);
  ok=ok&&mode==1&&limit==1000000;
  for(guint base=0;ok&&base<N;base+=B){
    gint64 target=arm==1&&base==B?20*GST_MSECOND:0;
    g_object_set(jb,"ts-offset",target,NULL);
    printf("C545D_JITTER_FIXTURE_TARGET,arm=%u,index=%u,target_ns=%lld\n",arm,base,(long long)target);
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
  for(guint i=0;i<N;i++)if(c->seen[i]!=1)ok=FALSE;
  printf("C545D_JITTER_FIXTURE_ARM,arm=%u,complete=%d,mode=%d,limit_ns=%llu\n",arm,ok,mode,(unsigned long long)limit);
  for(guint i=0;i<N;i++)if(c->seen[i]==1)printf("C545D_JITTER_FIXTURE_POINT,arm=%u,index=%u,rtp=%u,input_ns=%llu,output_ns=%llu,offset_ns=%lld\n",arm,i,90000+i*6000,(unsigned long long)arrival(arm,i),(unsigned long long)c->pts[i],(long long)c->offset[i]);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);Capture c[3]={0};gboolean ok=TRUE;
  for(guint arm=0;arm<3;arm++)if(!run(arm,&c[arm]))ok=FALSE;
  if(!ok)return 3;
  gint64 max_residual=0,max_arrival=0,max_expected=0;
  for(guint i=0;i<N;i++){
    gint64 expected=i<30?0:i<50?(i-29)*1000000LL:i<60?20000000LL:i<80?(79-i)*1000000LL:0;
    gint64 offset=c[1].offset[i]-c[0].offset[i],delta=(gint64)c[1].pts[i]-(gint64)c[0].pts[i];
    gint64 residual=delta-offset;
    gint64 a=((gint64)c[2].pts[i]-(gint64)c[2].pts[0])-((gint64)c[0].pts[i]-(gint64)c[0].pts[0]);
    max_residual=MAX(max_residual,ABS(residual));max_arrival=MAX(max_arrival,ABS(a));max_expected=MAX(max_expected,ABS(offset-expected));
    printf("C545D_JITTER_FIXTURE_COMPARE,index=%u,expected_offset_ns=%lld,actual_offset_ns=%lld,output_delta_ns=%lld,residual_ns=%lld,arrival_only_interval_delta_ns=%lld\n",i,(long long)expected,(long long)offset,(long long)delta,(long long)residual,(long long)a);
  }
  printf("C545D_JITTER_FIXTURE_SUMMARY,arms=3,packets_per_arm=90,max_offset_error_ns=%lld,max_residual_ns=%lld,max_arrival_interval_delta_ns=%lld,rtsp_proven=0,release_HOLD=1\n",(long long)max_expected,(long long)max_residual,(long long)max_arrival);
  if(max_expected!=0||max_residual>2)return 4;
  puts("C545D_JITTER_FIXTURE_PASS,offset_schedule=1,paired_offset_arithmetic=1,qualification_not_implied=1");
  return 0;
}
