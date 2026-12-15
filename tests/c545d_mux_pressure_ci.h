/* Hosted mux comparison only. Poll queue occupancy on an observer thread,
 * count pad progress without logging on streaming threads, and serialize
 * the fixed-size trace after the graph has stopped. */
#ifndef C545D_MUX_PRESSURE_CI_H
#define C545D_MUX_PRESSURE_CI_H
#include <glib/gstdio.h>
#include <stdio.h>
#include <windows.h>

enum { PRESSURE_STAGES=23, PRESSURE_SAMPLES=6400, PRESSURE_INTERVAL_US=25000,
       PRESSURE_REASONS=12 };
enum { ENCODED_PADS=10, ENCODED_ROWS=2048 };
typedef struct {
  gint64 at;
  guint64 pts,dts,duration,prun,drun,start,base,offset;
  gint psign,dsign;
  guint segment,flags,delta;
} EncodedRow;
typedef struct {
  const gchar *name;
  guint side,used,segment;
  gboolean overflow;
  GstSegment seg;
  gulong probe;
  EncodedRow rows[ENCODED_ROWS];
} EncodedPad;
static EncodedPad encoded[ENCODED_PADS];
static guint encoded_used;
typedef struct {
  const gchar *name;
  GstElement *element;
  GstPad *pad[2];
  gulong probe[2],overrun,event_probe[2];
  guint event_pad[2];
  EncodedPad *encoded[2];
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


/* Selective core-hook observer, registered before graph creation.
 * Fixed in-memory census, no live logging or changes to hook arguments. */
#include <gst/gsttracer.h>
enum { BOUND_CALL_ROWS=65536, BOUND_CALL_THREADS=64 };
typedef struct { gint64 at; guint64 hook_ns; guint pad,thread,kind,post; gint value; } BoundCall;
static struct {
  GMutex lock;
  gint active;
  gboolean enabled,overflow;
  guint used,threads;
  DWORD thread_ids[BOUND_CALL_THREADS];
  BoundCall rows[BOUND_CALL_ROWS];
} bound_calls;
typedef struct { GstTracer parent; } C545dBoundTracer;
typedef struct { GstTracerClass parent; } C545dBoundTracerClass;
G_DEFINE_TYPE(C545dBoundTracer,c545d_bound_tracer,GST_TYPE_TRACER)
static void c545d_bound_tracer_class_init(C545dBoundTracerClass *klass){(void)klass;}
static void c545d_bound_tracer_init(C545dBoundTracer *self){(void)self;}
static void bound_record(guint64 ns,GstPad *pad,guint kind,guint post,gint value){
  if(!g_atomic_int_get(&bound_calls.active))return;
  guint id=0;
  for(guint k=0;k<pressure.used&&!id;k++)
    for(guint i=0;i<2;i++)if(pressure.stages[k].pad[i]==pad){id=2*k+i+1;break;}
  if(!id)return;
  gint64 at=g_get_monotonic_time();
  DWORD thread=GetCurrentThreadId();
  g_mutex_lock(&bound_calls.lock);
  if(g_atomic_int_get(&bound_calls.active)){
    guint n=0;
    while(n<bound_calls.threads&&bound_calls.thread_ids[n]!=thread)n++;
    if(n==BOUND_CALL_THREADS||bound_calls.used==BOUND_CALL_ROWS)bound_calls.overflow=TRUE;
    else{
      if(n==bound_calls.threads)bound_calls.thread_ids[bound_calls.threads++]=thread;
      bound_calls.rows[bound_calls.used++]=(BoundCall){at,ns,id,n+1,kind,post,value};
    }
  }
  g_mutex_unlock(&bound_calls.lock);
}
#define C545D_BOUND_DATA(name,number,ctype) \
static void bound_##name##_pre(GstTracer *t,guint64 ns,GstPad *p,ctype *b){ \
  (void)t;(void)b;bound_record(ns,p,number,0,0); } \
static void bound_##name##_post(GstTracer *t,guint64 ns,GstPad *p,GstFlowReturn r){ \
  (void)t;bound_record(ns,p,number,1,(gint)r); }
C545D_BOUND_DATA(push,1,GstBuffer)
C545D_BOUND_DATA(chain,2,GstBuffer)
C545D_BOUND_DATA(push_list,3,GstBufferList)
C545D_BOUND_DATA(chain_list,4,GstBufferList)
#undef C545D_BOUND_DATA
static void bound_push_event_pre(GstTracer *t,guint64 ns,GstPad *p,GstEvent *e){
  (void)t;bound_record(ns,p,5,0,(gint)GST_EVENT_TYPE(e));}
