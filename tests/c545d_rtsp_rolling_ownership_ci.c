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
#include "c545d_rolling_ring_ci.h"
#include "c545d_native_graph_v2_ci.h"
typedef struct {
  RollingRing ring;guint goal;
  guint64 last_in,last_out;
  GstElement *p,*src,*sink;GstBus *bus;GstCaps *caps;
  GChecksum *input,*output;FeedCensus feed;
  guint delivered,decoded,track;guint64 samples;gint bad;
  guint refs_one,refs_none,refs_other,ref_pairs,ref_bad,pts_pairs,pts_bad;
  guint64 previous_ref,max_ref_step,max_pts_step;
  gboolean previous_ref_valid;
  GstAppSrc *record_src;FeedCensus raw_feed;
  guint64 first_pts;
  guint first_single,last_missing,last_other,missing_after_single,other_after_single;
  gboolean seen_single;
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
/* Diagnostic only: never infer missing metadata or equate its cadence
 * with independent source-clock accuracy. Fixed-state counters. */
static guint64 distance(guint64 a,guint64 b){return a>b?a-b:b-a;}
static void observe_decoded(Track *t,GstBuffer *b,guint64 pts){
  guint64 nominal=t->track==2?40000000u:66666667u;
  if(t->decoded){
    guint64 e=distance(pts-t->last_out,nominal);
    t->pts_pairs++;t->pts_bad+=e>500000u;t->max_pts_step=MAX(t->max_pts_step,e);
  }
  gpointer it=NULL;GstMeta *m;guint n=0;guint64 ref=GST_CLOCK_TIME_NONE;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;n++;ref=v->timestamp;
  }
  gboolean valid=n==1&&ref&&GST_CLOCK_TIME_IS_VALID(ref);
  if(!n){t->refs_none++;t->last_missing=t->decoded;if(t->seen_single)t->missing_after_single++;}
  else if(valid){t->refs_one++;if(!t->seen_single){t->first_single=t->decoded;t->seen_single=TRUE;}}
  else{t->refs_other++;t->last_other=t->decoded;if(t->seen_single)t->other_after_single++;}
  if(valid&&t->previous_ref_valid){
    guint64 e=ref>t->previous_ref?distance(ref-t->previous_ref,nominal):G_MAXUINT64;
    t->ref_pairs++;t->ref_bad+=e>500000u;t->max_ref_step=MAX(t->max_ref_step,e);
  }
  t->previous_ref=ref;t->previous_ref_valid=valid;
}
static GstFlowReturn decoded(GstAppSink *sink,gpointer data){
  Track *t=data;GstSample *s=gst_app_sink_pull_sample(sink);
  if(!s){g_atomic_int_set(&t->bad,1);return GST_FLOW_ERROR;}
  GstBuffer *b=gst_sample_get_buffer(s);guint64 pts=b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE;
  gboolean ok=b&&GST_CLOCK_TIME_IS_VALID(pts)&&(!t->decoded||pts>t->last_out);
  if(ok&&t->decoded>=t->goal)ok=FALSE;
  if(ok&&t->record_src){
    /* Preserve raw receiver PTS as a diagnostic control. No common-clock
     * correction, no assertion of qualified sync. Each track has exactly
     * one producer; bounded feeder transfers a separate reference. */
    ok=bounded_feed_census(t->record_src,b,g_get_monotonic_time()+3*G_TIME_SPAN_SECOND,&t->bad,&t->raw_feed)==FEED_OK;
    if(ok&&t->decoded+1==t->goal)ok=gst_app_src_end_of_stream(t->record_src)==GST_FLOW_OK;
  }
  if(ok){if(!t->decoded)t->first_pts=pts;observe_decoded(t,b,pts);t->last_out=pts;t->decoded++;t->samples+=gst_buffer_get_size(b);}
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
static FeedResult push_owned(GstBuffer *b,gpointer data){
  Track *t=data;
  return bounded_feed_census(GST_APP_SRC(t->src),b,g_get_monotonic_time()+2*G_TIME_SPAN_SECOND,&t->bad,&t->feed);
}
static gboolean push_head(Track *t){
  /* This isolated ownership fixture does NOT qualify synchronization.
   * A real integration must supply the existing strict admission result. */
  return rolling_retire(&t->ring,TRUE,push_owned,t);
}
static gboolean rolling_accept_sample(Track *t,guint k,GstSample *s){
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);
  if(!b||!caps||!GST_BUFFER_PTS_IS_VALID(b)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
     (t->ring.received&&GST_BUFFER_PTS(b)<=t->last_in))return FALSE;
  if(!t->p&&!open_decoder(t,k,caps))return FALSE;
  if(!gst_caps_is_equal(t->caps,caps))return FALSE;
  if(!rolling_add(&t->ring,b)||!digest(t->input,b))return FALSE;
  t->last_in=GST_BUFFER_PTS(b);
  return TRUE;
}
/* Query the actual videorate directly downstream of each output appsrc.
 * Do not reset counters, change rate policy or count an EOS duplicate as
 * original captured content. All calls are after graph EOS, before NULL. */
