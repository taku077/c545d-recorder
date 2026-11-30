/* Hosted deterministic mechanism experiment, not a recorder correction.
 * Inject conflicting NTP metadata within a single RTP timestamp group. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/rtp/gstrtpbuffer.h>
#include "c545d_reference_normalize_ci.h"
#include <stdio.h>
#define BASE (G_GUINT64_CONSTANT(3900000000)*GST_SECOND)
#define DELTA 230221u
#define FRAMES 8u
#define MAX_PACKETS 8192u
static gboolean run(guint arm){
  GstElement *producer=NULL,*receiver=NULL,*src=NULL,*pay_sink=NULL,*sink=NULL;
  GstCaps *ntp=NULL;GstSample *sample=NULL;GstBuffer *b=NULL;GError *err=NULL;
  gboolean ok=FALSE,eos=FALSE,have=FALSE;guint32 stamp=0;guint groups=0,packets=0,markers=0,within=0,multi_groups=0,rows=0,conflicts=0,missing=0,wrong_span=0;
  guint64 peak=0;
  producer=gst_parse_launch("videotestsrc num-buffers=8 pattern=snow ! video/x-raw,format=I420,width=320,height=240,framerate=15/1 ! x264enc tune=zerolatency key-int-max=1 speed-preset=ultrafast option-string=slices=4 ! h264parse ! rtph264pay mtu=500 aggregate-mode=none pt=96 ! appsink name=p sync=false async=false",&err);
  if(!producer||err)goto done;
  receiver=gst_parse_launch("appsrc name=s format=time ! rtph264depay ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=d sync=false async=false",&err);
  if(!receiver||err)goto done;
  pay_sink=gst_bin_get_by_name(GST_BIN(producer),"p");src=gst_bin_get_by_name(GST_BIN(receiver),"s");sink=gst_bin_get_by_name(GST_BIN(receiver),"d");
  ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  if(!pay_sink||!src||!sink||!ntp||gst_element_set_state(receiver,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE||gst_element_set_state(producer,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  while(packets<MAX_PACKETS){
    sample=gst_app_sink_try_pull_sample(GST_APP_SINK(pay_sink),3*GST_SECOND);
    if(!sample){eos=gst_app_sink_is_eos(GST_APP_SINK(pay_sink));break;}
    if(!packets)gst_app_src_set_caps(GST_APP_SRC(src),gst_sample_get_caps(sample));
    b=gst_buffer_copy(gst_sample_get_buffer(sample));if(!b)goto done;
    GstRTPBuffer r=GST_RTP_BUFFER_INIT;
    if(!gst_rtp_buffer_map(b,GST_MAP_READ,&r))goto done;
    guint32 next=gst_rtp_buffer_get_timestamp(&r);
    gboolean marker=gst_rtp_buffer_get_marker(&r);
    gst_rtp_buffer_unmap(&r);
    if(!have||next!=stamp){if(have&&within>1)multi_groups++;groups++;within=0;stamp=next;have=TRUE;}
    within++;markers+=marker;
    guint64 ref=BASE+gst_util_uint64_scale(groups-1,GST_SECOND,15)+(arm&&within>1?DELTA:0);
    if(!gst_buffer_add_reference_timestamp_meta(b,ntp,ref,GST_CLOCK_TIME_NONE))goto done;
    GstBuffer *take=b;b=NULL;
    if(gst_app_src_push_buffer(GST_APP_SRC(src),take)!=GST_FLOW_OK)goto done;
    gst_sample_unref(sample);sample=NULL;packets++;
  }
  if(within>1)multi_groups++;
  if(!eos||groups!=FRAMES||markers!=FRAMES||multi_groups!=FRAMES||gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  eos=FALSE;
  while(rows<FRAMES+2){
    sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),3*GST_SECOND);
    if(!sample){eos=gst_app_sink_is_eos(GST_APP_SINK(sink));break;}
    NtpAudit a;RtResult rc=audit_ntp(gst_sample_get_buffer(sample),&a);
    if(!a.count)missing++;
    if(rc!=RT_OK){
      conflicts++;
      if(a.span!=DELTA||a.invalid||a.caps_diff||a.duration_diff)wrong_span++;
    }
    peak=MAX(peak,a.span);
    printf("C545D_H264_AGG_ROW,arm=%u,index=%u,meta=%u,span_ns=%llu,conflict=%u\n",arm,rows,a.count,(unsigned long long)a.span,(guint)(rc!=RT_OK));
    gst_sample_unref(sample);sample=NULL;rows++;
  }
  ok=eos&&rows==FRAMES&&!missing&&!wrong_span&&(arm?conflicts>0:conflicts==0);
done:
  printf("C545D_H264_AGG_RESULT,arm=%u,complete=%d,packets=%u,groups=%u,multi_groups=%u,markers=%u,rows=%u,missing=%u,conflicts=%u,wrong_span=%u,peak_ns=%llu,eos=%d\n",arm,ok,packets,groups,multi_groups,markers,rows,missing,conflicts,wrong_span,(unsigned long long)peak,eos);
  gst_clear_buffer(&b);if(sample)gst_sample_unref(sample);
  if(producer)gst_element_set_state(producer,GST_STATE_NULL);
  if(receiver)gst_element_set_state(receiver,GST_STATE_NULL);
  if(pay_sink)gst_object_unref(pay_sink);if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);
  if(producer)gst_object_unref(producer);if(receiver)gst_object_unref(receiver);
  if(ntp)gst_caps_unref(ntp);if(err)g_error_free(err);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean a=run(0),b=run(1);
  if(!a||!b)return 3;
  puts("C545D_H264_AGG_PASS,arms=2,production_qualification_implied=0");return 0;
}
