/* CI-only independent readback of deterministic 30s split recording.
 * Tests decoded grid, left/right placement and audio continuity, not
 * original-frame identity (constant test images) or physical sync. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include "c545d_deterministic_config_ci.h"
#include <stdio.h>
#define CHECK(x) do{if(!(x)){g_printerr("READBACK_FAIL line=%d\n",__LINE__);goto done;}}while(0)
typedef struct {
  guint video,audio,observed[2],rejected[2],seconds,identity_rows[2];
  guint64 samples,nonquiet,first[2],end[2],max_video_error,max_audio_gap;
} Audit;
static guint64 distance(guint64 a,guint64 b){return a>=b?a-b:b-a;}
static gboolean video_check(GstSample *s,guint64 t,Audit *a){
  GstVideoInfo vi;GstVideoFrame vf={0};GstBuffer *b=gst_sample_get_buffer(s);
  if(a->video>=a->seconds*15+30||!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))||
    GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||
    GST_VIDEO_INFO_WIDTH(&vi)!=2560||GST_VIDEO_INFO_HEIGHT(&vi)!=720||
    GST_VIDEO_INFO_FPS_N(&vi)!=15||GST_VIDEO_INFO_FPS_D(&vi)!=1||
    !gst_video_frame_map(&vf,&vi,b,GST_MAP_READ))return FALSE;
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);
  gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  gboolean ok=stride>=2560;
  /* Center patches distinguish the expected black left / white right. */
  for(guint j=340;ok&&j<360;j++)for(guint i=620;i<640;i++)
    if(y[j*stride+i]>70||y[j*stride+i+1280]<180){ok=FALSE;break;}
  if(ok&&a->seconds>=300){
    guint ids[2]={0},bits=a->seconds==3900?16:a->seconds==1800?15:a->seconds==600?14:13;
    for(guint k=0;k<2&&ok;k++){
      for(guint bit=0;bit<bits+3;bit++){
        guint x=k*1280+64+bit*(a->seconds==3900?60:a->seconds==1800?64:a->seconds==600?68:72),sum=0;
        for(guint yy=62;yy<67;yy++)for(guint xx=x-2;xx<=x+2;xx++)sum+=y[yy*stride+xx];
        guint value=sum>=25*180?1:sum<=25*70?0:2;
        if(value>1||(bit==0&&value!=1)||(bit==bits+2&&value!=0)||(bit==bits+1&&value!=k)){ok=FALSE;break;}
        if(bit>=1&&bit<=bits)ids[k]|=value<<(bit-1);
      }
      if(ok&&ids[k]!=a->video)ok=FALSE;
    }
    if(ok){a->identity_rows[0]++;a->identity_rows[1]++;}
  }
  gst_video_frame_unmap(&vf);
  if(!ok)return FALSE;
  if(!a->video)a->first[0]=t;
  guint64 expected=a->first[0]+gst_util_uint64_scale(a->video,GST_SECOND,15);
  guint64 error=distance(t,expected);
  if(error>GST_MSECOND||(a->video&&t<=a->end[0]))return FALSE;
  a->max_video_error=MAX(a->max_video_error,error);
  a->end[0]=t;a->video++;
  return TRUE;
}
static gboolean audio_check(GstSample *s,guint64 t,Audit *a){
  GstCaps *caps=gst_sample_get_caps(s);GstBuffer *b=gst_sample_get_buffer(s);GstMapInfo map=GST_MAP_INFO_INIT;
  if(!caps||gst_caps_get_size(caps)!=1)return FALSE;
  const GstStructure *st=gst_caps_get_structure(caps,0);gint rate=0,ch=0;
  if(!gst_structure_has_name(st,"audio/x-raw")||
    !gst_structure_get_int(st,"rate",&rate)||rate!=48000||
    !gst_structure_get_int(st,"channels",&ch)||ch!=1||
    g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")||
    !gst_buffer_map(b,&map,GST_MAP_READ))return FALSE;
  gboolean ok=map.size>0&&map.size%2==0&&map.size<=192000;
  if(ok){
    guint64 n=map.size/2,duration=gst_util_uint64_scale(n,GST_SECOND,48000);
    guint64 gap=a->audio?distance(t,a->end[1]):0;
    if(t>=GST_CLOCK_TIME_NONE-duration||gap>GST_MSECOND||
      n>(guint64)a->seconds*48000+2048||a->samples>(guint64)a->seconds*48000+2048-n)ok=FALSE;
    else{
      if(!a->audio)a->first[1]=t;
      a->max_audio_gap=MAX(a->max_audio_gap,gap);
      for(gsize j=0;j<map.size;j+=2){
        gint16 v=(gint16)GST_READ_UINT16_LE(map.data+j);
        if(v>500||v< -500)a->nonquiet++;
      }
      a->samples+=n;a->audio++;a->end[1]=t+duration;
    }
  }
  gst_buffer_unmap(b,&map);return ok;
}
static gboolean readback(const gchar *pattern,guint seconds){
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "splitmuxsrc name=src src.video_0 ! queue ! h264parse ! avdec_h264 ! "
    "video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! appsink name=v sync=false max-buffers=8 drop=false "
    "src.audio_0 ! queue ! aacparse ! avdec_aac ! audioconvert ! "
    "audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! appsink name=a sync=false max-buffers=8 drop=false",&err);
  GstElement *src=NULL,*sink[2]={0};GstBus *bus=NULL;GstMessage *m=NULL;
  GstSample *s=NULL;Audit a={0};a.seconds=seconds;gboolean ok=FALSE,bus_eos=FALSE;
  CHECK(p&&!err);
  src=gst_bin_get_by_name(GST_BIN(p),"src");
  sink[0]=gst_bin_get_by_name(GST_BIN(p),"v");sink[1]=gst_bin_get_by_name(GST_BIN(p),"a");bus=gst_element_get_bus(p);
  CHECK(src&&sink[0]&&sink[1]&&bus);
  g_object_set(src,"location",pattern,NULL);
  CHECK(gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  gint64 deadline=g_get_monotonic_time()+(gint64)(seconds+180)*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<deadline){
    while((m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS))!=NULL){
      CHECK(GST_MESSAGE_TYPE(m)!=GST_MESSAGE_ERROR);
      bus_eos=TRUE;gst_message_unref(m);m=NULL;
    }
    for(guint k=0;k<2;k++){
      s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),10*GST_MSECOND);
      if(!s)continue;
      GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
      guint64 t=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
      guint row=a.observed[k]++;
      CHECK(a.observed[0]<=seconds*15+30&&a.observed[1]<=seconds*50+100);
      gboolean valid=GST_CLOCK_TIME_IS_VALID(t)&&t<=(seconds+1)*GST_SECOND;
      gboolean good=valid&&(k==0?video_check(s,t,&a):audio_check(s,t,&a));
      if(!good){
        a.rejected[k]++;
        if(a.rejected[k]<=4)g_printerr("C545D_READBACK_REJECT,track=%u,row=%u,running_ns=%llu,pts_ns=%llu,bytes=%llu,previous_end_ns=%llu,publication=0\n",
          k,row,(unsigned long long)t,(unsigned long long)(b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE),
          (unsigned long long)(b?gst_buffer_get_size(b):0),(unsigned long long)a.end[k]);
      }
      gst_sample_unref(s);s=NULL;
    }
    if(gst_app_sink_is_eos(GST_APP_SINK(sink[0]))&&gst_app_sink_is_eos(GST_APP_SINK(sink[1]))){
      if(!bus_eos){
        m=gst_bus_timed_pop_filtered(bus,GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
        CHECK(m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS);
        bus_eos=TRUE;
      }
      g_print("C545D_READBACK_DRAIN,video_observed=%u,audio_observed=%u,video_rejected=%u,audio_rejected=%u,eos=%u,publication=0\n",
        a.observed[0],a.observed[1],a.rejected[0],a.rejected[1],bus_eos?1u:0u);
      CHECK(!a.rejected[0]&&!a.rejected[1]);
      if(seconds>=300){
        g_print("C545D_FRAME_ID_READBACK,left=%u,right=%u,expected=%u,publication=0\n",a.identity_rows[0],a.identity_rows[1],seconds*15);
        CHECK(a.identity_rows[0]==seconds*15&&a.identity_rows[1]==seconds*15);
      }
      /* AAC priming / padding allowance of two 1024-sample access units.
       * This is a gross duration check, not sample-exact source matching. */
      CHECK(a.video==seconds*15&&a.audio&&distance(a.samples,(guint64)seconds*48000)<=2048&&a.nonquiet>=a.samples/2);
      CHECK(a.first[0]<=GST_MSECOND&&a.first[1]<=50*GST_MSECOND&&
        distance(a.end[1],seconds*GST_SECOND)<=50*GST_MSECOND);
      ok=TRUE;break;
    }
  }
done:
  g_print("C545D_DETERMINISTIC_READBACK,video=%u,audio_buffers=%u,audio_samples=%llu,nonquiet=%llu,video_first_ns=%llu,audio_first_ns=%llu,video_last_ns=%llu,audio_end_ns=%llu,video_max_grid_error_ns=%llu,audio_max_gap_ns=%llu,pass=%u,publication=0\n",
    a.video,a.audio,(unsigned long long)a.samples,(unsigned long long)a.nonquiet,
    (unsigned long long)a.first[0],(unsigned long long)a.first[1],
    (unsigned long long)a.end[0],(unsigned long long)a.end[1],
    (unsigned long long)a.max_video_error,(unsigned long long)a.max_audio_gap,ok?1u:0u);
  if(s)gst_sample_unref(s);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(m)gst_message_unref(m);if(bus)gst_object_unref(bus);if(src)gst_object_unref(src);
  for(guint k=0;k<2;k++)if(sink[k])gst_object_unref(sink[k]);
  if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
    g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
    g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  guint seconds=fixture_seconds();if(!seconds)return 2;
  gst_init(NULL,NULL);gboolean ok=readback(argv[1],seconds);gst_deinit();return ok?0:1;
}