static gboolean report_rate(Track *t){
  GstPad *src=gst_element_get_static_pad(GST_ELEMENT(t->record_src),"src");
  GstPad *peer=src?gst_pad_get_peer(src):NULL;
  GstElement *rate=peer?gst_pad_get_parent_element(peer):NULL;
  GstElementFactory *factory=rate?gst_element_get_factory(rate):NULL;
  gboolean ok=factory&&!g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)),"videorate");
  if(ok){
    guint64 in=0,out=0,dup=0,drop=0;
    g_object_get(rate,"in",&in,"out",&out,"duplicate",&dup,"drop",&drop,NULL);
    ok=in==t->goal&&out>0&&drop<=in&&dup<=out;
    g_print("C545D_ROLLING_RATE,track=%u,input=%llu,output=%llu,duplicate=%llu,drop=%llu,census=%u,source_identity=0,publication=0\n",t->track,(unsigned long long)in,(unsigned long long)out,(unsigned long long)dup,(unsigned long long)drop,ok);
  }
  if(rate)gst_object_unref(rate);if(peer)gst_object_unref(peer);if(src)gst_object_unref(src);
  return ok;
}

static void resource(guint second,Track t[3]){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD h=0;m.cb=sizeof m;
  FILETIME created,exited,kernel,user;ULARGE_INTEGER k={0},u={0};
  if(GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)&&GetProcessHandleCount(GetCurrentProcess(),&h)&&GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user)){
    k.LowPart=kernel.dwLowDateTime;k.HighPart=kernel.dwHighDateTime;
    u.LowPart=user.dwLowDateTime;u.HighPart=user.dwHighDateTime;
    g_print("C545D_ROLLING_RESOURCE,second=%u,private=%llu,handles=%lu,owned=%u,retired=%u,cpu_100ns=%llu,publication=0\n",second,(unsigned long long)m.PrivateUsage,(unsigned long)h,t[0].ring.n+t[1].ring.n+t[2].ring.n,t[0].ring.retired+t[1].ring.retired+t[2].ring.retired,(unsigned long long)(k.QuadPart+u.QuadPart));
  }
}
static void cleanup_resource(const gchar *phase){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD h=0;m.cb=sizeof m;
  if(GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)&&GetProcessHandleCount(GetCurrentProcess(),&h))
    g_print("C545D_ROLLING_CLEANUP,phase=%s,private=%llu,handles=%lu,publication=0\n",phase,(unsigned long long)m.PrivateUsage,(unsigned long)h);
}

