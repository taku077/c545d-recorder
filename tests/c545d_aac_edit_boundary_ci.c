/* Hosted-only known PCM timing calibration. Same encoded AAC feeds direct
 * decoder and MP4, so codec and container contributions are separable. */
#include <gst/gst.h>
#include <gst/audio/gstaudiometa.h>
#include <gst/audio/audio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define RATE 48000
#define TOTAL (12*RATE)
#define N 3
typedef struct {
  const gchar *name;
  guint64 samples, buffers, last_active, marker[N], marker_sample[N];
  guint markers;
  gboolean failed, active;
} Raw;
typedef struct {const gchar *name;guint64 count,clip_count,clip_start,clip_end; } Enc;
static const guint start[N]={2*RATE,5*RATE,9*RATE};
static gboolean pulse(guint64 i){
  for(guint j=0;j<N;j++)if(i>=start[j]&&i<start[j]+RATE*6/25)return TRUE;
  return FALSE;
}
static GstClockTime time_of(GstPad *pad,GstBuffer *b){
  GstEvent *e=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
  const GstSegment *s=NULL;
  GstClockTime t=GST_CLOCK_TIME_NONE;
  if(e){gst_event_parse_segment(e,&s);if(s&&s->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(b))
    t=gst_segment_to_running_time(s,GST_FORMAT_TIME,GST_BUFFER_PTS(b));gst_event_unref(e);}
  return t;
}
static void boundary(GstPad *pad,GstBuffer *b,Raw *r,guint unit){
  const gchar *name=r->name;
  guint64 n=gst_buffer_get_size(b)/unit;
  if(r->buffers<2||r->samples+n>=TOTAL-2048){
    GstEvent *e=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
    const GstSegment *seg=NULL;if(e)gst_event_parse_segment(e,&seg);
    printf("C545D_AAC_BOUNDARY,stage=%s,index=%llu,prior_samples=%llu,samples=%llu,pts=%llu,duration=%llu,segment_start=%llu,segment_stop=%llu,running=%llu\n",
      name,(unsigned long long)r->buffers,(unsigned long long)r->samples,(unsigned long long)n,
      (unsigned long long)GST_BUFFER_PTS(b),(unsigned long long)GST_BUFFER_DURATION(b),
      (unsigned long long)(seg?seg->start:GST_CLOCK_TIME_NONE),(unsigned long long)(seg?seg->stop:GST_CLOCK_TIME_NONE),
      (unsigned long long)time_of(pad,b));
    if(e)gst_event_unref(e);
  }
}
static GstPadProbeReturn raw_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Raw *r=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  gboolean input=g_str_equal(r->name,"input");
  GstMapInfo m;GstClockTime t;
  guint unit=input?4:2;
  if(!b){r->failed=TRUE;return GST_PAD_PROBE_OK;}
  if(input){b=gst_buffer_make_writable(b);GST_PAD_PROBE_INFO_DATA(info)=b;}
  if(!b){r->failed=TRUE;return GST_PAD_PROBE_DROP;}
  t=time_of(pad,b);
  boundary(pad,b,r,unit);
  if(!GST_CLOCK_TIME_IS_VALID(t)||!gst_buffer_map(b,&m,input?GST_MAP_WRITE:GST_MAP_READ)){
    r->failed=TRUE;return GST_PAD_PROBE_OK;
  }
  if(m.size%unit||m.size/unit>RATE||r->samples+m.size/unit>TOTAL+8192)r->failed=TRUE;
  if(!r->failed)for(gsize j=0;j<m.size/unit;j++){
    gboolean on;
    guint64 at=r->samples+j;
    if(input){
      gfloat v=pulse(at)?(gfloat)(0.7*sin(2.0*G_PI*440.0*(double)at/RATE)):0.0f;
      guint32 bits;memcpy(&bits,&v,4);GST_WRITE_UINT32_LE(m.data+j*4,bits);
      on=v>5000.0f/32768.0f||v< -5000.0f/32768.0f;
    }else{gint16 v=(gint16)GST_READ_UINT16_LE(m.data+j*2);on=v>5000||v< -5000;}
    if(on){
      GstClockTime mark=t+gst_util_uint64_scale(j,GST_SECOND,RATE);
      if(!r->active||(mark>r->last_active&&mark-r->last_active>150*GST_MSECOND)){
        if(r->markers>=N){r->failed=TRUE;break;}
        r->marker[r->markers]=mark;r->marker_sample[r->markers++]=at;
      }
      r->active=TRUE;r->last_active=mark;
    }
  }
  r->samples+=m.size/unit;r->buffers++;
  gst_buffer_unmap(b,&m);return GST_PAD_PROBE_OK;
}
static GstPadProbeReturn enc_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Enc *r=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  if(!b)return GST_PAD_PROBE_OK;
  GstAudioClippingMeta *m=gst_buffer_get_audio_clipping_meta(b);
  if(m){r->clip_count++;if(m->format==GST_FORMAT_DEFAULT){r->clip_start+=m->start;r->clip_end+=m->end;}}
  if(r->count<4||r->count>=560||m)
    printf("C545D_AAC_PACKET,stage=%s,index=%llu,pts=%llu,dts=%llu,duration=%llu,running=%llu,clip_format=%d,clip_start=%llu,clip_end=%llu\n",
      r->name,(unsigned long long)r->count,(unsigned long long)GST_BUFFER_PTS(b),(unsigned long long)GST_BUFFER_DTS(b),
      (unsigned long long)GST_BUFFER_DURATION(b),(unsigned long long)time_of(pad,b),
      m?(int)m->format:0,m?(unsigned long long)m->start:0,m?(unsigned long long)m->end:0);
  r->count++;return GST_PAD_PROBE_OK;
}
static gboolean attach(GstElement *p,const gchar *element,GstPadProbeCallback cb,gpointer data){
  GstElement *e=gst_bin_get_by_name(GST_BIN(p),element);
  GstPad *pad=e?gst_element_get_static_pad(e,"src"):NULL;
  if(e)gst_object_unref(e);
  if(!pad)return FALSE;
  gulong id=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,cb,data,NULL);
  gst_object_unref(pad);return id!=0;
}
static gboolean run(GstElement *p){
  GstBus *bus=gst_element_get_bus(p);
  gboolean ok=bus&&gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  GstMessage *m=ok?gst_bus_timed_pop_filtered(bus,60*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS):NULL;
  ok=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
  if(m)gst_message_unref(m);
  gst_element_set_state(p,GST_STATE_NULL);
  if(bus)gst_object_unref(bus);
  return ok;
}
static gboolean report(Raw *r){
  printf("C545D_AAC_RAW,stage=%s,samples=%llu,buffers=%llu,markers=%u,failed=%d\n",r->name,(unsigned long long)r->samples,(unsigned long long)r->buffers,r->markers,r->failed);
  for(guint i=0;i<r->markers;i++)
    printf("C545D_AAC_MARKER,stage=%s,index=%u,ns=%llu,sample=%llu\n",r->name,i,(unsigned long long)r->marker[i],(unsigned long long)r->marker_sample[i]);
  return !r->failed&&r->markers==N&&r->samples>=TOTAL-4096&&r->samples<=TOTAL+4096;
}
static void enc_report(Enc *e){
  printf("C545D_AAC_ENCODED,stage=%s,packets=%llu,clip_count=%llu,clip_start_samples=%llu,clip_end_samples=%llu\n",e->name,(unsigned long long)e->count,(unsigned long long)e->clip_count,(unsigned long long)e->clip_start,(unsigned long long)e->clip_end);
}
/* Decode a private file after an experimental edit-list correction.
 * The separate controller compares against the qualified unedited run. */
