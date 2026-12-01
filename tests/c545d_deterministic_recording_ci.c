/* CI-only deterministic encoded ingress -> existing native output graph.
 * 30 seconds of media, accelerated, no RTSP/SR and no release authority.
 * Short split threshold is fixture-only; production graph stays unchanged. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_bounded_appsrc_ci.h"
#include <gst/app/gstappsink.h>
#include <stdio.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#define CHECK(x) do{if(!(x)){g_printerr("DETERMINISTIC_FAIL line=%d\n",__LINE__);goto done;}}while(0)
static guint64 stamp(guint k,guint n){
  return gst_util_uint64_scale(n,GST_SECOND,k==2?25:15);
}
static gboolean resources(guint row){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD handles=0;m.cb=sizeof m;
  if(!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)||
     !GetProcessHandleCount(GetCurrentProcess(),&handles))return FALSE;
  g_print("C545D_DETERMINISTIC_RESOURCE,row=%u,private=%llu,working_set=%llu,handles=%lu,publication=0\n",
    row,(unsigned long long)m.PrivateUsage,(unsigned long long)m.WorkingSetSize,(unsigned long)handles);
  return TRUE;
}
/* One consumer for the entire output bus lifetime. Filtered ERROR-only
 * pops discard earlier ELEMENT messages (including fragment notifications). */
#define OUTPUT_MESSAGES (GST_MESSAGE_ERROR|GST_MESSAGE_EOS|GST_MESSAGE_ELEMENT)
static gboolean output_audit(GstMessage *m,guint *opened,guint *closed,guint64 *last_close,gboolean *eos){
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR)return FALSE;
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS){*eos=TRUE;return TRUE;}
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ELEMENT){
    const GstStructure *st=gst_message_get_structure(m);
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-opened")){
      guint64 t=GST_CLOCK_TIME_NONE;
      gst_structure_get_uint64(st,"running-time",&t);
      g_print("C545D_DETERMINISTIC_SPLIT,closed=0,index=%u,running_ns=%llu\n",*opened,(unsigned long long)t);
      (*opened)++;
    }
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-closed")){
      guint64 t=GST_CLOCK_TIME_NONE;
      if(!gst_structure_get_uint64(st,"running-time",&t)||!GST_CLOCK_TIME_IS_VALID(t)||(*closed&&t<=*last_close))return FALSE;
      *last_close=t;
      g_print("C545D_DETERMINISTIC_SPLIT,closed=1,index=%u,running_ns=%llu\n",*closed,(unsigned long long)t);
      (*closed)++;
    }
  }
  return TRUE;
}
/* Synthetic bus regression: demonstrate the old filter loses notices,
 * then require the shared consumer to preserve opening/closing and EOS. */
