/* Hosted-only alawdec PTS calibration, no RTSP or production changes. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include <string.h>
#define N 20
#define STEP (40*GST_MSECOND)
static GstClockTime ts(guint scenario,guint i){
  if(scenario==1&&i>=5&&i<=8)return 5*STEP;
  if(scenario==2&&i>=5&&i<=8)return i*STEP+5*GST_MSECOND;
  return i*STEP;
}
static gboolean run(guint scenario,guint64 tolerance){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("appsrc name=src format=time caps=\"audio/x-alaw,rate=8000,channels=1\" ! alawdec name=dec ! appsink name=sink sync=false async=false",&err);
  if(!p||err){if(err)g_error_free(err);if(p)gst_object_unref(p);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(p),"src"),*dec=gst_bin_get_by_name(GST_BIN(p),"dec"),*sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  gboolean ok=src&&dec&&sink;
  guint64 observed=G_MAXUINT64;
  if(ok){g_object_get(dec,"tolerance",&observed,NULL);ok=observed==0;g_object_set(dec,"tolerance",tolerance,NULL);g_object_get(dec,"tolerance",&observed,NULL);ok=ok&&observed==tolerance;}
  if(ok)ok=gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  for(guint i=0;i<N&&ok;i++){
    GstBuffer *b=gst_buffer_new_allocate(NULL,320,NULL);
    if(!b){ok=FALSE;break;}
    gst_buffer_memset(b,0,0xd5,320);
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=ts(scenario,i);
    GST_BUFFER_DURATION(b)=STEP;
    if(gst_app_src_push_buffer(GST_APP_SRC(src),b)!=GST_FLOW_OK)ok=FALSE;
  }
  if(ok)ok=gst_app_src_end_of_stream(GST_APP_SRC(src))==GST_FLOW_OK;
  guint n=0,equal=0,backward=0;
  GstClockTime prev=GST_CLOCK_TIME_NONE;
  gint64 min=0,max=0;
  while(ok&&n<N){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),3*GST_SECOND);
    if(!sample){ok=FALSE;break;}
    GstBuffer *b=gst_sample_get_buffer(sample);
    GstClockTime t=b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE;
    if(!b||!GST_CLOCK_TIME_IS_VALID(t)||gst_buffer_get_size(b)!=640||GST_BUFFER_DURATION(b)!=STEP){ok=FALSE;gst_sample_unref(sample);break;}
    if(n){equal+=t==prev;backward+=t<prev;}
    gint64 e=(gint64)t-(gint64)(n*STEP);
    min=MIN(min,e);max=MAX(max,e);
    printf("C545D_ALAW_POINT,scenario=%u,tolerance=%llu,index=%u,input_ns=%llu,output_ns=%llu,discont=%u\n",scenario,(unsigned long long)tolerance,n,(unsigned long long)ts(scenario,n),(unsigned long long)t,(unsigned)GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT));
    if(scenario==0&&t!=n*STEP)ok=FALSE;
    prev=t;n++;gst_sample_unref(sample);
  }
  if(ok){
    GstSample *extra=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),3*GST_SECOND);
    if(extra){gst_sample_unref(extra);ok=FALSE;}
    ok=ok&&gst_app_sink_is_eos(GST_APP_SINK(sink));
  }
  printf("C545D_ALAW_RESULT,scenario=%u,tolerance=%llu,complete=%d,count=%u,equal=%u,backward=%u,min_error_ns=%lld,max_error_ns=%lld\n",scenario,(unsigned long long)tolerance,ok,n,equal,backward,(long long)min,(long long)max);
  gst_element_set_state(p,GST_STATE_NULL);
  if(src)gst_object_unref(src);if(dec)gst_object_unref(dec);if(sink)gst_object_unref(sink);gst_object_unref(p);
  return ok&&n==N;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=TRUE;
  for(guint i=0;i<3;i++)for(guint j=0;j<2;j++)if(!run(i,j?10*GST_MSECOND:0))ok=FALSE;
  if(!ok)return 3;
  puts("C545D_ALAW_DIAGNOSTIC_PASS,arms=6,production_qualification_implied=0");
  return 0;
}
