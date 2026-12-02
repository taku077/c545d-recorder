/* CI-only Windows loopback RTSP three-track ingress. Decode the prefix as it
 * arrives, keep decoders alive, then accumulate the compressed suffix
 * under a shared pre-insertion cap. Compare with replay of identical
 * captured AUs. No SR repair or physical clock qualification. */
#include "c545d_rtsp_hold_decode_ci.h"
#include "c545d_rtsp_hold_fault_observe_ci.h"
#include "c545d_rtsp_hold_shadow_ci.h"
#include "c545d_rtsp_recovery_saved_ci.h"
#include "c545d_rolling_ring_ci.h"
#include "c545d_incremental_cadence_ci.h"

static gboolean charge_buffer(GstBuffer *b,guint64 remaining,guint64 *out){
  guint64 total=0;
  for(guint j=0;j<gst_buffer_n_memory(b);j++){
    gsize max=0;gst_memory_get_sizes(gst_buffer_peek_memory(b,j),NULL,&max);
    if(max>remaining-total)return FALSE;
    total+=max;
  }
  if(!total||total<gst_buffer_get_size(b))return FALSE;
  *out=total;return TRUE;
}
typedef struct {guint64 pts;guint32 ssrc,tick;guint16 seq;gchar hash[65];} AudioPacket;
typedef struct {GMutex lock;AudioPacket packet[512];guint n;gboolean bad;} AudioEvidence;
static void audio_packet(AudioEvidence *a,GstBuffer *b){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  g_mutex_lock(&a->lock);
  if(a->n>=G_N_ELEMENTS(a->packet)||!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r)){
    a->bad=TRUE;goto done;
  }
  guint bytes=gst_rtp_buffer_get_payload_len(&r);
  const guchar *data=gst_rtp_buffer_get_payload(&r);
  if(bytes!=320||!data||!GST_BUFFER_PTS_IS_VALID(b)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
     GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||(a->n&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)))a->bad=TRUE;
  else{
    AudioPacket *v=&a->packet[a->n++];
    v->pts=GST_BUFFER_PTS(b);v->ssrc=gst_rtp_buffer_get_ssrc(&r);v->tick=gst_rtp_buffer_get_timestamp(&r);v->seq=gst_rtp_buffer_get_seq(&r);
    gchar *hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,data,bytes);
    g_strlcpy(v->hash,hash,sizeof v->hash);g_free(hash);
  }
  gst_rtp_buffer_unmap(&r);
