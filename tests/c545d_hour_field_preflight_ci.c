/* Hosted Windows CI: short stock SDK test of the exact splitmux fields used
 * by the real-hour controller. No RTSP, registry mutation or GLib rebuild.
 * Run in a fresh runner-owned directory. No media upload. */
#include <windows.h>
#include <gst/gst.h>
#include <stdio.h>
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(&argc,&argv);
  GError *error=NULL;
  GstElement *p=gst_parse_launch(
    "videotestsrc num-buffers=150 ! video/x-raw,width=320,height=180,framerate=15/1 "
    "! x264enc speed-preset=ultrafast key-int-max=30 tune=zerolatency "
    "! h264parse ! splitmuxsink name=mux location=fixture_%02d.mp4 "
    "max-size-time=4000000000 max-size-bytes=0 async-finalize=false send-keyframe-requests=true",&error);
  if(!p||error){if(p)gst_object_unref(p);g_clear_error(&error);return 3;}
  GstBus *bus=gst_element_get_bus(p);
  guint count=0;gboolean eos=FALSE,ok=TRUE;
  guint64 prior_end=0;
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)ok=FALSE;
  gint64 deadline=g_get_monotonic_time()+30*G_TIME_SPAN_SECOND;
  while(ok&&!eos&&g_get_monotonic_time()<deadline){
    GstMessage *m=gst_bus_timed_pop(bus,100*GST_MSECOND);
    if(!m)continue;
    if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR)ok=FALSE;
    else if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS)eos=TRUE;
    else if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ELEMENT){
      const GstStructure *s=gst_message_get_structure(m);
      if(s&&gst_structure_has_name(s,"splitmuxsink-fragment-closed")){
        guint id=0;guint64 run=0,dur=0,off=0;
        if(!gst_structure_get_uint(s,"fragment-id",&id)||
           !gst_structure_get_uint64(s,"running-time",&run)||!GST_CLOCK_TIME_IS_VALID(run)||
           !gst_structure_get_uint64(s,"fragment-duration",&dur)||!GST_CLOCK_TIME_IS_VALID(dur)||
           !gst_structure_get_uint64(s,"fragment-offset",&off)||!GST_CLOCK_TIME_IS_VALID(off)||
           id!=count||dur==0||off>G_MAXUINT64-dur||count>=3)ok=FALSE;
        else{
          guint64 gap=off>=prior_end?off-prior_end:prior_end-off;
          if((count>0&&gap>2*GST_SECOND)||(count<2&&(dur<3*GST_SECOND||dur>5*GST_SECOND)))ok=FALSE;
          prior_end=off+dur;count++;
          printf("C545D_HOUR_FIELD_FIXTURE,ordinal=%u,id=%u,running_ns=%llu,duration_ns=%llu,offset_ns=%llu\n",
            count,id,(unsigned long long)run,(unsigned long long)dur,(unsigned long long)off);
        }
      }
    }
    gst_message_unref(m);
  }
  gst_element_set_state(p,GST_STATE_NULL);
  gst_object_unref(bus);gst_object_unref(p);
  if(!ok||!eos||count!=3)return 4;
  puts("C545D_HOUR_FIELD_FIXTURE_PASS,fragments=3,eos=1,stock_sdk=1");
  fflush(stdout);return 0;
}