static void bound_push_event_post(GstTracer *t,guint64 ns,GstPad *p,gboolean r){
  (void)t;bound_record(ns,p,5,1,(gint)r);}
static void bound_send_event_pre(GstTracer *t,guint64 ns,GstPad *p,GstEvent *e){
  (void)t;bound_record(ns,p,6,0,(gint)GST_EVENT_TYPE(e));}
static void bound_send_event_post(GstTracer *t,guint64 ns,GstPad *p,GstFlowReturn r){
  (void)t;bound_record(ns,p,6,1,(gint)r);}
static void bound_register(void){
  bound_calls.enabled=TRUE;
  GstTracer *t=g_object_new(c545d_bound_tracer_get_type(),NULL);
  gst_object_ref_sink(t);
#define C545D_BOUND_HOOK(name,suffix) \
  gst_tracing_register_hook(t,"pad-" suffix "-pre",G_CALLBACK(bound_##name##_pre)); \
  gst_tracing_register_hook(t,"pad-" suffix "-post",G_CALLBACK(bound_##name##_post));
  C545D_BOUND_HOOK(push,"push")
  C545D_BOUND_HOOK(chain,"chain")
  C545D_BOUND_HOOK(push_list,"push-list")
  C545D_BOUND_HOOK(chain_list,"chain-list")
  C545D_BOUND_HOOK(push_event,"push-event")
  C545D_BOUND_HOOK(send_event,"send-event")
#undef C545D_BOUND_HOOK
  gst_object_unref(t);
}
/* Freeze before dropping pressure pad refs; late callbacks compare only
 * pointer identities and recheck active under the mutex. */
static gboolean bound_finish(const gchar *directory){
  if(!bound_calls.enabled)return TRUE;
  g_mutex_lock(&bound_calls.lock);
  g_atomic_int_set(&bound_calls.active,0);
  g_mutex_unlock(&bound_calls.lock);
  gchar *path=g_build_filename(directory,"bounded-calls.tsv",NULL);
  FILE *f=g_fopen(path,"wb");g_free(path);if(!f)return FALSE;
  fprintf(f,"meta\t%lld\t%lld\t%lld\t%u\t%u\t%u\n",
    (long long)pressure.origin,(long long)pressure.event[0],(long long)pressure.event[3],
    bound_calls.used,bound_calls.threads,bound_calls.overflow?1u:0u);
  for(guint k=0;k<pressure.used;k++)for(guint i=0;i<2;i++)if(pressure.stages[k].pad[i])
    fprintf(f,"pad\t%u\t%s\t%u\n",2*k+i+1,pressure.stages[k].name,i);
  for(guint i=0;i<bound_calls.used;i++){
    const BoundCall *r=&bound_calls.rows[i];
    fprintf(f,"row\t%lld\t%llu\t%u\t%u\t%u\t%u\t%d\n",
      (long long)r->at,(unsigned long long)r->hook_ns,r->pad,r->thread,r->kind,r->post,r->value);
  }
  gboolean ok=!ferror(f);if(fclose(f)!=0)ok=FALSE;
  return ok&&!bound_calls.overflow&&bound_calls.used>0;
}

/* Bounded video receiver control-event census. Observe actual pad
 * passages, not event completion, lock ownership, or packet loss.
 * Static storage survives abnormal graph cleanup; the lock protects
 * concurrent upstream/downstream callbacks and the final snapshot.
 * No live logging, media changes or event interception. */
enum { RX_EVENT_PADS=12, RX_EVENT_ROWS=4096 };
typedef struct {
  gint64 at;
  guint pad,kind,upstream,seq;
} RxEventRow;
static struct {
  GMutex lock;
  RxEventRow rows[RX_EVENT_ROWS];
  guint used,attached;
  gboolean overflow;
} rx_events;
static GstPadProbeReturn rx_event_observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;
  GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
  if(!e)return GST_PAD_PROBE_OK;
  guint kind=0;
  const GstStructure *s=gst_event_get_structure(e);
  if(s&&gst_structure_has_name(s,"GstForceKeyUnit"))kind=1;
  else if(s&&gst_structure_has_name(s,"GstRTPPacketLost"))kind=2;
  else if(GST_EVENT_TYPE(e)==GST_EVENT_GAP)kind=3;
  else if(GST_EVENT_TYPE(e)==GST_EVENT_FLUSH_START)kind=4;
  else if(GST_EVENT_TYPE(e)==GST_EVENT_FLUSH_STOP)kind=5;
  else if(GST_EVENT_TYPE(e)==GST_EVENT_EOS)kind=6;
  if(kind){
    g_mutex_lock(&rx_events.lock);
    if(rx_events.used==RX_EVENT_ROWS)rx_events.overflow=TRUE;
    else rx_events.rows[rx_events.used++]=(RxEventRow){
      g_get_monotonic_time(),GPOINTER_TO_UINT(data),kind,
      !!(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_EVENT_UPSTREAM),
      gst_event_get_seqnum(e)};
    g_mutex_unlock(&rx_events.lock);
  }
  return GST_PAD_PROBE_OK;
}
static guint rx_event_base(const gchar *name){
  const gchar *names[]={"rtp_ingress_l","rtp_ingress_r","depay_l","depay_r","parser_l","parser_r"};
  for(guint i=0;i<G_N_ELEMENTS(names);i++)if(!g_strcmp0(name,names[i]))return 1+2*i;
  return 0;
}
static gboolean rx_event_finish(const gchar *directory){
  gchar *path=g_build_filename(directory,"rx-events.tsv",NULL);
  FILE *f=g_fopen(path,"wb");g_free(path);
  if(!f)return FALSE;
  /* No callbacks remain on the normal path. Copy under lock even on
   * abnormal cleanup; report overflow, never silently truncate. */
  RxEventRow *copy=g_new(RxEventRow,RX_EVENT_ROWS);
  g_mutex_lock(&rx_events.lock);
  guint used=rx_events.used,attached=rx_events.attached;
  gboolean overflow=rx_events.overflow;
  memcpy(copy,rx_events.rows,used*sizeof *copy);
  g_mutex_unlock(&rx_events.lock);
  fprintf(f,"meta\t%lld\t%lld\t%lld\t%u\t%u\t%u\n",(long long)pressure.origin,
    (long long)pressure.event[0],(long long)pressure.event[3],attached,used,overflow?1u:0u);
  for(guint i=0;i<used;i++){
    const RxEventRow *e=&copy[i];
    fprintf(f,"row\t%u\t%lld\t%u\t%u\t%u\t%u\n",i,(long long)e->at,
      e->pad,e->kind,e->upstream,e->seq);
  }
  g_free(copy);
  gboolean ok=!ferror(f);if(fclose(f)!=0)ok=FALSE;
  return ok&&attached==RX_EVENT_PADS&&!overflow;
}

/* Serialized owner only. No live output or media operations. CPU time
 * is the thread's cumulative kernel+user accounting, not a scheduler trace. */
enum { OWNER_PHASES=43, OWNER_SLOW_CAP=2048, OWNER_SLOW_US=20000 };
typedef struct {
  guint phase;
  guint64 loop,cpu_100ns;
  gint64 begin,end;
  gboolean cpu_valid;
} OwnerSpan;
static struct {
  OwnerSpan slow[OWNER_SLOW_CAP];
  guint used,phase;
  guint64 loop,count[OWNER_PHASES];
  gint64 last,max_us[OWNER_PHASES];
  guint64 cpu;
  gboolean valid,overflow,clock_bad;
} owner_trace;
static gboolean owner_cpu(guint64 *cpu){
  FILETIME create,exit,kernel,user;
  if(!GetThreadTimes(GetCurrentThread(),&create,&exit,&kernel,&user))return FALSE;
  *cpu=(((guint64)kernel.dwHighDateTime<<32)|kernel.dwLowDateTime)+
       (((guint64)user.dwHighDateTime<<32)|user.dwLowDateTime);
  return TRUE;
}
static void pressure_owner_mark(guint phase){
  gint64 at=g_get_monotonic_time();
  guint64 cpu=0;gboolean valid=owner_cpu(&cpu);
  if(owner_trace.last){
    if(at<owner_trace.last)owner_trace.clock_bad=TRUE;
    else{
      gint64 elapsed=at-owner_trace.last;
      guint previous=owner_trace.phase;
      owner_trace.count[previous]++;
      if(elapsed>owner_trace.max_us[previous])owner_trace.max_us[previous]=elapsed;
      if(elapsed>=OWNER_SLOW_US){
        if(owner_trace.used==OWNER_SLOW_CAP)owner_trace.overflow=TRUE;
        else{
          gboolean cv=valid&&owner_trace.valid&&cpu>=owner_trace.cpu;
          owner_trace.slow[owner_trace.used++]=(OwnerSpan){previous,owner_trace.loop,
            cv?cpu-owner_trace.cpu:0,owner_trace.last,at,cv};
        }
      }
    }
  }
  if(phase==0)owner_trace.loop++;
  owner_trace.last=at;owner_trace.phase=phase;
  owner_trace.cpu=cpu;owner_trace.valid=valid;
}
/* Called only within the hosted owner's active trace. Unit bus controls
 * and terminal message processing outside that trace remain unobserved. */
static void pressure_owner_subphase(guint phase){
  if(owner_trace.last)pressure_owner_mark(phase);
}
static void pressure_owner_stop(void){
  pressure_owner_mark(29);
  owner_trace.last=0;
}
static gboolean owner_finish(const gchar *directory){
  gchar *path=g_build_filename(directory,"owner.tsv",NULL);
  FILE *f=g_fopen(path,"wb");g_free(path);
  if(!f)return FALSE;
  fprintf(f,"meta\t%lld\t%lld\t%lld\t%llu\t%u\t%u\t%u\n",
    (long long)pressure.origin,(long long)pressure.event[0],(long long)pressure.event[3],
    (unsigned long long)owner_trace.loop,owner_trace.used,
    owner_trace.overflow?1u:0u,owner_trace.clock_bad?1u:0u);
  for(guint k=0;k<OWNER_PHASES;k++)
    fprintf(f,"phase\t%u\t%llu\t%lld\n",k,(unsigned long long)owner_trace.count[k],
      (long long)owner_trace.max_us[k]);
  for(guint i=0;i<owner_trace.used;i++){
    const OwnerSpan *r=&owner_trace.slow[i];
    fprintf(f,"slow\t%u\t%llu\t%lld\t%lld\t%u\t%llu\n",r->phase,
      (unsigned long long)r->loop,(long long)r->begin,(long long)r->end,
      r->cpu_valid?1u:0u,(unsigned long long)r->cpu_100ns);
  }
  gboolean ok=!ferror(f);
  if(fclose(f)!=0)ok=FALSE;
  return ok&&!owner_trace.overflow&&!owner_trace.clock_bad&&owner_trace.loop>0;
}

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
/* Each selected pad has a separate bounded trace. SEGMENT and media
 * are serialized on that pad; no sample ownership or live logging. */
static void encoded_buffer(EncodedPad *p,GstBuffer *b){
  if(p->used==ENCODED_ROWS){p->overflow=TRUE;return;}
  EncodedRow *r=&p->rows[p->used++];
  r->at=g_get_monotonic_time();
  r->pts=GST_BUFFER_PTS(b);r->dts=GST_BUFFER_DTS(b);
  r->duration=GST_BUFFER_DURATION(b);r->flags=GST_BUFFER_FLAGS(b);
  r->delta=GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DELTA_UNIT)?1u:0u;
  r->segment=p->segment;r->start=p->seg.start;r->base=p->seg.base;
  r->offset=p->seg.offset;
  if(p->segment&&p->seg.format==GST_FORMAT_TIME){
    if(GST_CLOCK_TIME_IS_VALID(r->pts))
      r->psign=gst_segment_to_running_time_full(&p->seg,GST_FORMAT_TIME,r->pts,&r->prun);
    if(GST_CLOCK_TIME_IS_VALID(r->dts))
      r->dsign=gst_segment_to_running_time_full(&p->seg,GST_FORMAT_TIME,r->dts,&r->drun);
  }
}
static GstPadProbeReturn encoded_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;EncodedPad *p=data;
  GstPadProbeType type=GST_PAD_PROBE_INFO_TYPE(info);
  if(type&GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM){
    GstEvent *event=GST_PAD_PROBE_INFO_EVENT(info);
    if(GST_EVENT_TYPE(event)==GST_EVENT_SEGMENT){
      const GstSegment *seg=NULL;gst_event_parse_segment(event,&seg);
      if(seg){p->seg=*seg;p->segment++;}
    }
  }else if(type&GST_PAD_PROBE_TYPE_BUFFER)
    encoded_buffer(p,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(type&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    for(guint i=0;i<gst_buffer_list_length(l);i++)encoded_buffer(p,gst_buffer_list_get(l,i));
  }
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
    guint event_base=rx_event_base(name);
    if(event_base){
      s->event_pad[k]=event_base+k;
      if(s->pad[k])s->event_probe[k]=gst_pad_add_probe(s->pad[k],
        GST_PAD_PROBE_TYPE_EVENT_UPSTREAM|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM|
        GST_PAD_PROBE_TYPE_EVENT_FLUSH,rx_event_observe,GUINT_TO_POINTER(s->event_pad[k]),NULL);
      if(s->event_probe[k])rx_events.attached++;
      else pressure.missing=TRUE;
    }
    if(s->pad[k]&&(!g_strcmp0(name,"h264_encoder")||!g_strcmp0(name,"aac_encoder")||
        !g_strcmp0(name,"split_queue_v")||!g_strcmp0(name,"split_queue_a")||
        (k==1&&(!g_strcmp0(name,"depay_l")||!g_strcmp0(name,"depay_r"))))){
      if(encoded_used==ENCODED_PADS){pressure.missing=TRUE;continue;}
      EncodedPad *p=&encoded[encoded_used++];
      p->name=name;p->side=k;gst_segment_init(&p->seg,GST_FORMAT_UNDEFINED);
      s->encoded[k]=p;
      p->probe=gst_pad_add_probe(s->pad[k],GST_PAD_PROBE_TYPE_BUFFER|
        GST_PAD_PROBE_TYPE_BUFFER_LIST|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,encoded_probe,p,NULL);
      if(!p->probe)pressure.missing=TRUE;
    }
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
  pressure_named(out,"m","compositor_l",FALSE,"sink_0","src");
  pressure_named(out,"m","compositor_r",FALSE,"sink_1",NULL);
  pressure_named(out,"pressure_encode_queue","composite_queue",TRUE,"sink","src");
  pressure_named(out,"enc","h264_encoder",FALSE,"sink","src");
  pressure_named(out,"aac","aac_encoder",FALSE,"sink","src");
  pressure_split_queue(split,"video","split_queue_v");
  pressure_split_queue(split,"audio_0","split_queue_a");
  pressure.origin=g_get_monotonic_time();
  if(bound_calls.enabled)g_atomic_int_set(&bound_calls.active,1);
  pressure.thread=g_thread_new("mux-pressure",pressure_sample,NULL);
}
static gboolean encoded_finish(const gchar *directory){
  gchar *path=g_build_filename(directory,"encoded.tsv",NULL);
  FILE *file=g_fopen(path,"wb");g_free(path);
  if(!file)return FALSE;
  fprintf(file,"origin\t%lld\tfirst_drop\t%lld\tcutoff\t%lld\n",
    (long long)pressure.origin,(long long)pressure.event[0],(long long)pressure.event[3]);
  gboolean complete=encoded_used==ENCODED_PADS;
  for(guint i=0;i<encoded_used;i++){
    const EncodedPad *p=&encoded[i];
    fprintf(file,"meta\t%s\t%u\t%u\t%u\n",p->name,p->side,p->used,p->overflow?1u:0u);
    if(p->overflow||!p->probe)complete=FALSE;
    for(guint j=0;j<p->used;j++){
      const EncodedRow *r=&p->rows[j];
      fprintf(file,"row\t%s\t%u\t%u\t%lld\t%u\t%u\t%u\t%llu\t%llu\t%llu\t%d\t%llu\t%d\t%llu\t%llu\t%llu\t%llu\n",
        p->name,p->side,j,(long long)r->at,r->segment,r->flags,r->delta,
        (unsigned long long)r->pts,(unsigned long long)r->dts,(unsigned long long)r->duration,
        r->psign,(unsigned long long)r->prun,r->dsign,(unsigned long long)r->drun,
        (unsigned long long)r->start,(unsigned long long)r->base,(unsigned long long)r->offset);
    }
  }
  gboolean ok=!ferror(file);
  if(fclose(file)!=0)ok=FALSE;
  return ok&&complete;
}
static gboolean pressure_finish(const gchar *directory){
  gboolean bound_ok=bound_finish(directory);
  g_atomic_int_set(&pressure.stop,1);
  if(pressure.thread)g_thread_join(pressure.thread);
  for(guint k=0;k<pressure.used;k++){
    PressureStage *s=&pressure.stages[k];
    for(guint i=0;i<2;i++)if(s->pad[i]){
      if(s->encoded[i]&&s->encoded[i]->probe)
        gst_pad_remove_probe(s->pad[i],s->encoded[i]->probe);
      if(s->event_probe[i])gst_pad_remove_probe(s->pad[i],s->event_probe[i]);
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
  gboolean encoded_ok=encoded_finish(directory);
  gboolean owner_ok=owner_finish(directory);
  gboolean rx_event_ok=rx_event_finish(directory);
  return bound_ok&&encoded_ok&&owner_ok&&rx_event_ok&&ok;
}
#endif