done:g_mutex_unlock(&a->lock);
}
static GstPadProbeReturn audio_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;AudioEvidence *a=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)audio_packet(a,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)audio_packet(a,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
/* CI-only compressed startup plan, fixed BEFORE the complete capture.
 * No output is released yet. Exact startup row/reference identity must
 * subsequently survive the decoders and agree with the full epoch audit.
 * No raw frame retention; only bounded numeric schedules. */
typedef struct {
  RtClock clock;
  guint64 ref[TRACKS][N];
  gboolean inferred[TRACKS][N];
  guint n[TRACKS];
  gboolean ready;
} CompressedStart;
static gboolean compressed_start_plan(Input x[TRACKS],Attr attr[2],const guint64 raw[2][N],CompressedStart *out){
  CompressedStart next={0};
  guint64 anchors[TRACKS],runs[TRACKS],shift=0;
  for(guint k=0;k<TRACKS;k++){
    guint n=prefix(k)+1,first=0;
    if(x[k].n<n)return FALSE;
    next.n[k]=n;
    gboolean edge=FALSE;
    if(k<2){
      g_mutex_lock(&attr[k].lock);
      edge=start_edge_ok(&attr[k].startup,raw[k][0],raw[k][1]);
      g_mutex_unlock(&attr[k].lock);
      edge=edge&&!GST_BUFFER_FLAG_IS_SET(x[k].b[0],GST_BUFFER_FLAG_DELTA_UNIT);
    }
    gboolean observed=FALSE;
    for(guint i=0;i<n;i++){
      GstBuffer *b=x[k].b[i];NtpAudit a;
      if(audit_ntp(b,&a)!=RT_OK||a.count>1)return FALSE;
      if(!a.count){
        if(observed)return FALSE;
        first++;next.inferred[k][i]=TRUE;
      }else{
        guint64 lo,hi;guint nr;
        if(!refs(b,&lo,&hi,&nr)||nr!=1||lo!=hi)return FALSE;
        observed=TRUE;next.ref[k][i]=lo;
      }
    }
    if(!observed||first>=n)return FALSE;
    for(guint i=first;i>0;i--){
      guint j=i-1;
      guint64 d=GST_BUFFER_DURATION(x[k].b[j]),p=GST_BUFFER_PTS(x[k].b[j]),q=GST_BUFFER_PTS(x[k].b[i]);
      if(!GST_CLOCK_TIME_IS_VALID(d)||!d||d>=next.ref[k][i]||q<=p||
         (!(edge&&j==0)&&rt_distance(q-p,d)>5*GST_MSECOND))return FALSE;
      next.ref[k][j]=next.ref[k][i]-d;
    }
    for(guint i=1;i<n;i++){
      guint64 a=next.ref[k][i-1],b=next.ref[k][i],d=GST_BUFFER_DURATION(x[k].b[i-1]);
      if(!GST_CLOCK_TIME_IS_VALID(d)||!d||b<=a||rt_distance(b-a,d)>500000u)return FALSE;
    }
    anchors[k]=next.ref[k][n-1];runs[k]=GST_BUFFER_PTS(x[k].b[n-1]);
  }
  for(guint k=0;k<TRACKS;k++)
    if(next.ref[k][0]<anchors[0]&&anchors[0]-next.ref[k][0]>runs[0])
      shift=MAX(shift,anchors[0]-next.ref[k][0]-runs[0]);
  for(guint k=0;k<TRACKS;k++){
    if(shift>=GST_CLOCK_TIME_NONE-runs[k])return FALSE;
    runs[k]+=shift;
  }
  if(rt_begin(&next.clock,1,anchors,runs,TRUE)!=RT_OK)return FALSE;
  next.ready=TRUE;*out=next;return TRUE;
}

typedef struct {GstElement *p;GstBus *bus;} PrivateMp4;
static gboolean private_mp4_open(PrivateMp4 *m,PrivateRetime *rt,const gchar *path);
static gboolean private_mp4_finish(PrivateMp4 *m,PrivateRetime *rt);
static void private_mp4_close(PrivateMp4 *m,PrivateRetime *rt);
typedef struct {
  PrivateRetime *rt;
  PrivateMp4 mp4;
  Graph graph[TRACKS];
  Output *out;
  guint cursor[TRACKS];
  FeedCensus queue[TRACKS];
  guint retired_rows;
  guint64 retired_bytes;
  gboolean early_decoded;
  GThread *starter;
  Input *start_input;
  const CompressedStart *start_plan;
  gint start_state; /* atomic: 0 pending, 1 success, -1 failure */
} EarlyDrain;

/* Retain the full compressed input only for the independent baseline
 * in this finite CI trial. The early output graph owns no additional
 * capture history, and the same decoder survives the later suffix. */
static gboolean early_feed(EarlyDrain *e,Input x[TRACKS],const guint end[TRACKS],gint64 deadline,gboolean retire){
  for(;;){
    guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
    for(guint j=0;j<TRACKS;j++)if(e->cursor[j]<end[j]){
      GstBuffer *b=x[j].b[e->cursor[j]];
      if(!b||!GST_BUFFER_PTS_IS_VALID(b))return FALSE;
      if(GST_BUFFER_PTS(b)<earliest){k=j;earliest=GST_BUFFER_PTS(b);}
    }
    if(k==TRACKS)return TRUE;
    if(bounded_feed_census(GST_APP_SRC(e->graph[k].src),x[k].b[e->cursor[k]],deadline,&e->rt->cancel,&e->queue[k])!=FEED_OK)return FALSE;
    /* bounded_feed takes a new reference for appsrc. Retire the owning
     * shadow slot only after acceptance, never on timeout/flow failure. */
    if(retire&&!input_retire(&x[k],e->cursor[k],&e->retired_rows,&e->retired_bytes))return FALSE;
    e->cursor[k]++;
  }
}
/* The existing full-epoch planner must have admitted the complete
 * suffix before this finite bridge is called. This is NOT yet a live
 * rolling timestamp planner. Preserve original fixture ownership until
 * successful handoff; the staging ring owns only a bounded extra ref. */
typedef struct {EarlyDrain *e;guint track;gint64 deadline;} QualifiedPush;
static FeedResult qualified_push(GstBuffer *b,gpointer data){
  QualifiedPush *p=data;
  return bounded_feed_census(GST_APP_SRC(p->e->graph[p->track].src),b,p->deadline,&p->e->rt->cancel,&p->e->queue[p->track]);
}
static gboolean qualified_suffix_feed(EarlyDrain *e,Input x[TRACKS],const guint end[TRACKS],gint64 deadline){
  RollingRing ring[TRACKS]={0};
  guint staged[TRACKS],first[TRACKS];gboolean ok=FALSE;
  for(guint k=0;k<TRACKS;k++){
    staged[k]=first[k]=e->cursor[k];
    if(first[k]>end[k]||end[k]>x[k].n)goto done;
  }
  for(;;){
    /* Fill each staging window in FIFO order. Cap failure with existing
     * entries means drain first; an oversized head fails closed. */
    for(guint k=0;k<TRACKS;k++){
      guint limit=k==2?26:16;
      while(staged[k]<end[k]&&ring[k].n<limit){
        GstBuffer *b=x[k].b[staged[k]];
        if(!b||!GST_BUFFER_PTS_IS_VALID(b))goto done;
        if(!rolling_add(&ring[k],b)){
          if(!ring[k].n)goto done;
          break;
        }
        staged[k]++;
      }
    }
    guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
    for(guint j=0;j<TRACKS;j++)if(ring[j].n){
      GstBuffer *b=ring[j].slot[ring[j].head];
      if(e->cursor[j]>=staged[j]||b!=x[j].b[e->cursor[j]])goto done;
      if(GST_BUFFER_PTS(b)<earliest){k=j;earliest=GST_BUFFER_PTS(b);}
    }
    if(k==TRACKS)break;
    QualifiedPush p={e,k,deadline};
    if(!rolling_retire(&ring[k],TRUE,qualified_push,&p))goto done;
    if(!input_retire(&x[k],e->cursor[k],&e->retired_rows,&e->retired_bytes))goto done;
    e->cursor[k]++;
  }
  for(guint k=0;k<TRACKS;k++){
    if(staged[k]!=end[k]||e->cursor[k]!=end[k]||
       ring[k].received!=end[k]-first[k]||!rolling_empty(&ring[k]))goto done;
    g_print("C545D_QUALIFIED_SUFFIX_RING,track=%u,rows=%u,retired=%u,peak_slots=%u,peak_bytes=%" G_GUINT64_FORMAT ",final_slots=0,finite_plan=1,publication=0\n",
      k,ring[k].received,ring[k].retired,ring[k].peak,ring[k].peak_bytes);
  }
  ok=TRUE;
done:
  for(guint k=0;k<TRACKS;k++)rolling_clear(&ring[k]);
  return ok;
}

static gboolean early_open(EarlyDrain *e,Input x[TRACKS],const CompressedStart *startup){
  e->rt->clock=startup->clock;e->rt->full=TRUE;
  memcpy(e->rt->ref,startup->ref,sizeof e->rt->ref);
  memcpy(e->rt->inferred,startup->inferred,sizeof e->rt->inferred);
  const gchar *path=g_getenv("C545D_CI_PRIVATE_MP4_PATH");
  if(path&&(!g_path_is_absolute(path)||g_file_test(path,G_FILE_TEST_EXISTS)||!private_mp4_open(&e->mp4,e->rt,path)))return FALSE;
  for(guint k=0;k<TRACKS;k++){
    e->out[k].retime=e->rt;
    e->out[k].cadence_start=startup->n[k];
    if(!open_graph(&e->graph[k],&x[k],&e->out[k]))return FALSE;
  }
  return early_feed(e,x,startup->n,g_get_monotonic_time()+G_TIME_SPAN_SECOND,FALSE);
}
/* Prefix entries and caps are immutable after startup readiness.
 * The capture thread writes only later entries, never releases prefix
 * ownership until the starter has been joined. No concurrent graph
 * access until the atomic completion flag publishes initialization. */
static gpointer early_start_worker(gpointer data){
  EarlyDrain *e=data;
  gint64 start=g_get_monotonic_time();
  gboolean ok=early_open(e,e->start_input,e->start_plan);
  g_print("C545D_EARLY_START_WORKER,success=%u,elapsed_us=%" G_GINT64_FORMAT ",publication=0\n",
    ok?1u:0u,g_get_monotonic_time()-start);
  g_atomic_int_set(&e->start_state,ok?1:-1);
  return NULL;
}
static void early_join(EarlyDrain *e){
  if(e->starter){g_thread_join(e->starter);e->starter=NULL;}
}
static gboolean early_observe(EarlyDrain *e,guint captured){
  gint state=g_atomic_int_get(&e->start_state);
  if(state<0)return FALSE;
  if(!state)return TRUE;
  guint n[TRACKS]={0};
  for(guint k=0;k<TRACKS;k++){
    /* receive() may be waiting for a bounded output queue while
     * holding this lock. The capture thread must keep polling RTSP. */
    if(!g_mutex_trylock(&e->out[k].lock))return TRUE;
    gboolean good=!e->out[k].bad;
    n[k]=e->out[k].mapped_count;
    g_mutex_unlock(&e->out[k].lock);
    if(!good)return FALSE;
  }
  if(!e->early_decoded&&captured<440&&n[0]&&n[1]&&n[2]){
    e->early_decoded=TRUE;
    g_print("C545D_EARLY_PRIVATE_DRAIN,captured=%u,mapped_left=%u,mapped_right=%u,mapped_audio=%u,publication=0\n",captured,n[0],n[1],n[2]);
  }
  return TRUE;
}
static void early_close(EarlyDrain *e,gboolean success){
  /* Cancel capacity waits first; put downstream in flushing state before
   * stopping upstream callbacks. Keep all appsrc references alive until
   * callbacks have stopped; no EOS is claimed on the failure path. */
  g_atomic_int_set(&e->rt->cancel,1);
  early_join(e);
  /* Failure only: stop admission, then end every initialized output
   * source to release muxer/aggregator waits. These files are PRIVATE
   * and remain unqualified even if EOS arrives. Never use this path to
   * claim a successful recording or to discard a production buffer. */
  if(!success&&e->mp4.p&&e->mp4.bus){
    guint sources=0,eos_accepted=0;
    g_print("C545D_ABORT_DRAIN,stage=eos_begin,publication=0\n");fflush(stdout);
    for(guint k=0;k<TRACKS;k++)if(e->rt->out[k]){
      sources++;
      GstFlowReturn r=gst_app_src_end_of_stream(e->rt->out[k]);
      if(r==GST_FLOW_OK||r==GST_FLOW_EOS)eos_accepted++;
      g_print("C545D_ABORT_DRAIN_SOURCE,track=%u,flow=%d\n",k,(gint)r);fflush(stdout);
    }
    GstMessage *msg=NULL;
    if(sources==TRACKS&&eos_accepted==TRACKS)
      msg=gst_bus_timed_pop_filtered(e->mp4.bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean eos=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS;
    g_print("C545D_ABORT_DRAIN,stage=eos_end,sources=%u,accepted=%u,eos=%u,publication=0\n",sources,eos_accepted,eos?1u:0u);fflush(stdout);
    if(msg)gst_message_unref(msg);
    if(!eos){
      g_print("C545D_ABORT_DRAIN,stage=flush_begin,publication=0\n");fflush(stdout);
      gboolean flushed=gst_element_send_event(e->mp4.p,gst_event_new_flush_start());
      g_print("C545D_ABORT_DRAIN,stage=flush_end,accepted=%u,publication=0\n",flushed?1u:0u);fflush(stdout);
    }
  }
  g_print("C545D_EARLY_CLOSE,stage=output_null_begin\n");fflush(stdout);
  if(e->mp4.p)gst_element_set_state(e->mp4.p,GST_STATE_NULL);
  g_print("C545D_EARLY_CLOSE,stage=output_null_end\n");fflush(stdout);
  for(guint k=0;k<TRACKS;k++){
    g_print("C545D_EARLY_CLOSE,stage=decoder_null_begin,track=%u\n",k);fflush(stdout);
    close_graph(&e->graph[k]);e->out[k].retime=NULL;
    g_print("C545D_EARLY_CLOSE,stage=decoder_null_end,track=%u\n",k);fflush(stdout);
  }
  private_mp4_close(&e->mp4,e->rt);
  g_print("C545D_EARLY_CLOSE,stage=done\n");fflush(stdout);
}

static gboolean live_capture(Input x[TRACKS],Output o[TRACKS],gboolean fault,Input shadow[TRACKS],CompressedStart *startup,EarlyDrain *early){
  const gchar *desc=
    "rtspsrc location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=200 add-reference-timestamp-meta=true name=wide "
    "wide. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay name=vd0 ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=l sync=false max-buffers=8 max-bytes=2097152 drop=false "
    "wide. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay name=ad ! appsink name=u sync=false max-buffers=8 max-bytes=2097152 drop=false "
    "rtspsrc location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=200 add-reference-timestamp-meta=true name=tele "
    "tele. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay name=vd1 ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=r sync=false max-buffers=8 max-bytes=2097152 drop=false "
    "tele. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay ! fakesink sync=false async=false";
  const gchar *names[]={"l","r","u"};
  GError *err=NULL;GstElement *p=gst_parse_launch(desc,&err),*sink[TRACKS]={0};
  Graph g[TRACKS]={0};GstBus *bus=NULL;
  Input startup_view[TRACKS]={0};
  guint64 total=0,held=0;guint rows=0,held_rows=0,derived_audio=0,derived_video=0;
  gint64 first_hold=0,last_hold=0,start=g_get_monotonic_time();
  gboolean ok=FALSE;
  gint64 last_poll=0,max_poll_gap=0,after_start_gap=0;
  PrivateRetime rt={0};g_mutex_init(&rt.lock);
  if(fault)for(guint k=0;k<TRACKS;k++)o[k].retime=&rt;
  SrState sr[2]={0};Attr attr[2]={0};HoldTap taps[2][2]={0};
  GstElement *src[2]={0};GstPad *pads[2][2]={0};gulong tokens[2][2]={0};
  guint large_held=0;guint64 raw_video[2][N]={0},raw_audio[N]={0};
  gboolean recovery_trial=fault&&!g_strcmp0(g_getenv("C545D_CI_SR_RECOVERY"),"window-60-90");
  AudioEvidence *audio=g_new0(AudioEvidence,1);g_mutex_init(&audio->lock);
  GstPad *audio_pad=NULL;gulong audio_token=0;
  for(guint k=0;k<2;k++){g_mutex_init(&sr[k].lock);g_mutex_init(&attr[k].lock);attr[k].sr=&sr[k];}
  if(err||!p){g_printerr("LIVE_PARSE %s\n",err?err->message:"null");goto done;}
  for(guint k=0;k<TRACKS;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(p),names[k]);if(!sink[k])goto done;
  }
  if(fault)for(guint k=0;k<2;k++){
    src[k]=gst_bin_get_by_name(GST_BIN(p),k?"tele":"wide");
    GstElement *depay=gst_bin_get_by_name(GST_BIN(p),k?"vd1":"vd0");
    if(!src[k]||!depay){if(depay)gst_object_unref(depay);goto done;}
    /* CI-only controlled comparison of receiver timestamp policies.
     * The original auto mode is retained as a separate matrix leg. */
    const gchar *mode=g_getenv("C545D_CI_RECEIVER_MODE");
    if(mode&&strcmp(mode,"auto")&&strcmp(mode,"none"))goto done;
    if(mode&&!strcmp(mode,"none"))g_object_set(src[k],"buffer-mode",0,NULL);
    gint actual_mode=-1;g_object_get(src[k],"buffer-mode",&actual_mode,NULL);
    if(actual_mode!=(mode&&!strcmp(mode,"none")?0:3))goto done;
    g_print("C545D_RECEIVER_BUFFER_MODE,track=%u,mode=%d,publication=0\n",k,actual_mode);
    sr[k].new_manager=g_signal_connect(src[k],"new-manager",G_CALLBACK(sr_manager),&sr[k]);
    for(guint t=0;t<2;t++)pads[k][t]=gst_element_get_static_pad(depay,t?"src":"sink");
    gst_object_unref(depay);
    for(guint t=0;t<2;t++){
      if(!pads[k][t])goto done;
      taps[k][t]=(HoldTap){&attr[k],k,t==0};
      tokens[k][t]=gst_pad_add_probe(pads[k][t],GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,hold_probe,&taps[k][t],NULL);
      if(!tokens[k][t])goto done;
    }
  }
  if(fault){
    GstElement *ad=gst_bin_get_by_name(GST_BIN(p),"ad");
    audio_pad=ad?gst_element_get_static_pad(ad,"sink"):NULL;
    if(ad)gst_object_unref(ad);
    if(!audio_pad)goto done;
    audio_token=gst_pad_add_probe(audio_pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,audio_probe,audio,NULL);
    if(!audio_token)goto done;
  }
  bus=gst_element_get_bus(p);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  while(rows<440){
    gint64 now_poll=g_get_monotonic_time();
    if(last_poll){
      max_poll_gap=MAX(max_poll_gap,now_poll-last_poll);
      if(fault&&startup->ready)after_start_gap=MAX(after_start_gap,now_poll-last_poll);
    }
    last_poll=now_poll;
    gboolean progress=FALSE;
    if(g_get_monotonic_time()-start>30*G_TIME_SPAN_SECOND){
      g_printerr("C545D_CAPTURE_DEADLINE,reason=overall,rows=%u,left=%u,right=%u,audio=%u,elapsed_us=%" G_GINT64_FORMAT ",publication=0\n",rows,x[0].n,x[1].n,x[2].n,g_get_monotonic_time()-start);
      goto done;
    }
    if(first_hold&&g_get_monotonic_time()-first_hold>=6*G_TIME_SPAN_SECOND){
      g_printerr("C545D_CAPTURE_DEADLINE,reason=held_window,rows=%u,left=%u,right=%u,audio=%u,elapsed_us=%" G_GINT64_FORMAT ",publication=0\n",rows,x[0].n,x[1].n,x[2].n,g_get_monotonic_time()-first_hold);
      goto done;
    }
    GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);
    if(m){GError *error=NULL;gchar *debug=NULL;gst_message_parse_error(m,&error,&debug);
      g_printerr("LIVE_BUS_ERROR %s\n",error?error->message:"unknown");if(error)g_error_free(error);g_free(debug);gst_message_unref(m);goto done;}
    for(guint k=0;k<TRACKS;k++){
      if(x[k].n==count(k))continue;
      GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
      if(!sample)continue;
      GstBuffer *b=gst_sample_get_buffer(sample);
      GstCaps *caps=gst_sample_get_caps(sample);
      const GstSegment *seg=gst_sample_get_segment(sample);
      guint64 pts=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
      guint64 bytes=0,raw_run=pts;
      /* Do not send backwards compressed PTS to a decoder. In this
       * explicitly isolated no-B-frame fixture, build a provisional
       * continuous private schedule from complete RTP group evidence.
       * Raw identities remain available for the independent oracle. */
      if(recovery_trial&&k==1&&x[k].n>=prefix(k)&&b&&GST_CLOCK_TIME_IS_VALID(pts)){
        guint i=x[k].n;
        EdgeEvidence evidence;
        if(!recovery_pts(&attr[k],raw_video[k][i-1],GST_BUFFER_PTS(b),pts,
             GST_BUFFER_PTS(x[k].b[prefix(k)-1]),i-prefix(k)+1,&pts,&evidence)){
          guint64 anchor=GST_BUFFER_PTS(x[k].b[prefix(k)-1]);
          guint64 delta=gst_util_uint64_scale(i-prefix(k)+1,GST_SECOND,15);
          guint64 candidate=delta<GST_CLOCK_TIME_NONE-anchor?anchor+delta:GST_CLOCK_TIME_NONE;
          g_printerr("RECOVERY_PTS_EVIDENCE_REJECT row=%u raw_run_ns=%" G_GUINT64_FORMAT
            " candidate_ns=%" G_GUINT64_FORMAT " correction_ns=%" G_GUINT64_FORMAT
            " edge_reason=%u limit_ns=500000000\n",i,raw_run,candidate,
            rt_distance(candidate,raw_run),(guint)evidence.reason);
          g_printerr("C545D_RECOVERY_EDGE_DIAG,track=%u,row=%u,reason=%u,prior_pts=%llu,current_pts=%llu,np=%u,nc=%u,pi=%u,ci=%u,all_count=%u,total=%llu,ring_begin=%llu,first=%llu,last=%llu,hits1=%u,hits2=%u,prior_ssrc=%u,current_ssrc=%u,prior_tick=%u,current_tick=%u,prior_seq=%u,current_seq=%u,packet_index=%llu,packet_pts=%llu,packet_ssrc=%u,packet_tick=%u,packet_seq=%u,expected_seq=%u,packet_valid=%u,packet_marker=%u,publication=0\n",
            k,i,(guint)evidence.reason,(unsigned long long)raw_video[k][i-1],(unsigned long long)GST_BUFFER_PTS(b),
            evidence.np,evidence.nc,evidence.pi,evidence.ci,evidence.all_count,(unsigned long long)evidence.total,
            (unsigned long long)evidence.begin,(unsigned long long)evidence.first,(unsigned long long)evidence.last,evidence.hits1,evidence.hits2,
            evidence.prior.ssrc,evidence.current.ssrc,evidence.prior.tick,evidence.current.tick,(guint)evidence.prior.seq,(guint)evidence.current.seq,
            (unsigned long long)evidence.packet_index,(unsigned long long)evidence.packet.pts,evidence.packet.ssrc,evidence.packet.tick,
            (guint)evidence.packet.seq,(guint)evidence.expected_seq,evidence.packet.valid?1u:0u,evidence.packet.marker?1u:0u);
          gst_sample_unref(sample);goto done;
        }
        g_print("C545D_RECOVERY_PTS_ROW,row=%u,original_run_ns=%" G_GUINT64_FORMAT ",private_run_ns=%" G_GUINT64_FORMAT ",publication=0\n",i,raw_run,pts);
      }
      if(!b||!caps||!GST_CLOCK_TIME_IS_VALID(pts)||
         GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||
         (x[k].n&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT))||
         (k==2&&gst_buffer_get_size(b)!=320)||
         (k<2&&GST_BUFFER_DTS_IS_VALID(b)&&GST_BUFFER_DTS(b)!=GST_BUFFER_PTS(b))||
         (x[k].caps&&!gst_caps_is_equal(x[k].caps,caps))||
         (x[k].n&&pts<=GST_BUFFER_PTS(x[k].b[x[k].n-1]))||
         !charge_buffer(b,LIMIT-total,&bytes)){
        g_printerr("LIVE_SAMPLE_REJECT track=%u row=%u size=%" G_GSIZE_FORMAT " pts=%" G_GUINT64_FORMAT " flags=%u\n",k,x[k].n,b?gst_buffer_get_size(b):0,pts,b?(guint)GST_BUFFER_FLAGS(b):0);
        if(b)g_printerr("LIVE_SAMPLE_FLAGS,corrupt=%u,gap=%u,discont=%u,raw_order=%u\n",GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)?1u:0u,GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)?1u:0u,GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)?1u:0u,x[k].n&&raw_run<=GST_BUFFER_PTS(x[k].b[x[k].n-1])?1u:0u);
        if(b&&x[k].n)g_printerr("C545D_SAMPLE_ORDER_REJECT,track=%u,row=%u,raw_run_ns=%" G_GUINT64_FORMAT ",candidate_ns=%" G_GUINT64_FORMAT ",previous_private_ns=%" G_GUINT64_FORMAT ",raw_buffer_pts_ns=%" G_GUINT64_FORMAT ",publication=0\n",k,x[k].n,raw_run,pts,GST_BUFFER_PTS(x[k].b[x[k].n-1]),GST_BUFFER_PTS(b));
        gst_sample_unref(sample);goto done;
      }
      if(fault&&k<2){
        NtpAudit a;RtResult rc=audit_ntp(b,&a);
        if(x[k].n>=prefix(k)&&a.count&&!a.invalid&&!a.caps_diff&&!a.duration_diff){
          guint64 lo=GST_CLOCK_TIME_NONE,hi=0;gpointer it=NULL;GstMeta *m;
          while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
            GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
            if(is_ntp_meta(v)){lo=MIN(lo,v->timestamp);hi=MAX(hi,v->timestamp);}
          }
          g_print("C545D_HOLD_REFERENCE,track=%u,row=%u,pts_ns=%" G_GUINT64_FORMAT ",count=%u,low_ns=%" G_GUINT64_FORMAT ",high_ns=%" G_GUINT64_FORMAT "\n",k,x[k].n,GST_BUFFER_PTS(b),a.count,lo,hi);
        }
        if(rc!=RT_OK&&a.span>500000u){
          if(x[k].n<prefix(k)||a.count<2||a.invalid||a.caps_diff||a.duration_diff){
            gst_sample_unref(sample);goto done;
          }
          large_held++;
          g_print("C545D_HOLD_LARGE,track=%u,row=%u,pts_ns=%" G_GUINT64_FORMAT ",span_ns=%" G_GUINT64_FORMAT "\n",k,x[k].n,GST_BUFFER_PTS(b),a.span);
        }
      }
      if(k<2)raw_video[k][x[k].n]=GST_BUFFER_PTS(b);
      else raw_audio[x[k].n]=GST_BUFFER_PTS(b);
      GstBuffer *copy=gst_buffer_copy(b);
      if(!copy){gst_sample_unref(sample);goto done;}
      GST_BUFFER_PTS(copy)=pts;GST_BUFFER_DTS(copy)=pts;
      /* RTSP depayloaders need not supply duration. Fixture has known
       * PCMA 320 samples/8kHz and H264 15fps, no B-frames. Record derivation. */
      if(!GST_BUFFER_DURATION_IS_VALID(copy)){
        GST_BUFFER_DURATION(copy)=k==2?40*GST_MSECOND:gst_util_uint64_scale(1,GST_SECOND,15);
        if(k==2)derived_audio++;else derived_video++;
      }
      if(!x[k].caps)x[k].caps=gst_caps_ref(caps);
      gst_sample_unref(sample);
      guint i=x[k].n++;
      x[k].b[i]=copy;total+=bytes;rows++;progress=TRUE;
      /* In fault mode the early common-clock graph is the only decoder
       * set during capture. Defer the comparison graph until the finite
       * capture finishes; do not run duplicate H264 decoders alongside
       * the new early compositor/encoder on the hosted runner. Normal
       * mode retains the live-prefix/hold comparison unchanged. */
      if(!fault&&i==0&&!open_graph(&g[k],&x[k],&o[k]))goto done;
      if(i<prefix(k)){
        if(!fault){
          gint64 deadline=MIN(start+30*G_TIME_SPAN_SECOND,g_get_monotonic_time()+G_TIME_SPAN_SECOND);
          if(first_hold)deadline=MIN(deadline,first_hold+6*G_TIME_SPAN_SECOND);
          if(bounded_feed(GST_APP_SRC(g[k].src),copy,deadline,NULL)!=FEED_OK)goto done;
        }
      }else{
        if(i==prefix(k)&&k<2&&!GST_BUFFER_FLAG_IS_SET(copy,GST_BUFFER_FLAG_DELTA_UNIT))goto done;
        gint64 now=g_get_monotonic_time();
        if(!first_hold)first_hold=now;
        last_hold=now;held+=bytes;held_rows++;x[k].charge+=bytes;
      }
    }
    if(fault&&!startup->ready&&x[0].n>prefix(0)&&x[1].n>prefix(1)&&x[2].n>prefix(2)){
      /* Use a private prefix view. Keep every original compressed buffer
       * for the baseline and independent RTP identity evidence. The first
       * held row still follows the existing strict suffix admission rule. */
      for(guint k=0;k<TRACKS;k++){
        startup_view[k].caps=gst_caps_ref(x[k].caps);
        for(guint i=0;i<=prefix(k);i++)
          startup_view[k].b[startup_view[k].n++]=gst_buffer_ref(x[k].b[i]);
      }
      for(guint k=0;k<2;k++)
        if(!shadow_small_range(x,startup_view,&attr[k],&sr[k],raw_video[k],k,0,prefix(k),TRUE)){
          g_printerr("START_SMALL_EVIDENCE_REJECT track=%u\n",k);goto done;
        }
      if(!compressed_start_plan(startup_view,attr,raw_video,startup)){
        g_printerr("COMPRESSED_START_PLAN_REJECT rows=%u/%u/%u\n",x[0].n,x[1].n,x[2].n);goto done;
      }
      g_print("C545D_COMPRESSED_START_READY,rows=%u,planned=168,total_charge=%" G_GUINT64_FORMAT ",elapsed_us=%" G_GINT64_FORMAT ",ref_ns=%" G_GUINT64_FORMAT ",run_ns=%" G_GUINT64_FORMAT ",publication=0\n",
        rows,total,g_get_monotonic_time()-start,startup->clock.ref_anchor,startup->clock.run_anchor);
      early->start_input=startup_view;early->start_plan=startup;
      early->starter=g_thread_new("ci-early-start",early_start_worker,early);
    }
    if(fault&&startup->ready&&!early_observe(early,rows))goto done;
    if(!progress)g_usleep(1000);
  }
  if(fault&&(!startup->ready||!early->early_decoded)){g_printerr("EARLY_DRAIN_NOT_OBSERVED\n");goto done;}
  if(fault){early_join(early);if(g_atomic_int_get(&early->start_state)!=1)goto done;}
  if(held_rows!=275||last_hold-first_hold<4700000||
     g_get_monotonic_time()-first_hold>=6*G_TIME_SPAN_SECOND||total>LIMIT){
    g_printerr("C545D_CAPTURE_HOLD_GATE,held_rows=%u,span_us=%" G_GINT64_FORMAT ",elapsed_us=%" G_GINT64_FORMAT ",charge=%" G_GUINT64_FORMAT ",publication=0\n",held_rows,last_hold-first_hold,g_get_monotonic_time()-first_hold,total);
    goto done;
  }
  /* All three held suffixes must exist before any comparison suffix push.
   * Fault mode uses provisional private header copies in comparison
   * decoders, opened after capture. All their sinks are test-only appsinks;
   * no mux, real output, or publication. Independent evidence is offline.
   * This is not atomic downstream publication on push failure. */
  if(fault&&!shadow_plan(x,shadow,&attr[1],&sr[1],raw_video[1])){
    g_printerr("SHADOW_PLAN_UNQUALIFIED\n");goto done;
  }
  if(fault&&!shadow_left_small(x,shadow,&attr[0],&sr[0],raw_video[0])){g_printerr("LEFT_SMALL_UNQUALIFIED\n");goto done;}
  Input *feed=fault?shadow:x;
  if(fault){
    for(guint k=0;k<TRACKS;k++)for(guint i=0;i<prefix(k);i++)
      if(shadow[k].b[i]!=startup_view[k].b[i]){
        gst_buffer_unref(shadow[k].b[i]);shadow[k].b[i]=gst_buffer_ref(startup_view[k].b[i]);
      }
    /* The early graph has independently drained its startup while RTSP
     * was live. Start the comparison graphs only after capture and
     * shadow qualification; still compare all decoded rows and retain
     * the existing private suffix mapping and exact metadata audits. */
    for(guint k=0;k<TRACKS;k++)if(!open_graph(&g[k],&x[k],&o[k]))goto done;
    guint prefix_cursor[TRACKS]={0};
    gint64 prefix_deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
    for(;;){
      guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
      for(guint j=0;j<TRACKS;j++)if(prefix_cursor[j]<prefix(j)&&GST_BUFFER_PTS(x[j].b[prefix_cursor[j]])<earliest){
        k=j;earliest=GST_BUFFER_PTS(x[j].b[prefix_cursor[j]]);
      }
      if(k==TRACKS)break;
      if(bounded_feed(GST_APP_SRC(g[k].src),shadow[k].b[prefix_cursor[k]],prefix_deadline,NULL)!=FEED_OK)goto done;
      prefix_cursor[k]++;
    }
    g_print("C545D_DEFERRED_COMPARE_PREFIX,rows=165,during_capture=0,publication=0\n");
    guint64 ref[TRACKS],run[TRACKS];
    for(guint k=0;k<TRACKS;k++){
      guint64 lo,hi;guint n;
      GstBuffer *b=feed[k].b[prefix(k)];
      if(!refs(b,&lo,&hi,&n)||n!=1||lo!=hi)goto done;
      ref[k]=lo;run[k]=GST_BUFFER_PTS(b);
    }
    /* CI-only hypothetical common clock. These reference values have
     * NOT been independently certified for all tracks. Never publish. */
    g_mutex_lock(&rt.lock);
    RtResult rc=rt_begin(&rt.clock,1,ref,run,TRUE);
    g_mutex_unlock(&rt.lock);
    if(rc!=RT_OK){g_printerr("PRIVATE_RETIME_BEGIN reason=%u\n",(guint)rc);goto done;}
    g_print("C545D_PRIVATE_RETIME_ANCHOR,ref_ns=%" G_GUINT64_FORMAT ",run_ns=%" G_GUINT64_FORMAT ",trusted_real_domain=0\n",ref[0],run[0]);
  }
  guint cursor[TRACKS];for(guint k=0;k<TRACKS;k++)cursor[k]=prefix(k);
  gint64 drain_deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
  for(guint i=0;i<held_rows;i++){
    guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
    for(guint j=0;j<TRACKS;j++)if(cursor[j]<count(j)&&GST_BUFFER_PTS(feed[j].b[cursor[j]])<earliest){
      earliest=GST_BUFFER_PTS(feed[j].b[cursor[j]]);k=j;
    }
    if(k==TRACKS||bounded_feed(GST_APP_SRC(g[k].src),feed[k].b[cursor[k]++],MIN(drain_deadline,g_get_monotonic_time()+G_TIME_SPAN_SECOND),NULL)!=FEED_OK)goto done;
  }
  for(guint k=0;k<TRACKS;k++)if(gst_app_src_end_of_stream(GST_APP_SRC(g[k].src))!=GST_FLOW_OK)goto done;
  for(guint k=0;k<TRACKS;k++){
    GstMessage *m=gst_bus_timed_pop_filtered(g[k].bus,30*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean good=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;if(m)gst_message_unref(m);
    if(!good||o[k].bad||o[k].n!=count(k))goto done;
  }
  g_print("C545D_LIVE_HOLD_CAPTURE,rows=%u,held_rows=%u,total_charge=%" G_GUINT64_FORMAT ",held_charge=%" G_GUINT64_FORMAT ",span_us=%" G_GINT64_FORMAT ",cap=%u\n",rows,held_rows,total,held,last_hold-first_hold,LIMIT);
  g_print("C545D_RTSP_HOLD_DURATIONS,derived_video=%u,derived_audio=%u\n",derived_video,derived_audio);
  if(fault){
    g_mutex_lock(&audio->lock);
    guint audio_joined=0;
    if(!audio->bad)for(guint i=0;i<count(2);i++){
      guint hits=0;AudioPacket *v=NULL;
      for(guint j=0;j<audio->n;j++)if(audio->packet[j].pts==raw_audio[i]){hits++;v=&audio->packet[j];}
      GstMapInfo m=GST_MAP_INFO_INIT;
      if(hits==1&&v&&o[2].pts[i]==GST_BUFFER_PTS(x[2].b[i])&&gst_buffer_map(x[2].b[i],&m,GST_MAP_READ)){
        gchar *hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,m.data,m.size);
        if(m.size==320&&!strcmp(v->hash,hash)){
          audio_joined++;
          g_print("C545D_EPOCH_AUDIO_JOIN,row=%u,ssrc=%u,tick=%u,seq=%u,decoded_pts_ns=%" G_GUINT64_FORMAT ",sha256=%s\n",
            i,v->ssrc,v->tick,v->seq,o[2].pts[i],hash);
        }
        g_free(hash);gst_buffer_unmap(x[2].b[i],&m);
      }
    }
    g_print("C545D_EPOCH_AUDIO_JOIN_CENSUS,rows=200,joined=%u,overflow_or_invalid=%u\n",audio_joined,audio->bad?1u:0u);
    g_mutex_unlock(&audio->lock);
    for(guint k=0;k<2;k++){
      g_mutex_lock(&attr[k].lock);
      /* Exact parser-to-RTP marker identity for all captured video rows,
       * even before reference metadata. Missing or ambiguous joins stay
       * unqualified; do not infer a marker from row ordinal. */
      guint joined=0;
      if(!attr[k].all_bad)for(guint i=0;i<count(k);i++){
        guint hits=0;StartMarker *match=NULL;
        for(guint j=0;j<attr[k].all_count;j++)if(attr[k].all_markers[j].pts==raw_video[k][i]){
          match=&attr[k].all_markers[j];hits++;
        }
        if(hits==1&&match&&o[k].pts[i]==GST_BUFFER_PTS(x[k].b[i])){
          joined++;
          g_print("C545D_EPOCH_VIDEO_JOIN,track=%u,row=%u,ssrc=%u,tick=%u,seq=%u,decoded_pts_ns=%" G_GUINT64_FORMAT "\n",
            k,i,match->ssrc,match->tick,match->seq,o[k].pts[i]);
        }
      }
      g_print("C545D_EPOCH_VIDEO_JOIN_CENSUS,track=%u,rows=%u,joined=%u,overflow_or_invalid=%u\n",
        k,count(k),joined,attr[k].all_bad?1u:0u);
      StartEdge *e=&attr[k].startup;
      o[k].start_edge_verified=start_edge_ok(e,raw_video[k][0],raw_video[k][1])&&
        !GST_BUFFER_FLAG_IS_SET(x[k].b[0],GST_BUFFER_FLAG_DELTA_UNIT)&&
        o[k].pts[0]==GST_BUFFER_PTS(x[k].b[0])&&o[k].pts[1]==GST_BUFFER_PTS(x[k].b[1]);
      g_print("C545D_START_EDGE,track=%u,verified=%u,markers=%u,bad=%u,ssrc=%u,tick0=%u,tick1=%u,seq0=%u,seq1=%u,physical_sync_proof=0\n",
        k,o[k].start_edge_verified?1u:0u,e->n,e->bad?1u:0u,e->marker[0].ssrc,e->marker[0].tick,e->marker[1].tick,e->marker[0].seq,e->marker[1].seq);
      g_mutex_unlock(&attr[k].lock);
    }
    for(guint k=0;k<TRACKS;k++){
      guint present=0,exact=0,missing=0,ambiguous=0,input_missing=0;
      for(guint i=prefix(k);i<count(k);i++){
        guint64 lo=0,hi=0;guint n=0;
        gboolean valid=refs(shadow[k].b[i],&lo,&hi,&n);
        if(!valid)input_missing++;
        if(!o[k].ref_count[i])missing++;
        else if(o[k].ref_count[i]!=1||o[k].ref_lo[i]!=o[k].ref_hi[i]||
                !o[k].ref_lo[i]||!GST_CLOCK_TIME_IS_VALID(o[k].ref_hi[i]))ambiguous++;
        else{
          present++;
          if(valid&&n==1&&lo==hi&&lo==o[k].ref_lo[i]&&
             GST_BUFFER_PTS(shadow[k].b[i])==o[k].pts[i])exact++;
        }
      }
      g_print("C545D_PRIVATE_RESUME_META,track=%u,rows=%u,present=%u,exact=%u,missing=%u,ambiguous=%u,input_missing=%u,physical_sync_proof=0\n",
        k,count(k)-prefix(k),present,exact,missing,ambiguous,input_missing);
    }
    for(guint k=0;k<TRACKS;k++){
      guint64 max_shift=0,max_step_error=0;
      if(o[k].mapped_count!=count(k)-prefix(k))goto done;
      for(guint i=prefix(k);i<count(k);i++){
        guint64 lo,hi;guint n;
        if(!refs(shadow[k].b[i],&lo,&hi,&n)||n!=1||lo!=hi||
           o[k].ref_count[i]!=1||o[k].ref_lo[i]!=lo||o[k].ref_hi[i]!=lo||
           GST_BUFFER_PTS(shadow[k].b[i])!=o[k].pts[i])goto done;
        guint64 expected;
        if(!rt_translate(rt.clock.run_anchor,rt.clock.ref_anchor,lo,&expected)||
           expected!=o[k].mapped[i])goto done;
        max_shift=MAX(max_shift,rt_distance(expected,o[k].pts[i]));
        if(i>prefix(k)){
          if(expected<=o[k].mapped[i-1])goto done;
          max_step_error=MAX(max_step_error,rt_distance(expected-o[k].mapped[i-1],o[k].duration[i-1]));
        }
        g_print("C545D_PRIVATE_RETIME_ROW,track=%u,row=%u,ref_ns=%" G_GUINT64_FORMAT ",old_pts_ns=%" G_GUINT64_FORMAT ",mapped_ns=%" G_GUINT64_FORMAT "\n",k,i,lo,o[k].pts[i],expected);
      }
      /* Prefix has not been retimed: measure the splice, not a release gate. */
      guint i=prefix(k);
      guint64 prior_end=o[k].pts[i-1]+o[k].duration[i-1];
      g_print("C545D_PRIVATE_RETIME_TRACK,track=%u,rows=%u,max_shift_ns=%" G_GUINT64_FORMAT ",max_step_error_ns=%" G_GUINT64_FORMAT ",prefix_splice_error_ns=%" G_GUINT64_FORMAT ",publication=0\n",
        k,o[k].mapped_count,max_shift,max_step_error,rt_distance(o[k].mapped[i],prior_end));
    }
    g_print("C545D_PRIVATE_RETIME_PASS,rows=275,common_anchor=1,physical_sync_proof=0,publication=0\n");
    g_print("C545D_HOLD_FAULT_PRIVATE_RESUME,large=%u,held_rows=%u,private_suffix_pushed=%u,decoder_restarts=0,eos=1,publication=0\n",large_held,held_rows,held_rows);
  }
  ok=TRUE;
