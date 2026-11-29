/* Hosted CI only: read-only tracing of synthetic raw video markers.
 * No pipeline mutation, no buffer contents, URLs or credentials logged. */
#include <gst/gst.h>
#include <gst/video/video.h>
#include <stdio.h>
#include <string.h>
#define PACKAGE "c545dsynctrace"
typedef struct { GstTracer parent; gint rows; } SyncTrace;
typedef struct { GstTracerClass parent_class; } SyncTraceClass;
G_DEFINE_TYPE(SyncTrace,sync_trace,GST_TYPE_TRACER)

static gboolean safe_name(const gchar *s){
  if(!s||!*s||strlen(s)>64)return FALSE;
  for(;*s;s++)if(!g_ascii_isalnum(*s)&&*s!='_'&&*s!='-')return FALSE;
  return TRUE;
}
static gboolean factory_is(GstElement *e,const gchar *name){
  GstElementFactory *f=e?gst_element_get_factory(e):NULL;
  return f&&g_strcmp0(GST_OBJECT_NAME(f),name)==0;
}
static guint bright(const GstVideoFrame *f,guint half,guint part){
  guint w=GST_VIDEO_FRAME_COMP_WIDTH(f,0),h=GST_VIDEO_FRAME_COMP_HEIGHT(f,0);
  const guint8 *base=GST_VIDEO_FRAME_COMP_DATA(f,0);
  gint stride=GST_VIDEO_FRAME_COMP_STRIDE(f,0);
  if(w<16||h<4||!base||stride<=0)return 2;
  guint start=half?part*w/2:0,span=half?w/2:w;
  for(guint y=1;y<=3;y++)for(guint x=1;x<=3;x++)
    if(base[(h*y/4)*stride+start+span*x/4]<180)return 0;
  return 1;
}
static void observe(SyncTrace *self,guint64 clock_ts,GstPad *pad,GstBuffer *buf){
  (void)clock_ts;
  if(g_atomic_int_get(&self->rows)>=8000)return;
  GstPad *peer=gst_pad_get_peer(pad);
  GstElement *src=gst_pad_get_parent_element(pad);
  GstElement *dst=peer?gst_pad_get_parent_element(peer):NULL;
  const gchar *stage=NULL,*name=NULL,*port=NULL;
  gboolean mixed=FALSE;
  if(factory_is(src,"videorate")){
    stage="rate_out";name=GST_OBJECT_NAME(src);port=GST_OBJECT_NAME(pad);
  }else if(factory_is(dst,"videorate")){
    stage="rate_in";name=GST_OBJECT_NAME(dst);port=GST_OBJECT_NAME(peer);
  }else if(factory_is(dst,"compositor")){
    stage="mix_in";name=GST_OBJECT_NAME(dst);port=GST_OBJECT_NAME(peer);
  }else if(factory_is(src,"compositor")){
    stage="mix_out";name=GST_OBJECT_NAME(src);port=GST_OBJECT_NAME(pad);mixed=TRUE;
  }
  if(stage&&safe_name(name)&&safe_name(port)){
    GstCaps *caps=gst_pad_get_current_caps(pad);
    GstEvent *ev=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
    GstVideoInfo vi;GstVideoFrame vf;
    GstClockTime t=GST_CLOCK_TIME_NONE;
    const GstSegment *seg=NULL;
    if(ev)gst_event_parse_segment(ev,&seg);
    if(seg&&seg->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(buf))
      t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
    if(caps&&GST_CLOCK_TIME_IS_VALID(t)&&t<=30*GST_SECOND&&
       gst_video_info_from_caps(&vi,caps)&&
       (GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420||
        GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_NV12||
        GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_YV12)&&
       gst_video_frame_map(&vf,&vi,buf,GST_MAP_READ)){
      guint l=bright(&vf,mixed,0),r=mixed?bright(&vf,TRUE,1):2;
      gst_video_frame_unmap(&vf);
      if(g_atomic_int_add(&self->rows,1)<8000){
        g_print("C545D_SYNC_TRACE,stage=%s,element=%s,pad=%s,pts_ns=%" G_GUINT64_FORMAT
                ",running_ns=%" G_GUINT64_FORMAT ",left=%u,right=%u\n",
                stage,name,port,GST_BUFFER_PTS(buf),t,l,r);
      }
    }
    if(ev)gst_event_unref(ev);
    if(caps)gst_caps_unref(caps);
  }
  if(src)gst_object_unref(src);
  if(dst)gst_object_unref(dst);
  if(peer)gst_object_unref(peer);
}
static void sync_trace_class_init(SyncTraceClass *klass){(void)klass;}
static void sync_trace_init(SyncTrace *self){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return;
  gst_tracing_register_hook(GST_TRACER(self),"pad-push-pre",G_CALLBACK(observe));
}
static gboolean plugin_init(GstPlugin *p){
  return gst_tracer_register(p,"c545dsynctrace",sync_trace_get_type());
}
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR,GST_VERSION_MINOR,c545dsynctrace,
  "CI-only synthetic video timing trace",plugin_init,"1.0","LGPL",PACKAGE,"https://gstreamer.freedesktop.org/")
