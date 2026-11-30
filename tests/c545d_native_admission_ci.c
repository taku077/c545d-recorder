/* Disposable runner only. Exercise real appsrc queue while downstream is
 * stalled, then release and verify exact delivery and EOS. No camera. */
#include "c545d_native_admission_ci.h"
#include <stdio.h>
typedef struct { gint entered,release,seen,bad; } Audit;
static GstPadProbeReturn stall(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Audit *a=data; GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  gint seq=g_atomic_int_add(&a->seen,1);
  gint64 end=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
  (void)pad;
  if(!b||GST_BUFFER_PTS(b)!=(guint64)seq*GST_MSECOND)g_atomic_int_set(&a->bad,1);
  if(seq==0){
    g_atomic_int_set(&a->entered,1);
    while(!g_atomic_int_get(&a->release)&&g_get_monotonic_time()<end)g_usleep(1000);
    if(!g_atomic_int_get(&a->release))g_atomic_int_set(&a->bad,1);
  }
  return GST_PAD_PROBE_OK;
}
static GstBuffer *make(guint seq,gsize size){
  GstBuffer *b=gst_buffer_new_allocate(NULL,size,NULL);
  if(b)GST_BUFFER_PTS(b)=(guint64)seq*GST_MSECOND;
  return b;
}
static gboolean wait_enter(Audit *a){
  gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while(!g_atomic_int_get(&a->entered)&&g_get_monotonic_time()<end)g_usleep(1000);
  return g_atomic_int_get(&a->entered)!=0;
}
static gboolean wait_empty(GstAppSrc *s){
  gint64 end=g_get_monotonic_time()+3*G_TIME_SPAN_SECOND;
  while(gst_app_src_get_current_level_buffers(s)&&g_get_monotonic_time()<end)g_usleep(1000);
  return gst_app_src_get_current_level_buffers(s)==0;
}
static gboolean submit(GstAppSrc *s,guint seq,gsize size,guint64 n,guint64 bytes,C545dAdmission expected){
  GstBuffer *b=make(seq,size); GstFlowReturn f=GST_FLOW_ERROR; C545dAdmission a;
  if(!b)return FALSE;
  a=c545d_admit(s,b,n,bytes,&f);
  if(a==C545D_FULL||a==C545D_INVALID)gst_buffer_unref(b);
  return a==expected&&(a!=C545D_PUSHED||f==GST_FLOW_OK);
}
static gboolean run(guint64 max_buffers,guint64 max_bytes,guint fill){
  GError *err=NULL; Audit a={0}; gboolean ok=FALSE;
  GstElement *p=gst_parse_launch("appsrc name=src is-live=true format=time block=false max-buffers=8 max-bytes=0 max-time=0 ! fakesink name=sink sync=false async=false",&err);
  GstElement *src=NULL,*sink=NULL; GstPad *pad=NULL; GstBus *bus=NULL; GstMessage *msg=NULL;
  GstBuffer *pending=NULL; GstFlowReturn flow=GST_FLOW_ERROR; C545dAdmission result;
  if(err||!p)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"src");sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  if(!src||!sink)goto done;
  pad=gst_element_get_static_pad(sink,"sink");bus=gst_element_get_bus(p);
  if(!pad||!bus)goto done;
  gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,stall,&a,NULL);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  if(!submit(GST_APP_SRC(src),0,128,max_buffers,max_bytes,C545D_PUSHED)||!wait_enter(&a))goto done;
  for(guint i=1;i<=fill;i++)
    if(!submit(GST_APP_SRC(src),i,128,max_buffers,max_bytes,C545D_PUSHED))goto done;
  if(gst_app_src_get_current_level_buffers(GST_APP_SRC(src))!=fill||
     gst_app_src_get_current_level_bytes(GST_APP_SRC(src))!=128*fill)goto done;
  if(!submit(GST_APP_SRC(src),99,(gsize)max_bytes+1,max_buffers,max_bytes,C545D_INVALID))goto done;
  pending=make(fill+1,128);if(!pending)goto done;
  result=c545d_admit(GST_APP_SRC(src),pending,max_buffers,max_bytes,&flow);
  if(result==C545D_PUSHED||result==C545D_FLOW_ERROR)pending=NULL;
  if(result!=C545D_FULL||gst_app_src_get_current_level_buffers(GST_APP_SRC(src))!=fill)goto done;
  g_atomic_int_set(&a.release,1);
  if(!wait_empty(GST_APP_SRC(src)))goto done;
  result=c545d_admit(GST_APP_SRC(src),pending,max_buffers,max_bytes,&flow);
  if(result==C545D_PUSHED||result==C545D_FLOW_ERROR)pending=NULL;
  if(result!=C545D_PUSHED||gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  ok=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS&&
    g_atomic_int_get(&a.seen)==(gint)fill+2&&!g_atomic_int_get(&a.bad);
done:
  g_atomic_int_set(&a.release,1);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(pending)gst_buffer_unref(pending);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(pad)gst_object_unref(pad);
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);if(p)gst_object_unref(p);
  if(err)g_error_free(err);return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);
  gboolean ok=run(8,8192,8)&&run(8,384,3);
  gst_deinit();
  if(!ok)return 3;
  puts("C545D_NATIVE_ADMISSION_PASS,arms=2,buffer_limit=8,byte_limit=384,retry=2,eos=2,real_camera=0,production_integrated=0");
  return 0;
}