done:
  if(!ok)g_printerr("LIVE_CAPTURE_FAIL rows=%u held=%u charge=%" G_GUINT64_FORMAT "\n",rows,held_rows,total);
  if(fault)g_print("C545D_CAPTURE_POLL_GAP,max_us=%" G_GINT64_FORMAT ",after_start_us=%" G_GINT64_FORMAT ",rows=%u,publication=0\n",
    max_poll_gap,after_start_gap,rows);
  if(!ok)g_atomic_int_set(&early->rt->cancel,1);
  g_print("C545D_CAPTURE_CLOSE,stage=rtsp_null_begin,ok=%u\n",ok?1u:0u);fflush(stdout);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  g_print("C545D_CAPTURE_CLOSE,stage=rtsp_null_end\n");fflush(stdout);
  early_join(early);
  g_print("C545D_CAPTURE_CLOSE,stage=starter_joined\n");fflush(stdout);
  for(guint k=0;k<TRACKS;k++)input_clear(&startup_view[k]);
  if(audio_pad){if(audio_token)gst_pad_remove_probe(audio_pad,audio_token);gst_object_unref(audio_pad);}
  g_mutex_clear(&audio->lock);g_free(audio);
  for(guint k=0;k<2;k++){
    for(guint t=0;t<2;t++)if(pads[k][t]){
      if(tokens[k][t])gst_pad_remove_probe(pads[k][t],tokens[k][t]);gst_object_unref(pads[k][t]);
    }
    sr_close(&sr[k],src[k],k);
    if(src[k])gst_object_unref(src[k]);
    g_mutex_clear(&attr[k].lock);
  }
  for(guint k=0;k<TRACKS;k++){close_graph(&g[k]);o[k].retime=NULL;if(sink[k])gst_object_unref(sink[k]);}
  g_print("C545D_CAPTURE_CLOSE,stage=probes_and_compare_closed\n");fflush(stdout);
  g_mutex_clear(&rt.lock);
  if(bus)gst_object_unref(bus);
  if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  return ok;
}