/* Reproduce the rounding boundary independently of AAC and MP4. */
static void clip_fixture(void){
  GstClockTime ts=gst_util_uint64_scale(563*1024,GST_SECOND,RATE);
  GstClockTime duration=gst_util_uint64_scale(564*1024,GST_SECOND,RATE)-ts;
  for(gint offset=-1;offset<=1;offset++){
    GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
    seg.start=0;seg.stop=gst_util_uint64_scale(TOTAL+1024,GST_SECOND,RATE)+offset;
    GstBuffer *b=gst_buffer_new_allocate(NULL,2048,NULL);
    GST_BUFFER_PTS(b)=ts;GST_BUFFER_DURATION(b)=duration;
    b=gst_audio_buffer_clip(b,&seg,RATE,2);
    printf("C545D_AAC_CLIP_FIXTURE,stop_offset_ns=%d,pts=%llu,duration=%llu,stop=%llu,samples=%llu\n",
      offset,(unsigned long long)ts,(unsigned long long)duration,(unsigned long long)seg.stop,
      (unsigned long long)(b?gst_buffer_get_size(b)/2:0));
    if(b)gst_buffer_unref(b);
  }
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||argc!=1)return 2;
  gst_init(NULL,NULL);
  clip_fixture();
  Raw file={"file"};Enc demux={"demux"};GError *err=NULL;
  GstElement *p=gst_parse_launch("filesrc location=edited.mp4 ! qtdemux name=d d.audio_0 ! identity name=demux ! aacparse ! avdec_aac ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! identity name=file ! fakesink sync=false",&err);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);return 3;}
  gboolean ok=attach(p,"demux",enc_probe,&demux)&&attach(p,"file",raw_probe,&file)&&run(p);
  gst_object_unref(p);
  gboolean f=report(&file);enc_report(&demux);
  if(!ok||!f||demux.count<550)return 4;
  for(guint i=0;i<N;i++){
    gint64 expected=(gint64)start[i]+4;
    gint64 delta=(gint64)file.marker[i]-(gint64)gst_util_uint64_scale(expected,GST_SECOND,RATE);
    printf("C545D_AAC_EDIT_RESULT,index=%u,delta_ns=%lld,delta_samples=%lld\n",i,(long long)delta,(long long)((gint64)file.marker_sample[i]-expected));
  }
  printf("C545D_AAC_EDIT_CAPTURE,markers=3,samples=%llu,qualification_not_implied=1\n",(unsigned long long)file.samples);
  return 0;
}
