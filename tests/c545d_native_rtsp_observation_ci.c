/* Actual isolated RTSP/RTCP negotiation and decoded-sample observation.
 * Output graph is constructed but not played: no claim of recording/sync.
 * Fixed sample limits and deadline; no raw camera data or payload logging. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_reference_normalize_ci.h"
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
typedef struct {
  guint count,missing,duplicate,conflict,bad,rate;
  guint64 first,last,ref_first,ref_last;
  GstCaps *caps;
} Audit;
static gboolean accept(Audit *a,GstSample *s,guint k){
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);
  const GstSegment *seg=gst_sample_get_segment(s);
  gint w=0,h=0,rate=0,ch=0;
  if(!b||!caps||!gst_caps_is_fixed(caps)||gst_caps_get_size(caps)!=1||!seg||
     seg->format!=GST_FORMAT_TIME||seg->rate!=1.0||seg->applied_rate!=1.0)return FALSE;
  const GstStructure *st=gst_caps_get_structure(caps,0);
  if(k<2){
    if(!gst_structure_has_name(st,"video/x-raw")||
       g_strcmp0(gst_structure_get_string(st,"format"),"I420")||
       !gst_structure_get_int(st,"width",&w)||!gst_structure_get_int(st,"height",&h)||
       w!=1280||h!=720||gst_buffer_get_size(b)<1280*720*3/2)return FALSE;
  }else{
    if(!gst_structure_has_name(st,"audio/x-raw")||
       g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")||
       g_strcmp0(gst_structure_get_string(st,"layout"),"interleaved")||
       !gst_structure_get_int(st,"rate",&rate)||!gst_structure_get_int(st,"channels",&ch)||
       rate!=8000||ch!=1||gst_buffer_get_size(b)!=640)return FALSE;
    a->rate=(guint)rate;
  }
  if(a->caps&&!gst_caps_is_equal(a->caps,caps))return FALSE;
  if(!a->caps)a->caps=gst_caps_ref(caps);
  guint64 pts=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  if(!GST_CLOCK_TIME_IS_VALID(pts)||!GST_BUFFER_DURATION_IS_VALID(b)||!GST_BUFFER_DURATION(b))return FALSE;
  if(!a->count)a->first=pts;
  if(a->count&&pts<=a->last)a->bad++;
  a->last=pts;a->count++;
  NtpAudit n;RtResult rc=audit_ntp(b,&n);
  if(rc!=RT_OK)a->conflict++;
  if(!n.count)a->missing++;
  if(n.count>1)a->duplicate++;
  if(rc==RT_OK&&n.count){
    gpointer it=NULL;GstMeta *m;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *ref=(GstReferenceTimestampMeta*)m;
      if(is_ntp_meta(ref)){
        if(!GST_CLOCK_TIME_IS_VALID(a->ref_first))a->ref_first=ref->timestamp;
        a->ref_last=ref->timestamp;break;
      }
    }
  }
  return TRUE;
}
static gboolean run(void){
  GstElement *in=build_input(),*out=build_output(),*w=NULL,*t=NULL,*sink[3]={0},*src[3]={0};
  GstBus *bus=NULL;GstMessage *msg=NULL;GstSample *sample=NULL;
  Audit a[3]={{0}};guint stage=1;
  const gchar *names[3]={"v0","v1","a"},*outputs[3]={"o0","o1","o2"};
  gboolean ok=FALSE;guint64 total=0;
  for(guint k=0;k<3;k++)a[k].ref_first=a[k].ref_last=GST_CLOCK_TIME_NONE;
  if(!in||!out)goto done;
  w=gst_bin_get_by_name(GST_BIN(in),"w");t=gst_bin_get_by_name(GST_BIN(in),"t");
  if(!w||!t)goto done;
  g_object_set(w,"location","rtsp://127.0.0.1:554/stream1",NULL);
  g_object_set(t,"location","rtsp://127.0.0.1:554/stream6",NULL);
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);src[k]=gst_bin_get_by_name(GST_BIN(out),outputs[k]);
    if(!sink[k]||!src[k])goto done;
  }
  bus=gst_element_get_bus(in);if(!bus)goto done;
  stage=2;if(gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 end=g_get_monotonic_time()+20*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<end&&total<1800){
    msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg)goto done;
    for(guint k=0;k<3;k++){
      sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),5*GST_MSECOND);
      if(!sample)continue;
      if(!accept(&a[k],sample,k))goto done;
      gst_sample_unref(sample);sample=NULL;total++;
    }
    if(a[0].count>=45&&a[1].count>=45&&a[2].count>=60)break;
  }
  stage=3;
  if(a[0].count<45||a[1].count<45||a[2].count<60)goto done;
  /* Negotiate a fixed audio appsrc caps from actual decoded source, not 48kHz assumption. */
  gst_app_src_set_caps(GST_APP_SRC(src[2]),a[2].caps);
  GstCaps *actual=gst_app_src_get_caps(GST_APP_SRC(src[2]));
  ok=actual&&gst_caps_is_equal(actual,a[2].caps)&&GST_STATE(out)==GST_STATE_NULL;
  if(actual)gst_caps_unref(actual);
done:
  if(sample)gst_sample_unref(sample);
  if(in)gst_element_set_state(in,GST_STATE_NULL);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  for(guint k=0;k<3;k++){
    printf("C545D_NATIVE_RTSP_TRACK,track=%u,count=%u,rate=%u,missing=%u,duplicate=%u,conflict=%u,pts_reverse=%u,ref_seen=%u,stage=%u\n",
      k,a[k].count,a[k].rate,a[k].missing,a[k].duplicate,a[k].conflict,a[k].bad,
      GST_CLOCK_TIME_IS_VALID(a[k].ref_first)?1u:0u,stage);
    if(a[k].caps)gst_caps_unref(a[k].caps);
    if(sink[k])gst_object_unref(sink[k]);if(src[k])gst_object_unref(src[k]);
  }
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);
  if(w)gst_object_unref(w);if(t)gst_object_unref(t);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=run();gst_deinit();if(!ok)return 3;
  puts("C545D_NATIVE_RTSP_OBSERVATION_PASS,tracks=3,actual_rtsp=1,audio_native_rate=8000,output_caps_bound=1,output_played=0,real_camera=0,sync_qualified=0");
  return 0;
}