/* Plan a single epoch across the entire private replay. Initial rows
 * without NTP metadata are explicitly provisional duration backfill.
 * No independent source-time evidence for that prefix: never publish.
 * Later missing/ambiguous references and >500us mapped cadence fail. */
static gboolean full_epoch_plan(Output o[TRACKS],PrivateRetime *rt){
  guint64 anchors[TRACKS],runs[TRACKS],shift=0;
  guint inferred_count[TRACKS]={0};
  /* Preserve every decoded timing row BEFORE the first failure, including
   * pre-SR prefix. Bounded 440 numeric rows, owned synthetic CI only. */
  for(guint k=0;k<TRACKS;k++)for(guint i=0;i<count(k);i++)
    g_print("C545D_FULL_EPOCH_INPUT,track=%u,row=%u,pts_ns=%" G_GUINT64_FORMAT ",duration_ns=%" G_GUINT64_FORMAT ",refs=%u,lo_ns=%" G_GUINT64_FORMAT ",hi_ns=%" G_GUINT64_FORMAT "\n",k,i,o[k].pts[i],o[k].duration[i],o[k].ref_count[i],o[k].ref_lo[i],o[k].ref_hi[i]);
  for(guint k=0;k<TRACKS;k++){
    guint n=count(k),first=0;
    while(first<n&&!o[k].ref_count[first])first++;
    if(first>prefix(k)||first==n){g_printerr("FULL_EPOCH_START_MISSING track=%u first=%u prefix=%u\n",k,first,prefix(k));return FALSE;}
    for(guint i=first;i<n;i++){
      if(o[k].ref_count[i]!=1||!o[k].ref_lo[i]||o[k].ref_lo[i]!=o[k].ref_hi[i]||
         !GST_CLOCK_TIME_IS_VALID(o[k].ref_lo[i])){g_printerr("FULL_EPOCH_REFERENCE track=%u row=%u count=%u\n",k,i,o[k].ref_count[i]);return FALSE;}
      rt->ref[k][i]=o[k].ref_lo[i];
    }
    for(guint i=first;i>0;i--){
      guint j=i-1;guint64 d=o[k].duration[j];
      gboolean startup_edge=k<2&&j==0&&o[k].start_edge_verified;
      if(!d||d>=rt->ref[k][i]||o[k].pts[i]<=o[k].pts[j]||
         (!startup_edge&&rt_distance(o[k].pts[i]-o[k].pts[j],d)>5*GST_MSECOND)){
        g_printerr("FULL_EPOCH_BACKFILL track=%u row=%u pts_ns=%" G_GUINT64_FORMAT ",next_pts_ns=%" G_GUINT64_FORMAT ",duration_ns=%" G_GUINT64_FORMAT "\n",k,j,o[k].pts[j],o[k].pts[i],d);return FALSE;}
      if(startup_edge&&rt_distance(o[k].pts[i]-o[k].pts[j],d)>5*GST_MSECOND)
        g_print("C545D_START_EDGE_PROVISIONAL,track=%u,pts_error_ns=%" G_GUINT64_FORMAT ",rtp_step=6000,physical_sync_proof=0,publication=0\n",
          k,rt_distance(o[k].pts[i]-o[k].pts[j],d));
      rt->ref[k][j]=rt->ref[k][i]-d;
      rt->inferred[k][j]=TRUE;inferred_count[k]++;
    }
    for(guint i=1;i<n;i++){
      guint64 a=rt->ref[k][i-1],b=rt->ref[k][i],d=o[k].duration[i-1];
      if(!d||b<=a||rt_distance(b-a,d)>500000u){
        g_printerr("FULL_EPOCH_CADENCE track=%u row=%u error_ns=%" G_GUINT64_FORMAT "\n",k,i,b>a?rt_distance(b-a,d):G_MAXUINT64);
        return FALSE;
      }
    }
    anchors[k]=rt->ref[k][prefix(k)];runs[k]=o[k].pts[prefix(k)];
    g_print("C545D_FULL_EPOCH_START,track=%u,first_observed=%u,inferred=%u,physical_sync_proof=0\n",k,first,inferred_count[k]);
  }
  /* Keep suffix anchor, add only ONE shared nonnegative epoch shift if
   * necessary for earlier frames. Never independently zero tracks. */
  for(guint k=0;k<TRACKS;k++){
    guint64 first=rt->ref[k][0];
    if(first<anchors[0]&&anchors[0]-first>runs[0])
      shift=MAX(shift,anchors[0]-first-runs[0]);
  }
  for(guint k=0;k<TRACKS;k++){
    if(shift>=GST_CLOCK_TIME_NONE-runs[k])return FALSE;
    runs[k]+=shift;
  }
  RtResult rc=rt_begin(&rt->clock,1,anchors,runs,TRUE);
  if(rc!=RT_OK){g_printerr("FULL_EPOCH_ANCHOR_REJECT reason=%u\n",(guint)rc);return FALSE;}
  rt->full=TRUE;
  g_print("C545D_FULL_EPOCH_ANCHOR,ref_ns=%" G_GUINT64_FORMAT ",run_ns=%" G_GUINT64_FORMAT ",shared_shift_ns=%" G_GUINT64_FORMAT ",trusted_real_domain=0\n",anchors[0],runs[0],shift);
  return TRUE;
}
/* Isolated short output experiment. No file is published, installed or
 * used for real recording. Raw appsrc payload caps are separate from
 * compressed capture cap, not a bound on total process memory. */