int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  const gchar *duration=g_getenv("C545D_CI_ROLLING_SECONDS"),*mode=g_getenv("C545D_CI_ROLLING_MODE");
  if(g_strcmp0(duration,"45")&&g_strcmp0(duration,"300")&&g_strcmp0(duration,"3900"))return 3;
  if(g_strcmp0(mode,"auto")&&g_strcmp0(mode,"none"))return 3;
  guint seconds=(guint)g_ascii_strtoull(duration,NULL,10);
  gboolean record=argc==2;
  if(argc!=1&&!record)return 3;
  gst_init(NULL,NULL);if(!rolling_selftest())return 5;
  g_print("C545D_ROLLING_CASE,seconds=%u,mode=%s,fault_injection=0,publication=0\n",seconds,mode);
  GError *err=NULL;Track t[3]={{0}};GstElement *sinks[3]={0};GstBus *bus=NULL;gboolean ok=FALSE;
  GstElement *record_graph=NULL,*mux=NULL;GstBus *record_bus=NULL;
  const gchar *phase="PARSE";
  gchar *desc=g_strdup_printf(
    "rtspsrc location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=200 buffer-mode=%s add-reference-timestamp-meta=true name=w "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=l sync=false max-buffers=8 drop=false "
    "w. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay ! appsink name=a sync=false max-buffers=8 drop=false "
    "rtspsrc location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=200 buffer-mode=%s add-reference-timestamp-meta=true name=t "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=r sync=false max-buffers=8 drop=false "
    "t. ! application/x-rtp,media=audio ! fakesink sync=false async=false",mode,mode);
  GstElement *p=gst_parse_launch(desc,&err);g_free(desc);
  const gchar *names[]={"l","r","a"};
  if(!p||err)goto done;
  for(guint k=0;k<3;k++){
    t[k].track=k;t[k].goal=seconds*(k<2?15:25);t[k].input=g_checksum_new(G_CHECKSUM_SHA256);t[k].output=g_checksum_new(G_CHECKSUM_SHA256);
    sinks[k]=gst_bin_get_by_name(GST_BIN(p),names[k]);if(!sinks[k])goto done;
  }
  if(record){
    phase="RECORD_OPEN";record_graph=build_output();if(!record_graph)goto done;
    mux=gst_bin_get_by_name(GST_BIN(record_graph),"mux");record_bus=gst_element_get_bus(record_graph);
    if(!mux||!record_bus)goto done;
    g_object_set(mux,"location",argv[1],NULL);
    for(guint k=0;k<3;k++){
      gchar name[4]={'o',(gchar)('0'+k),0};
      t[k].record_src=GST_APP_SRC(gst_bin_get_by_name(GST_BIN(record_graph),name));
      if(!t[k].record_src)goto done;
      /* Byte caps are authoritative, not an unbounded appsrc count.
       * Video 16 raw I420 frames, audio 150 40ms buffers. */
      gst_app_src_set_max_bytes(t[k].record_src,k<2?16u*1280u*720u*3u/2u:150u*640u);
      g_object_set(t[k].record_src,"max-buffers",(guint64)0,NULL);
      if(k==2){
        GstCaps *caps=gst_caps_from_string("audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1");
        if(!caps)goto done;gst_app_src_set_caps(t[k].record_src,caps);gst_caps_unref(caps);
      }
    }
    if(gst_element_set_state(record_graph,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  }
  bus=gst_element_get_bus(p);if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  phase="RECEIVE";
  gint64 start=g_get_monotonic_time(),deadline=start+(seconds+10)*G_TIME_SPAN_SECOND;guint next=0;
  while(g_get_monotonic_time()<deadline){
    gboolean all=TRUE;
    GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);if(m){gst_message_unref(m);goto done;}
    if(record_bus){m=gst_bus_pop_filtered(record_bus,GST_MESSAGE_ERROR);if(m){gst_message_unref(m);phase="RECORD_BUS";goto done;}}
    for(guint k=0;k<3;k++){
      Track *x=&t[k];if(g_atomic_int_get(&x->bad))goto done;
      if(x->ring.received==x->goal)continue;
      all=FALSE;
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sinks[k]),5*GST_MSECOND);
      if(!s)continue;
      gboolean accepted=rolling_accept_sample(x,k,s);gst_sample_unref(s);if(!accepted)goto done;
      /* Hold roughly one second, then retire every accepted head in order. */
      guint hold=k<2?15:25;
      if(x->ring.n>hold&&!push_head(x))goto done;
    }
    guint elapsed=(guint)((g_get_monotonic_time()-start)/G_TIME_SPAN_SECOND);
    if(elapsed>=next){resource(elapsed,t);next=elapsed+5;}
    if(all)break;
  }
  for(guint k=0;k<3;k++)if(t[k].ring.received!=t[k].goal)goto done;
  phase="STOP_RECEIVER";
  gst_element_set_state(p,GST_STATE_NULL);
  if(gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)goto done;
  phase="DRAIN";
  /* Interleave final heads to avoid starving an aggregator input. */
  if(record){for(;;){
    gboolean any=FALSE;
    for(guint k=0;k<3;k++)if(t[k].ring.n){any=TRUE;if(!push_head(&t[k]))goto done;}
    if(!any)break;
  }
  for(guint k=0;k<3;k++)if(gst_app_src_end_of_stream(GST_APP_SRC(t[k].src))!=GST_FLOW_OK)goto done;
  }else for(guint k=0;k<3;k++){
    while(t[k].ring.n)if(!push_head(&t[k]))goto done;
    if(gst_app_src_end_of_stream(GST_APP_SRC(t[k].src))!=GST_FLOW_OK)goto done;
  }
  phase="DECODE_EOS";
  for(guint k=0;k<3;k++){
    Track *x=&t[k];GstMessage *m=gst_bus_timed_pop_filtered(x->bus,20*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    gboolean eos=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;if(m)gst_message_unref(m);
    if(!eos||g_atomic_int_get(&x->bad)||x->ring.retired!=x->goal||x->delivered!=x->goal||x->decoded!=x->goal||
       x->ring.in_bytes!=x->ring.out_bytes||x->ring.bytes||x->ring.n||strcmp(g_checksum_get_string(x->input),g_checksum_get_string(x->output))||
       !feed_census_done(GST_APP_SRC(x->src),&x->feed,x->goal,0,k))goto done;
    if(!rolling_empty(&x->ring))goto done;
    if(k==2&&x->samples!=(guint64)x->goal*640)goto done;
    if(x->refs_one+x->refs_none+x->refs_other!=x->decoded||x->pts_pairs+1!=x->decoded||x->ref_pairs>x->refs_one||x->ref_bad>x->ref_pairs)goto done;
    if(x->missing_after_single>x->refs_none||x->other_after_single>x->refs_other)goto done;
    g_print("C545D_ROLLING_REF_COVERAGE,track=%u,first_single=%d,last_missing=%d,last_other=%d,missing_after_single=%u,other_after_single=%u,publication=0\n",k,x->seen_single?(gint)x->first_single:-1,x->refs_none?(gint)x->last_missing:-1,x->refs_other?(gint)x->last_other:-1,x->missing_after_single,x->other_after_single);
    g_print("C545D_ROLLING_CLOCK,track=%u,rows=%u,ref_one=%u,ref_none=%u,ref_other=%u,ref_pairs=%u,ref_outside=%u,ref_max_step_ns=%llu,pts_pairs=%u,pts_outside=%u,pts_max_step_ns=%llu,independent_truth=0,publication=0\n",k,x->decoded,x->refs_one,x->refs_none,x->refs_other,x->ref_pairs,x->ref_bad,(unsigned long long)x->max_ref_step,x->pts_pairs,x->pts_bad,(unsigned long long)x->max_pts_step);
    g_print("C545D_ROLLING_TRACK,track=%u,received=%u,retired=%u,decoded=%u,peak_slots=%u,peak_bytes=%llu,final_slots=0,wraps=%u,identity=1,eos=1,publication=0\n",k,x->ring.received,x->ring.retired,x->decoded,x->ring.peak,(unsigned long long)x->ring.peak_bytes,x->ring.retired/SLOTS);
  }
  if(record){
    phase="RECORD_EOS";
    GstMessage *m=gst_bus_timed_pop_filtered(record_bus,30*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    gboolean eos=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;if(m)gst_message_unref(m);if(!eos)goto done;
    for(guint k=0;k<3;k++){
      if(!feed_census_done(t[k].record_src,&t[k].raw_feed,t[k].goal,1,k))goto done;
      g_print("C545D_ROLLING_RAW_FEED,track=%u,rows=%u,first_pts_ns=%llu,last_pts_ns=%llu,publication=0\n",k,t[k].decoded,(unsigned long long)t[k].first_pts,(unsigned long long)t[k].last_out);
    }
    for(guint k=0;k<2;k++)if(!report_rate(&t[k]))goto done;
    resource((guint)((g_get_monotonic_time()-start)/G_TIME_SPAN_SECOND),t);
    g_print("C545D_ROLLING_RECORD_EOS,tracks=3,raw_receiver_pts=1,sync_qualified=0,publication=0\n");
  }
  ok=TRUE;
done:
  if(!ok)g_print("C545D_ROLLING_REJECT,phase=%s,left=%u,right=%u,audio=%u,publication=0\n",phase,t[0].ring.received,t[1].ring.received,t[2].ring.received);
  /* Stop output first on error, so bounded feeder callbacks can exit. */
  if(!ok)for(guint k=0;k<3;k++)g_atomic_int_set(&t[k].bad,1);
  if(record_graph){gst_element_set_state(record_graph,GST_STATE_NULL);if(gst_element_get_state(record_graph,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;}
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(p&&gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;
  for(guint k=0;k<3;k++)if(t[k].p){
    gst_element_set_state(t[k].p,GST_STATE_NULL);
    if(gst_element_get_state(t[k].p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;
  }
  for(guint k=0;k<3;k++){
    Track *x=&t[k];
    rolling_clear(&x->ring);
    if(x->record_src)gst_object_unref(x->record_src);
    if(x->caps)gst_caps_unref(x->caps);if(x->src)gst_object_unref(x->src);if(x->sink)gst_object_unref(x->sink);if(x->bus)gst_object_unref(x->bus);if(x->p)gst_object_unref(x->p);
    if(x->input)g_checksum_free(x->input);if(x->output)g_checksum_free(x->output);if(sinks[k])gst_object_unref(sinks[k]);
  }
  if(record_bus)gst_object_unref(record_bus);if(mux)gst_object_unref(mux);if(record_graph)gst_object_unref(record_graph);
  if(bus)gst_object_unref(bus);if(p)gst_object_unref(p);if(err)g_error_free(err);
  if(record&&ok){cleanup_resource("unref");g_usleep(5*G_USEC_PER_SEC);cleanup_resource("settled");}
  g_print("C545D_ROLLING_RESULT,ok=%u,rtsp=1,decoder_restarts=0,sync_qualified=0,publication=0\n",ok);return ok?0:1;
}
