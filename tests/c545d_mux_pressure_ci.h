/* Hosted mux comparison only. Poll queue occupancy on an observer thread,
 * count pad progress without logging on streaming threads, and serialize
 * the fixed-size trace after the graph has stopped. */
#ifndef C545D_MUX_PRESSURE_CI_H
#define C545D_MUX_PRESSURE_CI_H
#include <glib/gstdio.h>
#include <stdio.h>

enum { PRESSURE_STAGES=23, PRESSURE_SAMPLES=6400, PRESSURE_INTERVAL_US=25000,
       PRESSURE_REASONS=12 };
typedef struct {
  const gchar *name;
  GstElement *element;
  GstPad *pad[2];
  gulong probe[2],overrun;
  gint count[2];
  gint64 first_overrun;
  gboolean queue;
} PressureStage;
typedef struct {
  gint64 at;
  guint64 buffers,bytes,time,limit_buffers,limit_bytes,limit_time;
  gint count[2];
} PressureReading;
static struct {
  PressureStage stages[PRESSURE_STAGES];
  PressureReading samples[PRESSURE_SAMPLES][PRESSURE_STAGES];
  guint rows,used;
  gboolean overflow,missing;
  gint stop;
  gint64 origin,event[PRESSURE_REASONS];
  GMutex events_lock;
  gint64 span_begin[13],span_end[13];
  GThread *thread;
  PressureStage *appsink[3];
} pressure;