static gboolean private_mp4_open(PrivateMp4 *m,PrivateRetime *rt,const gchar *path){
  GError *err=NULL;
  m->p=gst_parse_launch(
    "compositor name=m background=black sink_0::xpos=0 sink_1::xpos=1280 ! "
    "video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! "
    "queue max-size-buffers=12 max-size-bytes=0 max-size-time=0 ! "
    "x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! "
    "video/x-h264,profile=high ! h264parse ! tee name=vt "
    "vt. ! queue max-size-buffers=0 max-size-bytes=8388608 max-size-time=0 ! mux.video_0 "
    "vt. ! queue max-size-buffers=0 max-size-bytes=8388608 max-size-time=0 ! split.video "
    "mp4mux name=mux ! filesink name=dest sync=false "
    "splitmuxsink name=split max-size-time=2000000000 max-size-bytes=0 async-finalize=false send-keyframe-requests=true "
    "appsrc name=o0 format=time is-live=false block=false max-bytes=33554432 leaky-type=none caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! "
    "m.sink_0 "
    "appsrc name=o1 format=time is-live=false block=false max-bytes=33554432 leaky-type=none caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! "
    "m.sink_1 "
    "appsrc name=o2 format=time is-live=false block=false max-bytes=1048576 leaky-type=none caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! "
    "audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! audioconvert ! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! "
    "tee name=at "
    "at. ! queue max-size-buffers=0 max-size-bytes=4194304 max-size-time=0 ! mux.audio_0 "
    "at. ! queue max-size-buffers=0 max-size-bytes=4194304 max-size-time=0 ! split.audio_0",&err);
  if(err){g_printerr("PRIVATE_MP4_PARSE %s\n",err->message);g_error_free(err);return FALSE;}
  if(!m->p)return FALSE;
  GstElement *dest=gst_bin_get_by_name(GST_BIN(m->p),"dest");
  if(!dest)return FALSE;
  g_object_set(dest,"location",path,NULL);gst_object_unref(dest);
  GstElement *split=gst_bin_get_by_name(GST_BIN(m->p),"split");
  if(!split)return FALSE;
  gchar *pattern=g_strconcat(path,".part-%03d.mp4",NULL);
  g_object_set(split,"location",pattern,NULL);
  g_free(pattern);gst_object_unref(split);
  for(guint k=0;k<TRACKS;k++){
    gchar name[8];g_snprintf(name,sizeof name,"o%u",k);
    GstElement *e=gst_bin_get_by_name(GST_BIN(m->p),name);
    if(!e)return FALSE;
    rt->out[k]=GST_APP_SRC(e);
  }
  m->bus=gst_element_get_bus(m->p);
  rt->out_deadline=g_get_monotonic_time()+60*G_TIME_SPAN_SECOND;
  return gst_element_set_state(m->p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
}
static gboolean private_mp4_finish(PrivateMp4 *m,PrivateRetime *rt){
  for(guint k=0;k<TRACKS;k++)
    if(gst_app_src_end_of_stream(rt->out[k])!=GST_FLOW_OK)return FALSE;
  gint64 deadline=g_get_monotonic_time()+45*G_TIME_SPAN_SECOND;
  GstMessage *msg=NULL;guint opened=0,closed=0;
  while(g_get_monotonic_time()<deadline){
    gint64 remaining=deadline-g_get_monotonic_time();
    if(remaining<=0)break;
    msg=gst_bus_timed_pop_filtered(m->bus,(GstClockTime)remaining*1000,
      GST_MESSAGE_EOS|GST_MESSAGE_ERROR|GST_MESSAGE_ELEMENT);
    if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_ELEMENT)break;
    const GstStructure *st=gst_message_get_structure(msg);
    if(st&&(gst_structure_has_name(st,"splitmuxsink-fragment-opened")||
            gst_structure_has_name(st,"splitmuxsink-fragment-closed"))){
      gboolean close=gst_structure_has_name(st,"splitmuxsink-fragment-closed");
      guint64 t=GST_CLOCK_TIME_NONE;
      gst_structure_get_uint64(st,"running-time",&t);
      if(close)closed++;else opened++;
      g_print("C545D_PRIVATE_SPLIT_EVENT,closed=%u,index=%u,running_ns=%" G_GUINT64_FORMAT "\n",close?1u:0u,close?closed-1:opened-1,t);
    }
    gst_message_unref(msg);msg=NULL;
  }
  gboolean ok=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS&&opened==closed&&closed>=2&&closed<=8;
  g_print("C545D_PRIVATE_SPLIT_CENSUS,opened=%u,closed=%u,eos=%u,publication=0\n",
    opened,closed,msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS?1u:0u);
  if(msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR){
    GError *err=NULL;gchar *debug=NULL;gst_message_parse_error(msg,&err,&debug);
    g_printerr("PRIVATE_MP4_ERROR %s\n",err?err->message:"unknown");
    if(err)g_error_free(err);g_free(debug);
  }
  if(msg)gst_message_unref(msg);
  return ok;
}
static void private_mp4_close(PrivateMp4 *m,PrivateRetime *rt){
  if(m->p)gst_element_set_state(m->p,GST_STATE_NULL);
  for(guint k=0;k<TRACKS;k++)if(rt->out[k])gst_object_unref(rt->out[k]);
  if(m->bus)gst_object_unref(m->bus);
  if(m->p)gst_object_unref(m->p);
}