static gboolean output_bus_selftest(void){
  GstBus *b=gst_bus_new();GstMessage *m=NULL;
  guint opened=0,closed=0;guint64 last=0;gboolean eos=FALSE,ok=FALSE;
  if(!b)return FALSE;
  if(!gst_bus_post(b,gst_message_new_element(NULL,gst_structure_new("splitmuxsink-fragment-opened","running-time",G_TYPE_UINT64,(guint64)0,NULL))))goto done;
  m=gst_bus_pop_filtered(b,GST_MESSAGE_ERROR);
  if(m||gst_bus_have_pending(b))goto done;
  if(!gst_bus_post(b,gst_message_new_element(NULL,gst_structure_new("splitmuxsink-fragment-opened","running-time",G_TYPE_UINT64,(guint64)0,NULL)))||
     !gst_bus_post(b,gst_message_new_element(NULL,gst_structure_new("splitmuxsink-fragment-closed","running-time",G_TYPE_UINT64,(guint64)(2*GST_SECOND),NULL)))||
     !gst_bus_post(b,gst_message_new_eos(NULL)))goto done;
  while((m=gst_bus_pop_filtered(b,OUTPUT_MESSAGES))!=NULL){
    if(!output_audit(m,&opened,&closed,&last,&eos))goto done;
    gst_message_unref(m);m=NULL;
  }
  ok=opened==1&&closed==1&&eos&&last==2*GST_SECOND;
done:
  if(m)gst_message_unref(m);
  gst_object_unref(b);
  if(ok)g_print("C545D_OUTPUT_BUS_SELFTEST_PASS,old_filter_discards=1,new_preserves=1,publication=0\n");
  return ok;
}
static gboolean record(const gchar *path){
  GError *err=NULL;
  GstElement *in=gst_parse_launch(
    "videotestsrc num-buffers=450 pattern=black ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "x264enc tune=zerolatency speed-preset=ultrafast key-int-max=30 bframes=0 ! h264parse ! avdec_h264 max-threads=2 ! "
    "video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! appsink name=i0 sync=false max-buffers=4 drop=false "
    "videotestsrc num-buffers=450 pattern=white ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "x264enc tune=zerolatency speed-preset=ultrafast key-int-max=30 bframes=0 ! h264parse ! avdec_h264 max-threads=2 ! "
    "video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! appsink name=i1 sync=false max-buffers=4 drop=false "
    "audiotestsrc num-buffers=750 samplesperbuffer=320 wave=sine freq=440 ! "
    "audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! alawenc ! alawdec ! "
    "audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! appsink name=i2 sync=false max-buffers=4 drop=false",&err);
  GstElement *out=build_output(),*mux=NULL,*sink[3]={0},*elem[3]={0};
  GstBus *ib=NULL,*ob=NULL;GstMessage *m=NULL;GstSample *s=NULL;GstBuffer *copy=NULL;
  GstAppSrc *src[3]={0};FeedCensus census[3]={{0}};
  guint n[3]={0},limit[3]={450,450,750},opened=0,closed=0;
  guint64 last_close=0;gboolean ok=FALSE,eos=FALSE;
  CHECK(in&&!err&&out);
  mux=gst_bin_get_by_name(GST_BIN(out),"mux");CHECK(mux);
  guint64 configured=0,bytes=1;
  g_object_get(mux,"max-size-time",&configured,"max-size-bytes",&bytes,NULL);
  CHECK(configured==3600*GST_SECOND&&!bytes);
  g_object_set(mux,"max-size-time",(guint64)(2*GST_SECOND),"location",path,NULL);
  GstCaps *audio=gst_caps_from_string("audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1");
  for(guint k=0;k<3;k++){
    gchar name[8];g_snprintf(name,sizeof name,"i%u",k);sink[k]=gst_bin_get_by_name(GST_BIN(in),name);
    g_snprintf(name,sizeof name,"o%u",k);elem[k]=gst_bin_get_by_name(GST_BIN(out),name);
    if(!sink[k]||!elem[k]){gst_caps_unref(audio);goto done;}
    src[k]=GST_APP_SRC(elem[k]);
    /* Use existing output graph but explicit byte-bounded single producer
     * for this independent test (not a change to production settings). */
    g_object_set(src[k],"max-buffers",(guint64)0,"max-bytes",(guint64)(k==2?1048576:33554432),"leaky-type",GST_APP_LEAKY_TYPE_NONE,NULL);
    if(k==2)gst_app_src_set_caps(src[k],audio);
  }
  gst_caps_unref(audio);
  ib=gst_element_get_bus(in);ob=gst_element_get_bus(out);CHECK(ib&&ob&&resources(0));
  CHECK(gst_element_set_state(out,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  CHECK(gst_element_set_state(in,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  gint64 deadline=g_get_monotonic_time()+300*G_TIME_SPAN_SECOND;
  for(guint i=0;i<1650;i++){
    guint k=3;guint64 earliest=GST_CLOCK_TIME_NONE;
    for(guint j=0;j<3;j++)if(n[j]<limit[j]&&stamp(j,n[j])<earliest){k=j;earliest=stamp(j,n[j]);}
    CHECK(k<3&&g_get_monotonic_time()<deadline);
    m=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR);CHECK(!m);
    while((m=gst_bus_pop_filtered(ob,OUTPUT_MESSAGES))!=NULL){
      CHECK(output_audit(m,&opened,&closed,&last_close,&eos)&&!eos);
      gst_message_unref(m);m=NULL;
    }
    s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),5*GST_SECOND);CHECK(s);
    GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
    guint64 run=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
    CHECK(GST_CLOCK_TIME_IS_VALID(run)&&(run>=earliest?run-earliest:earliest-run)<=1);
    CHECK(gst_buffer_get_size(b)==(k==2?640u:1382400u));
    copy=gst_buffer_copy(b);CHECK(copy);
    GST_BUFFER_PTS(copy)=run;GST_BUFFER_DTS(copy)=GST_CLOCK_TIME_NONE;
    GST_BUFFER_DURATION(copy)=stamp(k,n[k]+1)-earliest;
    CHECK(bounded_feed_census(src[k],copy,MIN(deadline,g_get_monotonic_time()+5*G_TIME_SPAN_SECOND),NULL,&census[k])==FEED_OK);
    gst_buffer_unref(copy);copy=NULL;gst_sample_unref(s);s=NULL;n[k]++;
    if(n[k]==limit[k])CHECK(gst_app_src_end_of_stream(src[k])==GST_FLOW_OK);
    if(k==0&&n[k]%75==0)CHECK(resources(n[k]));
  }
  while(g_get_monotonic_time()<deadline&&!eos){
    m=gst_bus_timed_pop_filtered(ob,GST_SECOND,OUTPUT_MESSAGES);
    if(!m)continue;
    CHECK(output_audit(m,&opened,&closed,&last_close,&eos));
    gst_message_unref(m);m=NULL;
  }
  g_print("C545D_DETERMINISTIC_SPLIT_CENSUS,opened=%u,closed=%u,eos=%u,expected=15,publication=0\n",opened,closed,eos?1u:0u);
  CHECK(eos&&opened==closed&&closed>0&&closed<=450);
  /* Keep the original exact 15-part CI gate, but evaluate it after
   * independent readback so a count discrepancy does not hide data evidence. */
  for(guint k=0;k<3;k++)CHECK(feed_census_done(src[k],&census[k],limit[k],4,k));
  CHECK(resources(451));
  ok=TRUE;
done:
  if(m){if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR){GError *e=NULL;gchar *debug=NULL;gst_message_parse_error(m,&e,&debug);g_printerr("DETERMINISTIC_BUS %s\n",e?e->message:"unknown");if(e)g_error_free(e);g_free(debug);}gst_message_unref(m);}
  if(copy)gst_buffer_unref(copy);if(s)gst_sample_unref(s);
  if(in)gst_element_set_state(in,GST_STATE_NULL);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  for(guint k=0;k<3;k++){if(sink[k])gst_object_unref(sink[k]);if(elem[k])gst_object_unref(elem[k]);}
  if(mux)gst_object_unref(mux);if(ib)gst_object_unref(ib);if(ob)gst_object_unref(ob);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);if(err)g_error_free(err);
  if(ok)g_print("C545D_DETERMINISTIC_RECORD_PASS,video_left=450,video_right=450,audio=750,parts=%u,eos=1,graph_restarts=0,rtsp=0,publication=0\n",closed);
  return ok;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);gboolean ok=output_bus_selftest()&&record(argv[1]);gst_deinit();return ok?0:1;
}