static void pressure_event(guint kind){
  gint64 at=g_get_monotonic_time();
  g_mutex_lock(&pressure.events_lock);
  if(!pressure.event[kind])pressure.event[kind]=at;
  g_mutex_unlock(&pressure.events_lock);
}
static GstPadProbeReturn pressure_count(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;
  guint type=GST_PAD_PROBE_INFO_TYPE(info);
  guint n=type&GST_PAD_PROBE_TYPE_BUFFER_LIST?
    gst_buffer_list_length(GST_PAD_PROBE_INFO_BUFFER_LIST(info)):1;
  g_atomic_int_add((gint *)data,(gint)n);
  return GST_PAD_PROBE_OK;
}
static void pressure_overrun(GstElement *queue,gpointer data){
  (void)queue;PressureStage *s=data;
  gint64 at=g_get_monotonic_time();
  g_mutex_lock(&pressure.events_lock);
  if(!s->first_overrun)s->first_overrun=at;
  g_mutex_unlock(&pressure.events_lock);
}
static void pressure_bind(const gchar *name,GstElement *element,gboolean queue,
                          const gchar *first,const gchar *second){
  if(!element||pressure.used==PRESSURE_STAGES){pressure.missing=TRUE;return;}
  PressureStage *s=&pressure.stages[pressure.used++];
  s->name=name;s->element=gst_object_ref(element);s->queue=queue;
  const gchar *names[2]={first,second};
  for(guint k=0;k<2;k++)if(names[k]){
    s->pad[k]=gst_element_get_static_pad(element,names[k]);
    if(s->pad[k])s->probe[k]=gst_pad_add_probe(s->pad[k],
      GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,pressure_count,&s->count[k],NULL);
    if(!s->probe[k])pressure.missing=TRUE;
  }
  if(queue&&g_signal_lookup("overrun",G_OBJECT_TYPE(element)))
    s->overrun=g_signal_connect(element,"overrun",G_CALLBACK(pressure_overrun),s);
}
static void pressure_named(GstElement *graph,const gchar *element,const gchar *label,
                           gboolean queue,const gchar *first,const gchar *second){
  GstElement *e=gst_bin_get_by_name(GST_BIN(graph),element);
  pressure_bind(label,e,queue,first,second);
  if(e)gst_object_unref(e);
}
static void pressure_split_queue(GstElement *split,const gchar *name,const gchar *label){
  GstPad *ghost=split?gst_element_get_static_pad(split,name):NULL;
  GstPad *target=ghost&&GST_IS_GHOST_PAD(ghost)?gst_ghost_pad_get_target(GST_GHOST_PAD(ghost)):NULL;
  GstElement *element=target?gst_pad_get_parent_element(target):NULL;
  pressure_bind(label,element,TRUE,"sink","src");
  if(element)gst_object_unref(element);
  if(target)gst_object_unref(target);
  if(ghost)gst_object_unref(ghost);
}
static guint64 pressure_level(GstElement *e,const gchar *property){
  GParamSpec *spec=g_object_class_find_property(G_OBJECT_GET_CLASS(e),property);
  if(!spec)return 0;
  GValue value=G_VALUE_INIT;
  g_value_init(&value,G_PARAM_SPEC_VALUE_TYPE(spec));
  g_object_get_property(G_OBJECT(e),property,&value);
  guint64 n=G_VALUE_HOLDS_UINT64(&value)?g_value_get_uint64(&value):
    G_VALUE_HOLDS_UINT(&value)?g_value_get_uint(&value):0;
  g_value_unset(&value);
  return n;
}
/* Only the serialized worker records these scoped call durations. */
static void pressure_span(guint kind,gint64 begin){
  gint64 end=g_get_monotonic_time();
  if(end-begin>pressure.span_end[kind]-pressure.span_begin[kind]){
    pressure.span_begin[kind]=begin;
    pressure.span_end[kind]=end;
  }
}
static void pressure_pulled(guint track){
  if(pressure.appsink[track])g_atomic_int_inc(&pressure.appsink[track]->count[1]);
}
static gpointer pressure_sample(gpointer unused){
  (void)unused;
  while(!g_atomic_int_get(&pressure.stop)){
    if(pressure.rows==PRESSURE_SAMPLES){pressure.overflow=TRUE;break;}
    for(guint k=0;k<pressure.used;k++){
      PressureStage *s=&pressure.stages[k];
      PressureReading *r=&pressure.samples[pressure.rows][k];
      r->at=g_get_monotonic_time();
      if(s->queue){
        GstElement *e=s->element;
        r->buffers=pressure_level(e,"current-level-buffers");
        r->bytes=pressure_level(e,"current-level-bytes");
        r->time=pressure_level(e,"current-level-time");
        r->limit_buffers=pressure_level(e,"max-buffers");
        r->limit_bytes=pressure_level(e,"max-bytes");
        r->limit_time=pressure_level(e,"max-time");
        if(!g_object_class_find_property(G_OBJECT_GET_CLASS(e),"max-buffers")){
          r->limit_buffers=pressure_level(e,"max-size-buffers");
          r->limit_bytes=pressure_level(e,"max-size-bytes");
          r->limit_time=pressure_level(e,"max-size-time");
        }
      }
      for(guint i=0;i<2;i++)r->count[i]=g_atomic_int_get(&s->count[i]);
    }
    pressure.rows++;
    g_usleep(PRESSURE_INTERVAL_US);
  }
  return NULL;
}
static void pressure_start(GstElement *in,GstElement *out,GstElement *split){
  pressure_named(in,"ingress0","rtp_ingress_l",TRUE,"sink","src");
  pressure_named(in,"ingress1","rtp_ingress_r",TRUE,"sink","src");
  pressure_named(in,"ingress2","rtp_ingress_a",TRUE,"sink","src");
  /* Existing named receiver stages: symmetric counts distinguish RTP input,
   * AU assembly, parser and decoder delivery before the raw appsink.
   * Count only; no buffer ownership or admission change. */
  pressure_named(in,"vd0","depay_l",FALSE,"sink","src");
  pressure_named(in,"vd1","depay_r",FALSE,"sink","src");
  pressure_named(in,"vp0","parser_l",FALSE,"sink","src");
  pressure_named(in,"vp1","parser_r",FALSE,"sink","src");
  pressure_named(in,"vc0","decoder_l",FALSE,"sink","src");
  pressure_named(in,"vc1","decoder_r",FALSE,"sink","src");
  const gchar *sinks[3]={"v0","v1","a"},*labels[3]={"appsink_l","appsink_r","appsink_a"};
  for(guint k=0;k<3;k++){
    guint i=pressure.used;
    pressure_named(in,sinks[k],labels[k],TRUE,"sink",NULL);
    if(pressure.used>i)pressure.appsink[k]=&pressure.stages[i];
  }
  pressure_named(out,"o0","appsrc_l",TRUE,NULL,"src");
  pressure_named(out,"o1","appsrc_r",TRUE,NULL,"src");
  pressure_named(out,"o2","appsrc_a",TRUE,NULL,"src");
  pressure_named(out,"pressure_encode_queue","composite_queue",TRUE,"sink","src");
  pressure_named(out,"enc","h264_encoder",FALSE,"sink","src");
  pressure_named(out,"aac","aac_encoder",FALSE,"sink","src");
  pressure_split_queue(split,"video","split_queue_v");
  pressure_split_queue(split,"audio_0","split_queue_a");
  pressure.origin=g_get_monotonic_time();
  pressure.thread=g_thread_new("mux-pressure",pressure_sample,NULL);
}
static gboolean pressure_finish(const gchar *directory){
  g_atomic_int_set(&pressure.stop,1);
  if(pressure.thread)g_thread_join(pressure.thread);
  for(guint k=0;k<pressure.used;k++){
    PressureStage *s=&pressure.stages[k];
    for(guint i=0;i<2;i++)if(s->pad[i]){
      if(s->probe[i])gst_pad_remove_probe(s->pad[i],s->probe[i]);
      gst_object_unref(s->pad[i]);
    }
    if(s->overrun)g_signal_handler_disconnect(s->element,s->overrun);
    gst_object_unref(s->element);
  }
  gchar *path=g_build_filename(directory,"pressure.csv",NULL);
  FILE *file=g_fopen(path,"wb");g_free(path);
  if(!file)return FALSE;
  g_mutex_lock(&pressure.events_lock);
  fprintf(file,"meta,%lld,%u,%u,%u,%u\n",(long long)pressure.origin,pressure.rows,pressure.used,
          pressure.overflow?1u:0u,pressure.missing?1u:0u);
  for(guint k=0;k<PRESSURE_REASONS;k++)
    fprintf(file,"event,%u,%lld\n",k,(long long)pressure.event[k]);
  for(guint k=0;k<G_N_ELEMENTS(pressure.span_begin);k++)
    fprintf(file,"span,%u,%lld,%lld\n",k,(long long)pressure.span_begin[k],(long long)pressure.span_end[k]);
  for(guint k=0;k<pressure.used;k++)
    fprintf(file,"overrun,%s,%lld\n",pressure.stages[k].name,(long long)pressure.stages[k].first_overrun);
  g_mutex_unlock(&pressure.events_lock);
  for(guint i=0;i<pressure.rows;i++)for(guint k=0;k<pressure.used;k++){
    const PressureReading *r=&pressure.samples[i][k];
    fprintf(file,"sample,%u,%s,%lld,%llu,%llu,%llu,%llu,%llu,%llu,%d,%d\n",
      i,pressure.stages[k].name,(long long)r->at,
      (unsigned long long)r->buffers,(unsigned long long)r->bytes,(unsigned long long)r->time,
      (unsigned long long)r->limit_buffers,(unsigned long long)r->limit_bytes,
      (unsigned long long)r->limit_time,r->count[0],r->count[1]);
  }
  gboolean ok=!ferror(file);
  if(fclose(file)!=0)ok=FALSE;
  return ok;
}
#endif