static gboolean full_epoch_replay(Input shadow[TRACKS],Output original[TRACKS],EarlyDrain *early,const CompressedStart *startup){
  PrivateRetime *rt=g_new0(PrivateRetime,1);
  Output *replay=early->out;
  gboolean ok=FALSE;
  const gchar *path=g_getenv("C545D_CI_PRIVATE_MP4_PATH");
  if(!full_epoch_plan(original,rt)){g_printerr("FULL_EPOCH_PLAN_UNQUALIFIED\n");goto done;}
  if(!startup->ready||startup->clock.ref_anchor!=rt->clock.ref_anchor||
     startup->clock.run_anchor!=rt->clock.run_anchor){
    g_printerr("COMPRESSED_START_ANCHOR_CHANGED\n");goto done;
  }
  for(guint k=0;k<TRACKS;k++){
    guint64 max_delta=0;
    for(guint i=0;i<startup->n[k];i++){
      guint64 delta=rt_distance(startup->ref[k][i],rt->ref[k][i]);
      if(startup->inferred[k][i]!=rt->inferred[k][i]||delta>500000u||
         (!startup->inferred[k][i]&&delta)){
        g_printerr("COMPRESSED_START_DECODE_MISMATCH track=%u row=%u delta_ns=%" G_GUINT64_FORMAT "\n",k,i,delta);goto done;
      }
      max_delta=MAX(max_delta,delta);
    }
    g_print("C545D_COMPRESSED_START_DECODE_MATCH,track=%u,rows=%u,max_delta_ns=%" G_GUINT64_FORMAT "\n",k,startup->n[k],max_delta);
  }
  /* Independent streaming-style suffix census on already decoded
   * evidence. Verify exactly the finite planner's reference sequence.
   * This cannot establish that repaired metadata was available live. */
  for(guint k=0;k<TRACKS;k++){
    CadenceCursor cursor={0};
    guint n=startup->n[k];
    if(!n||!cadence_seed(&cursor,n,startup->ref[k][n-1],original[k].duration[n-1]))goto done;
    for(guint i=n;i<count(k);i++){
      if(!cadence_next(&cursor,i,original[k].ref_count[i],original[k].ref_lo[i],original[k].ref_hi[i],original[k].duration[i])||
         cursor.last_ref!=rt->ref[k][i]){g_printerr("INCREMENTAL_CADENCE_MISMATCH track=%u row=%u\n",k,i);goto done;}
    }
    g_print("C545D_INCREMENTAL_CADENCE_MATCH,track=%u,suffix=%u,total=%" G_GUINT64_FORMAT ",constant_state=1,publication=0\n",k,count(k)-n,cursor.rows);
  }
  /* Actually use the earlier fixed clock for the output trial. The
   * decoded schedule must agree; inferred rows retain the early plan.
   * No re-anchoring after learning the suffix. */
  /* Keep the finite planner solely as an independent oracle. Do not
   * prepopulate any suffix timestamp in the actual output graph. */
  g_mutex_lock(&early->rt->lock);
  gboolean empty_suffix=TRUE;
  for(guint k=0;k<TRACKS;k++)for(guint i=startup->n[k];i<N;i++){
    if(early->rt->ref[k][i]||early->rt->inferred[k][i])empty_suffix=FALSE;
  }
  g_mutex_unlock(&early->rt->lock);
  if(!empty_suffix)goto done;
  g_print("C545D_SUFFIX_PLAN_ISOLATED,rows=272,preloaded=0,finite_oracle=1,publication=0\n");
  for(guint k=0;k<TRACKS;k++)for(guint i=0;i<startup->n[k];i++)
    rt->ref[k][i]=startup->ref[k][i];
  g_print("C545D_COMPRESSED_START_FIXED,rows=168,anchor_unchanged=1,publication=0\n");
  guint end[TRACKS];for(guint k=0;k<TRACKS;k++)end[k]=count(k);
  /* Startup shadow entries were already accepted via the private prefix
   * view, and the independent comparison graph has completed. */
  for(guint k=0;k<TRACKS;k++){
    if(early->cursor[k]!=startup->n[k])goto done;
    for(guint i=0;i<early->cursor[k];i++)
      if(!input_retire(&shadow[k],i,&early->retired_rows,&early->retired_bytes))goto done;
  }
  if(early->retired_rows!=168)goto done;
  g_print("C545D_SHADOW_RETIRE_PREFIX,rows=%u,bytes=%" G_GUINT64_FORMAT ",publication=0\n",early->retired_rows,early->retired_bytes);
  if(!qualified_suffix_feed(early,shadow,end,g_get_monotonic_time()+5*G_TIME_SPAN_SECOND))goto done;
  for(guint k=0;k<TRACKS;k++)for(guint i=0;i<shadow[k].n;i++)if(shadow[k].b[i])goto done;
  if(early->retired_rows!=440)goto done;
  g_print("C545D_SHADOW_RETIRE_ALL,rows=%u,bytes=%" G_GUINT64_FORMAT ",owned_slots=0,publication=0\n",early->retired_rows,early->retired_bytes);
  for(guint k=0;k<TRACKS;k++)if(gst_app_src_end_of_stream(GST_APP_SRC(early->graph[k].src))!=GST_FLOW_OK)goto done;
  for(guint k=0;k<TRACKS;k++){
    GstMessage *m=gst_bus_timed_pop_filtered(early->graph[k].bus,30*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean good=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;if(m)gst_message_unref(m);
    if(!good||replay[k].bad||replay[k].n!=count(k))goto done;
    if(!feed_census_done(GST_APP_SRC(early->graph[k].src),&early->queue[k],count(k),0,k))goto done;
  }
  g_print("C545D_EARLY_PRIVATE_DRAIN_CONTINUED,rows=440,decoder_restarts=0,publication=0\n");
  for(guint k=0;k<TRACKS;k++){
    guint64 step=0,splice=0;
    if(replay[k].mapped_count!=count(k)||!replay[k].cadence.ready||
       replay[k].cadence.rows!=count(k)||replay[k].cadence.last_ref!=rt->ref[k][count(k)-1]||
       replay[k].cadence.last_duration!=original[k].duration[count(k)-1])goto done;
    g_print("C545D_DECODE_CADENCE_PASS,track=%u,rows=%" G_GUINT64_FORMAT ",suffix=%u,constant_state=1,publication=0\n",
      k,replay[k].cadence.rows,count(k)-startup->n[k]);
    for(guint i=0;i<count(k);i++){
      guint64 expected;
      if(!rt_translate(rt->clock.run_anchor,rt->clock.ref_anchor,rt->ref[k][i],&expected)||
         replay[k].mapped[i]!=expected||replay[k].pts[i]!=original[k].pts[i]||
         replay[k].duration[i]!=original[k].duration[i]||strcmp(replay[k].digest[i],original[k].digest[i]))goto done;
      g_print("%s,track=%u,row=%u,decoded_pts_ns=%" G_GUINT64_FORMAT ",reference_ns=%" G_GUINT64_FORMAT ",mapped_ns=%" G_GUINT64_FORMAT ",inferred=%u\n",
        k==2?"C545D_EPOCH_AUDIO_MAP":"C545D_EPOCH_VIDEO_MAP",k,i,replay[k].pts[i],rt->ref[k][i],expected,rt->inferred[k][i]?1u:0u);
      if(i){
        if(expected<=replay[k].mapped[i-1])goto done;
        guint64 e=rt_distance(expected-replay[k].mapped[i-1],replay[k].duration[i-1]);
        if(e>500000u)goto done;
        step=MAX(step,e);if(i==prefix(k))splice=e;
      }
    }
    g_print("C545D_FULL_EPOCH_TRACK,track=%u,rows=%u,max_step_ns=%" G_GUINT64_FORMAT ",splice_ns=%" G_GUINT64_FORMAT ",publication=0\n",k,count(k),step,splice);
  }
  g_print("C545D_FULL_EPOCH_PASS,rows=440,common_anchor=1,gate_ns=500000,physical_sync_proof=0,publication=0\n");
  if(path){
    if(!private_mp4_finish(&early->mp4,early->rt))goto done;
    for(guint k=0;k<TRACKS;k++)if(!feed_census_done(early->rt->out[k],&early->rt->queue[k],count(k),1,k))goto done;
    g_print("C545D_PRIVATE_MP4_EOS,rows=440,publication=0\n");
  }
  ok=TRUE;
done:
  g_free(rt);return ok;
}

int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 3;
  gboolean fault=argc==2&&!strcmp(argv[1],"fault");
  if(argc!=1&&!fault)return 3;
  gst_init(&argc,&argv);
  if(!fault&&(!cadence_selftest()||!input_retire_selftest()||!start_edge_selftest()||!shadow_left_selftest()||!shadow_start_small_selftest()||!recovery_pts_selftest()||!saved_recovery_selftest())){gst_deinit();return 4;}
  Input x[TRACKS]={0},shadow[TRACKS]={0};Output *live=g_new0(Output,TRACKS),*base=g_new0(Output,TRACKS);
  gboolean ok=FALSE;
  EarlyDrain early={0};
  early.rt=g_new0(PrivateRetime,1);g_mutex_init(&early.rt->lock);
  early.out=g_new0(Output,TRACKS);
  for(guint k=0;k<TRACKS;k++){
    early.out[k].track=k;g_mutex_init(&early.out[k].lock);g_cond_init(&early.out[k].cond);
    live[k].track=base[k].track=k;
    g_mutex_init(&live[k].lock);g_cond_init(&live[k].cond);
    g_mutex_init(&base[k].lock);g_cond_init(&base[k].cond);
  }
  CompressedStart startup={0};
  if(!live_capture(x,live,fault,shadow,&startup,&early))goto done;
  if(!decode_all(x,base,FALSE))goto done;
  for(guint k=0;k<TRACKS;k++)for(guint i=0;i<count(k);i++){
    if(live[k].pts[i]!=base[k].pts[i]||live[k].duration[i]!=base[k].duration[i]||
       strcmp(live[k].digest[i],base[k].digest[i])){
      g_printerr("LIVE_COMPARE_FAIL track=%u row=%u\n",k,i);goto done;
    }
  }
  if(fault){
    guint retired=0;guint64 bytes=0;
    for(guint k=0;k<TRACKS;k++)for(guint i=0;i<x[k].n;i++)
      if(!input_retire(&x[k],i,&retired,&bytes))goto done;
    if(retired!=440)goto done;
    g_print("C545D_CAPTURE_RETIRE_ALL,rows=%u,bytes=%" G_GUINT64_FORMAT ",owned_slots=0,publication=0\n",retired,bytes);
    g_print("C545D_SHADOW_DECODE_PASS,hash_match=440,pts_match=440,duration_match=440,publication=0\n");
    if(!full_epoch_replay(shadow,live,&early,&startup))goto done;
  }
  else g_print("C545D_RTSP_HOLD_PASS,tracks=3,video_frames=240,audio_buffers=200,hash_match=440,pts_match=440,duration_match=440,live_rtsp=1,sr_repair=0\n");
  ok=TRUE;
done:
  early_close(&early,ok);
  for(guint k=0;k<TRACKS;k++){
    g_cond_clear(&early.out[k].cond);g_mutex_clear(&early.out[k].lock);
    input_clear(&shadow[k]);input_clear(&x[k]);g_cond_clear(&live[k].cond);g_mutex_clear(&live[k].lock);
    g_cond_clear(&base[k].cond);g_mutex_clear(&base[k].lock);
  }
  g_free(early.out);g_mutex_clear(&early.rt->lock);g_free(early.rt);
  g_free(live);g_free(base);gst_deinit();return ok?0:1;
}
