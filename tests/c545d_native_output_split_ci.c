/* CI-only independent native v2 OUTPUT graph exercise.
 * No RTSP, no timestamp inference, no host installation.
 * Ten seconds media time; 4s split override is fixture-only.
 * Distinct video luma, deterministic PCM; no decoded content oracle yet. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_native_admission_ci.h"
#include <stdio.h>
#define DURATION (10*GST_SECOND)
static guint64 ts(guint k,guint n){
  return gst_util_uint64_scale(n,GST_SECOND,k==2?25:15);
}
static GstBuffer *make(guint k,guint n){
  gsize size=k==2?640u:1280u*720u*3u/2u;
  GstBuffer *b=gst_buffer_new_allocate(NULL,size,NULL);GstMapInfo m;
  if(!b)return NULL;
  if(!gst_buffer_map(b,&m,GST_MAP_WRITE)){gst_buffer_unref(b);return NULL;}
  if(k<2){
    memset(m.data,k==0?70:180,1280u*720u);
    memset(m.data+1280u*720u,128,size-1280u*720u);
  }else for(guint j=0;j<320;j++){
    gint16 x=(gint16)((gint)((n*320+j)%20)*300-3000);
    GST_WRITE_UINT16_LE(m.data+2*j,(guint16)x);
  }
  gst_buffer_unmap(b,&m);
  GST_BUFFER_PTS(b)=ts(k,n);GST_BUFFER_DURATION(b)=ts(k,n+1)-ts(k,n);
  return b;
}
static gboolean run(const gchar *path){
  GstElement *p=build_output(),*mux=NULL,*e[3]={0};GstAppSrc *s[3]={0};
  GstBus *bus=NULL;GstMessage *msg=NULL;GstCaps *caps=NULL;GstBuffer *pending[3]={0};
  guint n[3]={0},peak[3]={0},full[3]={0},stage=1,track=3;
  const guint count[3]={150,150,250};const gchar *names[3]={"o0","o1","o2"};
  const guint64 cap[3]={16*1024*1024,16*1024*1024,256*1024};
  gboolean eos[3]={0},ok=FALSE;
  if(!p)goto done;
  mux=gst_bin_get_by_name(GST_BIN(p),"mux");if(!mux)goto done;
  guint64 original=0,bytes=1;
  g_object_get(mux,"max-size-time",&original,"max-size-bytes",&bytes,NULL);
  if(original!=G_GUINT64_CONSTANT(3600000000000)||bytes)goto done;
  g_object_set(mux,"location",path,"max-size-time",(guint64)(4*GST_SECOND),NULL);
  for(guint k=0;k<3;k++){
    e[k]=gst_bin_get_by_name(GST_BIN(p),names[k]);if(!e[k])goto done;s[k]=GST_APP_SRC(e[k]);
  }
  caps=gst_caps_new_simple("audio/x-raw","format",G_TYPE_STRING,"S16LE","layout",G_TYPE_STRING,"interleaved",
    "rate",G_TYPE_INT,8000,"channels",G_TYPE_INT,1,NULL);
  if(!caps)goto done;gst_app_src_set_caps(s[2],caps);
  bus=gst_element_get_bus(p);if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  stage=2;
  gint64 deadline=g_get_monotonic_time()+60*G_TIME_SPAN_SECOND;
  gint64 progress_at=g_get_monotonic_time();
  while(g_get_monotonic_time()<deadline){
    gboolean progress=FALSE;
    msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);if(msg)goto done;
    /* Prefer the earliest pending media time; never block a different track. */
    guint order[3]={0,1,2};
    for(guint i=0;i<3;i++)for(guint j=i+1;j<3;j++)if(ts(order[j],n[order[j]])<ts(order[i],n[order[i]])){
      guint tmp=order[i];order[i]=order[j];order[j]=tmp;
    }
    for(guint i=0;i<3;i++){
      guint k=order[i];track=k;
      if(eos[k])continue;
      if(n[k]==count[k]){
        if(gst_app_src_end_of_stream(s[k])!=GST_FLOW_OK)goto done;
        eos[k]=TRUE;progress=TRUE;continue;
      }
      if(!pending[k])pending[k]=make(k,n[k]);if(!pending[k])goto done;
      GstFlowReturn flow=GST_FLOW_ERROR;
      C545dAdmission a=c545d_admit(s[k],pending[k],8,cap[k],&flow);
      if(a==C545D_FULL){full[k]++;continue;}
      if(a==C545D_PUSHED||a==C545D_FLOW_ERROR)pending[k]=NULL;
      if(a!=C545D_PUSHED)goto done;
      n[k]++;progress=TRUE;
      guint64 level=gst_app_src_get_current_level_buffers(s[k]);
      if(level>8||gst_app_src_get_current_level_bytes(s[k])>cap[k])goto done;
      peak[k]=MAX(peak[k],(guint)level);
    }
    if(eos[0]&&eos[1]&&eos[2])break;
    if(progress)progress_at=g_get_monotonic_time();
    else if(g_get_monotonic_time()-progress_at>5*G_TIME_SPAN_SECOND)goto done;
    else g_usleep(1000);
  }
  stage=3;track=3;
  if(!eos[0]||!eos[1]||!eos[2])goto done;
  msg=gst_bus_timed_pop_filtered(bus,20*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  stage=4;ok=TRUE;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  for(guint k=0;k<3;k++){
    printf("C545D_NATIVE_OUTPUT_TRACK,track=%u,sent=%u,peak_sampled=%u,full_polls=%u,eos=%u\n",k,n[k],peak[k],full[k],eos[k]?1u:0u);
    gst_clear_buffer(&pending[k]);if(e[k])gst_object_unref(e[k]);
  }
  printf("C545D_NATIVE_OUTPUT_RESULT,stage=%u,track=%u,pass=%u\n",stage,track,ok?1u:0u);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(caps)gst_caps_unref(caps);if(mux)gst_object_unref(mux);if(p)gst_object_unref(p);
  return ok;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=run(argv[1]);gst_deinit();if(!ok)return 3;
  puts("C545D_NATIVE_OUTPUT_PASS,video_rows=300,audio_rows=250,split_override_s=4,eos=1,real_camera=0,production_integrated=0");
  return 0;
}
