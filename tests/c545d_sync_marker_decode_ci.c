/* Hosted Windows CI only. Extract decoded marker running times, not
 * independent zero-based frame/sample counters. Never export media. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <stdio.h>
#include <string.h>
#define N 3
#ifndef C545D_SYNC_MAX_SECONDS
#define C545D_SYNC_MAX_SECONDS 12
#endif
typedef struct { GstClockTime t[N], last; guint n; gboolean active; } Marker;
static gboolean mark(Marker *m, GstClockTime t, gboolean on, GstClockTime quiet){
  if(on){
    if(!m->active || (t>=m->last && t-m->last>quiet)){
      if(m->n==N)return FALSE;
      m->t[m->n++]=t;
    }
    m->active=TRUE;m->last=t;
  }else if(m->active && t>=m->last && t-m->last>quiet)m->active=FALSE;
  return TRUE;
}
static gboolean extract(const gchar *path, gboolean video, Marker *a, Marker *b){
  GError *err=NULL;
  const gchar *desc=video ?
    "filesrc name=src ! qtdemux ! h264parse ! avdec_h264 ! videoconvert ! videoscale ! video/x-raw,format=RGB,width=16,height=4,pixel-aspect-ratio=1/1 ! appsink name=sink sync=false max-buffers=8" :
    "filesrc name=src ! qtdemux ! aacparse ! avdec_aac ! audioconvert ! audioresample ! audio/x-raw,format=S16LE,rate=48000,channels=1,layout=interleaved ! appsink name=sink sync=false max-buffers=8";
  GstElement *p=gst_parse_launch(desc,&err);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(p),"src");
  GstElement *sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  GstBus *bus=gst_element_get_bus(p);
  gboolean ok=src&&sink&&bus;
  if(ok)g_object_set(src,"location",path,NULL);
  if(ok)ok=gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  GstClockTime previous=GST_CLOCK_TIME_NONE;
  guint samples=0;
  while(ok){
    GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),5*GST_SECOND);
    if(!s){ok=gst_app_sink_is_eos(GST_APP_SINK(sink));break;}
    GstBuffer *buf=gst_sample_get_buffer(s);
    const GstSegment *seg=gst_sample_get_segment(s);
    GstClockTime t=GST_CLOCK_TIME_NONE;
    if(buf&&seg&&seg->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(buf))
      t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
    if(!GST_CLOCK_TIME_IS_VALID(t)||t>C545D_SYNC_MAX_SECONDS*GST_SECOND||
       (GST_CLOCK_TIME_IS_VALID(previous)&&t<previous)||++samples>2000)ok=FALSE;
    if(ok&&video){
      GstVideoInfo vi;GstVideoFrame frame;
      if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))||
         GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_RGB||
         GST_VIDEO_INFO_WIDTH(&vi)!=16||GST_VIDEO_INFO_HEIGHT(&vi)!=4||
         !gst_video_frame_map(&frame,&vi,buf,GST_MAP_READ))ok=FALSE;
      else {
        const guint8 *pixels=GST_VIDEO_FRAME_PLANE_DATA(&frame,0);
        gint stride=GST_VIDEO_FRAME_PLANE_STRIDE(&frame,0);
        gboolean l=TRUE,r=TRUE;
        for(guint y=1;y<3;y++)for(guint x=2;x<6;x++)for(guint k=0;k<3;k++){
          if(pixels[y*stride+x*3+k]<180)l=FALSE;
          if(pixels[y*stride+(x+8)*3+k]<180)r=FALSE;
        }
        ok=mark(a,t,l,150*GST_MSECOND)&&mark(b,t,r,150*GST_MSECOND);
        gst_video_frame_unmap(&frame);
      }
    }else if(ok){
      GstMapInfo map;
      if(!gst_buffer_map(buf,&map,GST_MAP_READ))ok=FALSE;
      else{
        if(map.size%2)ok=FALSE;
        for(gsize i=0;ok&&i<map.size/2;i++){
          gint16 v=(gint16)GST_READ_UINT16_LE(map.data+i*2);
          GstClockTime at=t+gst_util_uint64_scale(i,GST_SECOND,48000);
          ok=mark(a,at,v>5000||v< -5000,150*GST_MSECOND);
        }
        gst_buffer_unmap(buf,&map);
      }
    }
    previous=t;gst_sample_unref(s);
  }
  if(bus){GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);if(m){ok=FALSE;gst_message_unref(m);}}
  gst_element_set_state(p,GST_STATE_NULL);
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);
  if(bus)gst_object_unref(bus);gst_object_unref(p);
  return ok&&samples>0&&a->n==N&&(!video||b->n==N);
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||argc!=2)return 2;
  gst_init(NULL,NULL);
  Marker l={0},r={0},a={0};
  if(!extract(argv[1],TRUE,&l,&r)||!extract(argv[1],FALSE,&a,NULL)){
    puts("C545D_SYNC_EXTRACT_FAIL");return 3;
  }
  for(guint i=0;i<N;i++){
    printf("C545D_SYNC_MARKER,index=%u,left_ns=%llu,right_ns=%llu,audio_ns=%llu\n",i,
      (unsigned long long)l.t[i],(unsigned long long)r.t[i],(unsigned long long)a.t[i]);
  }
  return 0;
}
