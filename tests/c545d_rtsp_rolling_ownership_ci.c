/* CI-only ownership prerequisite for continuous RTSP recording.
 * No SR repair, no MP4, no cross-track sync claim. Each track keeps
 * at most 32 compressed AUs; retire only after appsrc accepts a reference.
 * Verify exact bytes, counts, PTS and decode across ring wrap; no history. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <windows.h>
#include <psapi.h>
#include <string.h>
#include "c545d_bounded_appsrc_ci.h"
#define SLOTS 32u
#define CAP (8u*1024u*1024u)
typedef struct {
  GstBuffer *slot[SLOTS];guint head,n,peak,received,retired,goal;
  guint64 bytes,peak_bytes,in_bytes,out_bytes,last_in,last_out;
  GstElement *p,*src,*sink;GstBus *bus;GstCaps *caps;
  GChecksum *input,*output;FeedCensus feed;
  guint delivered,decoded;guint64 samples;gint bad;
} Track;
static gboolean digest(GChecksum *sum,GstBuffer *b){
  GstMapInfo m=GST_MAP_INFO_INIT;guint8 h[16];
  if(!GST_BUFFER_PTS_IS_VALID(b)||!gst_buffer_map(b,&m,GST_MAP_READ))return FALSE;
  GST_WRITE_UINT64_LE(h,GST_BUFFER_PTS(b));GST_WRITE_UINT64_LE(h+8,m.size);
  g_checksum_update(sum,h,sizeof h);g_checksum_update(sum,m.data,m.size);gst_buffer_unmap(b,&m);return TRUE;
}
static GstPadProbeReturn delivered(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Track *t=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  if(!b||!digest(t->output,b)){g_atomic_int_set(&t->bad,1);return GST_PAD_PROBE_DROP;}
  t->delivered++;return GST_PAD_PROBE_OK;
}
static GstFlowReturn decoded(GstAppSink *sink,gpointer data){
  Track *t=data;GstSample *s=gst_app_sink_pull_sample(sink);
  if(!s){g_atomic_int_set(&t->bad,1);return GST_FLOW_ERROR;}
  GstBuffer *b=gst_sample_get_buffer(s);guint64 pts=b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE;
  gboolean ok=b&&GST_CLOCK_TIME_IS_VALID(pts)&&(!t->decoded||pts>t->last_out);
  if(ok){t->last_out=pts;t->decoded++;t->samples+=gst_buffer_get_size(b);}
  gst_sample_unref(s);
  if(!ok){g_atomic_int_set(&t->bad,1);return GST_FLOW_ERROR;}return GST_FLOW_OK;
}
static gboolean open_decoder(Track *t,guint k,GstCaps *caps){
  GError *err=NULL;GstPad *pad=NULL;
  t->p=gst_parse_launch(k<2?
    "appsrc name=in format=time block=false max-bytes=2097152 ! h264parse ! avdec_h264 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720 ! appsink name=out sync=false emit-signals=true max-buffers=4 drop=false":
    "appsrc name=in format=time block=false max-bytes=2097152 ! alawdec ! audioconvert ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! appsink name=out sync=false emit-signals=true max-buffers=4 drop=false",&err);
  if(err){g_error_free(err);return FALSE;}if(!t->p)return FALSE;
  t->src=gst_bin_get_by_name(GST_BIN(t->p),"in");t->sink=gst_bin_get_by_name(GST_BIN(t->p),"out");t->bus=gst_element_get_bus(t->p);
  if(!t->src||!t->sink||!t->bus)return FALSE;
  t->caps=gst_caps_ref(caps);gst_app_src_set_caps(GST_APP_SRC(t->src),caps);
  pad=gst_element_get_static_pad(t->src,"src");if(!pad)return FALSE;
  gulong id=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,delivered,t,NULL);gst_object_unref(pad);if(!id)return FALSE;
  g_signal_connect(t->sink,"new-sample",G_CALLBACK(decoded),t);
  return gst_element_set_state(t->p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
}
static gboolean push_head(Track *t){
  if(!t->n)return FALSE;
  GstBuffer *b=t->slot[t->head];guint64 n=gst_buffer_get_size(b);
  if(bounded_feed_census(GST_APP_SRC(t->src),b,g_get_monotonic_time()+2*G_TIME_SPAN_SECOND,&t->bad,&t->feed)!=FEED_OK)return FALSE;
  t->slot[t->head]=NULL;t->head=(t->head+1)%SLOTS;t->n--;t->bytes-=n;t->retired++;t->out_bytes+=n;
  gst_buffer_unref(b);return TRUE;
}
static gboolean accept(Track *t,guint k,GstSample *s){
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);
  if(!b||!caps||!GST_BUFFER_PTS_IS_VALID(b)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
     (t->received&&GST_BUFFER_PTS(b)<=t->last_in))return FALSE;
  if(!t->p&&!open_decoder(t,k,caps))return FALSE;
  if(!gst_caps_is_equal(t->caps,caps))return FALSE;
  guint64 n=gst_buffer_get_size(b);
  if(!n||n>CAP||t->n>=SLOTS||n>CAP-t->bytes||!digest(t->input,b))return FALSE;
  guint pos=(t->head+t->n)%SLOTS;if(t->slot[pos])return FALSE;
  t->slot[pos]=gst_buffer_ref(b);t->n++;t->bytes+=n;t->received++;t->in_bytes+=n;t->last_in=GST_BUFFER_PTS(b);
  t->peak=MAX(t->peak,t->n);t->peak_bytes=MAX(t->peak_bytes,t->bytes);
  return TRUE;
}
static void resource(guint second,Track t[3]){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD h=0;m.cb=sizeof m;
  if(GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)&&GetProcessHandleCount(GetCurrentProcess(),&h))
    g_print("C545D_ROLLING_RESOURCE,second=%u,private=%llu,handles=%lu,owned=%u,retired=%u,publication=0\n",second,(unsigned long long)m.PrivateUsage,(unsigned long)h,t[0].n+t[1].n+t[2].n,t[0].retired+t[1].retired+t[2].retired);
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  gst_init(NULL,NULL);GError *err=NULL;Track t[3]={{0}};GstElement *sinks[3]={0};GstBus *bus=NULL;gboolean ok=FALSE;
  GstElement *p=gst_parse_launch(
    "rtspsrc location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=200 add-reference-timestamp-meta=true name=w "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=l sync=false max-buffers=8 drop=false "
    "w. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay ! appsink name=a sync=false max-buffers=8 drop=false "
    "rtspsrc location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=200 add-reference-timestamp-meta=true name=t "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=r sync=false max-buffers=8 drop=false "
    "t. ! application/x-rtp,media=audio ! fakesink sync=false async=false",&err);
  const gchar *names[]={"l","r","a"};
  if(!p||err)goto done;
  for(guint k=0;k<3;k++){
    t[k].goal=k<2?675:1125;t[k].input=g_checksum_new(G_CHECKSUM_SHA256);t[k].output=g_checksum_new(G_CHECKSUM_SHA256);
    sinks[k]=gst_bin_get_by_name(GST_BIN(p),names[k]);if(!sinks[k])goto done;
  }
  bus=gst_element_get_bus(p);if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 start=g_get_monotonic_time(),deadline=start+55*G_TIME_SPAN_SECOND;guint next=0;
  while(g_get_monotonic_time()<deadline){
    gboolean all=TRUE;
    GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);if(m){gst_message_unref(m);goto done;}
    for(guint k=0;k<3;k++){
      Track *x=&t[k];if(g_atomic_int_get(&x->bad))goto done;
      if(x->received==x->goal)continue;
      all=FALSE;
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sinks[k]),5*GST_MSECOND);
      if(!s)continue;
      gboolean accepted=accept(x,k,s);gst_sample_unref(s);if(!accepted)goto done;
      /* Hold roughly one second, then retire every accepted head in order. */
      guint hold=k<2?15:25;
      if(x->n>hold&&!push_head(x))goto done;
    }
    guint elapsed=(guint)((g_get_monotonic_time()-start)/G_TIME_SPAN_SECOND);
    if(elapsed>=next){resource(elapsed,t);next=elapsed+5;}
    if(all)break;
  }
  for(guint k=0;k<3;k++)if(t[k].received!=t[k].goal)goto done;
  gst_element_set_state(p,GST_STATE_NULL);
  if(gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)goto done;
  for(guint k=0;k<3;k++){
    while(t[k].n)if(!push_head(&t[k]))goto done;
    if(gst_app_src_end_of_stream(GST_APP_SRC(t[k].src))!=GST_FLOW_OK)goto done;
  }
  for(guint k=0;k<3;k++){
    Track *x=&t[k];GstMessage *m=gst_bus_timed_pop_filtered(x->bus,20*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    gboolean eos=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;if(m)gst_message_unref(m);
    if(!eos||g_atomic_int_get(&x->bad)||x->retired!=x->goal||x->delivered!=x->goal||x->decoded!=x->goal||
       x->in_bytes!=x->out_bytes||x->bytes||x->n||strcmp(g_checksum_get_string(x->input),g_checksum_get_string(x->output))||
       !feed_census_done(GST_APP_SRC(x->src),&x->feed,x->goal,0,k))goto done;
    for(guint i=0;i<SLOTS;i++)if(x->slot[i])goto done;
    if(k==2&&x->samples!=(guint64)x->goal*640)goto done;
    g_print("C545D_ROLLING_TRACK,track=%u,received=%u,retired=%u,decoded=%u,peak_slots=%u,peak_bytes=%llu,final_slots=0,wraps=%u,identity=1,eos=1,publication=0\n",k,x->received,x->retired,x->decoded,x->peak,(unsigned long long)x->peak_bytes,x->retired/SLOTS);
  }
  ok=TRUE;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(p&&gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;
  for(guint k=0;k<3;k++)if(t[k].p){
    gst_element_set_state(t[k].p,GST_STATE_NULL);
    if(gst_element_get_state(t[k].p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;
  }
  for(guint k=0;k<3;k++){
    Track *x=&t[k];
    for(guint i=0;i<SLOTS;i++)if(x->slot[i])gst_buffer_unref(x->slot[i]);
    if(x->caps)gst_caps_unref(x->caps);if(x->src)gst_object_unref(x->src);if(x->sink)gst_object_unref(x->sink);if(x->bus)gst_object_unref(x->bus);if(x->p)gst_object_unref(x->p);
    if(x->input)g_checksum_free(x->input);if(x->output)g_checksum_free(x->output);if(sinks[k])gst_object_unref(sinks[k]);
  }
  if(bus)gst_object_unref(bus);if(p)gst_object_unref(p);if(err)g_error_free(err);
  g_print("C545D_ROLLING_RESULT,ok=%u,rtsp=1,decoder_restarts=0,sync_qualified=0,publication=0\n",ok);return ok?0:1;
}
