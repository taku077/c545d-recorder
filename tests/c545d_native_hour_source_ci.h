/* Opt-in hosted CI source timing fixture. Three tracks share a GstClock
 * epoch, not their independently negotiated RTSP running-time zero. */
#include <gst/video/video.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include "c545d_audio_identity_ci.h"
/* Dedicated owned Windows loopback fixture only. Counts at payloader boundary,
 * not a wire capture. The receiver never receives this target or request path. */
#ifdef G_OS_WIN32
#include <windows.h>
static guint upstream_target=3,upstream_attached;
static gint upstream_active;
static GMutex upstream_lock;
static guint64 upstream_sent[3],upstream_dropped[3];
static const gchar *upstream_request,*upstream_restore;
static guint upstream_attach_count[3];
static gboolean upstream_restore_bad;
static void upstream_old_unprepared(GstRTSPMedia *media,gpointer data){
  (void)media;
  guint mask=GPOINTER_TO_UINT(data);
  g_mutex_lock(&upstream_lock);
  if(g_atomic_int_get(&upstream_active)!=1||(upstream_attached&mask)!=mask)
    upstream_restore_bad=TRUE;
  else upstream_attached&=~mask;
  g_print("C545D_UPSTREAM_UNPREPARED,mask=%u,remaining=%u,valid=%u,publication=0\n",
    mask,upstream_attached,(guint)!upstream_restore_bad);
  fflush(stdout);g_mutex_unlock(&upstream_lock);
}
static gboolean upstream_configure(void){
  const gchar *track=g_getenv("C545D_CI_UPSTREAM_TRACK");
  upstream_request=g_getenv("C545D_CI_UPSTREAM_REQUEST");
  upstream_restore=g_getenv("C545D_CI_UPSTREAM_RESTORE");
  if(!track&&!upstream_request&&!upstream_restore)return TRUE;
  if(!track||strlen(track)!=1||track[0]<'0'||track[0]>'2'||!upstream_request||
     !g_path_is_absolute(upstream_request)||g_file_test(upstream_request,G_FILE_TEST_EXISTS))return FALSE;
  if(upstream_restore&&(g_strcmp0(track,"2")||!g_path_is_absolute(upstream_restore)||
      !g_strcmp0(upstream_request,upstream_restore)||g_file_test(upstream_restore,G_FILE_TEST_EXISTS)))return FALSE;
  upstream_target=(guint)(track[0]-'0');return TRUE;
}
static GstPadProbeReturn upstream_source_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;
  guint k=GPOINTER_TO_UINT(data);
  guint n=0;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)n=1;
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST)
    n=gst_buffer_list_length(GST_PAD_PROBE_INFO_BUFFER_LIST(info));
  g_mutex_lock(&upstream_lock);
  gboolean drop=g_atomic_int_get(&upstream_active)==1&&k==upstream_target;
  if(drop)upstream_dropped[k]+=n;else upstream_sent[k]+=n;
  g_mutex_unlock(&upstream_lock);
  return drop?GST_PAD_PROBE_DROP:GST_PAD_PROBE_OK;
}
static gboolean upstream_attach(GstElement *bin,const gchar *name,guint k){
  if(upstream_target>=3)return TRUE;
  GstElement *el=gst_bin_get_by_name_recurse_up(GST_BIN(bin),name);
  GstPad *pad=el?gst_element_get_static_pad(el,"src"):NULL;
  if(el)gst_object_unref(el);
  if(!pad)return FALSE;
  g_mutex_lock(&upstream_lock);
  gboolean unique=!(upstream_attached&(1u<<k));
  if(upstream_restore){
    gint state=g_atomic_int_get(&upstream_active);
    unique=unique&&!upstream_restore_bad&&
      ((state==0&&upstream_attach_count[k]==0)||(state==2&&upstream_attach_count[k]==1));
    if(!unique)upstream_restore_bad=TRUE;
  }
  if(unique)upstream_attached|=1u<<k;
  g_mutex_unlock(&upstream_lock);
  gulong token=unique?gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
    upstream_source_probe,GUINT_TO_POINTER(k),NULL):0;
  gst_object_unref(pad);
  if(upstream_restore){
    g_mutex_lock(&upstream_lock);
    if(token)upstream_attach_count[k]++;else upstream_restore_bad=TRUE;
    g_print("C545D_UPSTREAM_ATTACH,track=%u,generation=%u,valid=%u,publication=0\n",
      k,upstream_attach_count[k],(guint)!upstream_restore_bad);
    fflush(stdout);g_mutex_unlock(&upstream_lock);
  }
  return token!=0;
}
static gboolean upstream_poll(gpointer unused){
  (void)unused;
  g_mutex_lock(&upstream_lock);
  guint64 tick=GetTickCount64();
  if(!g_atomic_int_get(&upstream_active)&&upstream_attached==7&&g_file_test(upstream_request,G_FILE_TEST_IS_REGULAR)){
    g_atomic_int_set(&upstream_active,1);
    g_print("C545D_UPSTREAM_SOURCE_CUT,tick_ms=%llu,track=%u\n",(unsigned long long)tick,upstream_target);
  }
  if(upstream_restore&&g_atomic_int_get(&upstream_active)==1&&
     g_file_test(upstream_restore,G_FILE_TEST_IS_REGULAR)&&!upstream_restore_bad&&
     upstream_attached==0&&upstream_dropped[2]>0&&
     upstream_attach_count[0]==1&&upstream_attach_count[1]==1&&upstream_attach_count[2]==1){
    g_atomic_int_set(&upstream_active,2);
    g_print("C545D_UPSTREAM_RESTORED,tick_ms=%llu,old_inactive=1,sent_audio=%llu,dropped_audio=%llu,publication=0\n",
      (unsigned long long)tick,(unsigned long long)upstream_sent[2],(unsigned long long)upstream_dropped[2]);
  }
  g_print("C545D_UPSTREAM_SOURCE,tick_ms=%llu,attached=%u,sent=%llu/%llu/%llu,dropped=%llu/%llu/%llu\n",
    (unsigned long long)tick,upstream_attached,
    (unsigned long long)upstream_sent[0],(unsigned long long)upstream_sent[1],(unsigned long long)upstream_sent[2],
    (unsigned long long)upstream_dropped[0],(unsigned long long)upstream_dropped[1],(unsigned long long)upstream_dropped[2]);
  fflush(stdout);g_mutex_unlock(&upstream_lock);return G_SOURCE_CONTINUE;
}
#endif
static GstClock *sync_clock;
static GMutex sync_lock;
static guint sync_seen;
/* Source clock oracle, captured before RTP encoding and independent of
 * receiver NTP reconstruction. Only finite numeric observations. */
#define TRUTH_ROWS 550u /* first 22s only; later samples are not retained */
static guint64 truth_origin;
static guint64 truth_time[3][TRUTH_ROWS];
static guint truth_n[3],truth_overflow;
static gboolean truth_poll(gpointer unused){
  (void)unused;
  const gchar *path=g_getenv("C545D_CI_TRUTH_FLUSH_PATH");
  if(!path||!g_file_test(path,G_FILE_TEST_IS_REGULAR))return G_SOURCE_CONTINUE;
  g_mutex_lock(&sync_lock);
  for(guint k=0;k<3;k++)for(guint i=0;i<truth_n[k];i++){
    guint64 t=truth_time[k][i];gboolean valid=GST_CLOCK_TIME_IS_VALID(t);
    g_print("C545D_TRUTH_SOURCE,track=%u,index=%u,valid=%u,offset_ns=%llu\n",k,i,(guint)valid,(unsigned long long)(valid?t:0));
  }
  g_print("C545D_TRUTH_SOURCE_DONE,left=%u,right=%u,audio=%u,overflow=%u\n",truth_n[0],truth_n[1],truth_n[2],truth_overflow);
  fflush(stdout);g_mutex_unlock(&sync_lock);return G_SOURCE_REMOVE;
}
static GstClockTime sync_epoch=GST_CLOCK_TIME_NONE;
static const guint offsets_ms[4]={2000,8000,14000,20000};
static gboolean continuous_audio;
static GstElement *continuous_pipeline;
static guint continuous_sequence;
/* Single producer publishes immutable numeric rows; the main context
 * writes them only after the paired fixture requests its final audit. */
static gboolean continuous_deferred;
static gint continuous_published;
static struct { guint64 pts,clock; } continuous_rows[C545D_AUDIO_ID_LIMIT];
/* Opt-in bridge census: no payload copies or logging in streaming callbacks.
 * RTP identities at payloader output and udpsrc output are not wire captures. */
#define BRIDGE_ROWS (C545D_AUDIO_ID_LIMIT*2u)
typedef struct { guint32 ssrc,rtp; guint16 seq; guint len,generation; guint64 pts,tick_ms; } BridgeRow;
static gboolean bridge_timing; /* conventional paired Windows fixture only */
typedef struct { BridgeRow row[BRIDGE_ROWS]; guint n,bad,overflow; } BridgeCensus;
static GMutex bridge_lock;
static BridgeCensus bridge[3];
static guint bridge_attached[3],bridge_attach_failed,bridge_jitter_attach_failed;
static void bridge_packet(GstBuffer *b,guint stage,guint generation){
  GstRTPBuffer rtp=GST_RTP_BUFFER_INIT;
  BridgeRow row={0};
#ifdef G_OS_WIN32
  if(bridge_timing)row.tick_ms=GetTickCount64();
#endif
  gboolean ok=b&&gst_rtp_buffer_map(b,GST_MAP_READ,&rtp);
  if(ok){
    row.ssrc=gst_rtp_buffer_get_ssrc(&rtp);
    row.rtp=gst_rtp_buffer_get_timestamp(&rtp);
    row.seq=gst_rtp_buffer_get_seq(&rtp);
    row.len=gst_rtp_buffer_get_payload_len(&rtp);
    row.pts=GST_BUFFER_PTS(b);row.generation=generation;
    ok=gst_rtp_buffer_get_payload_type(&rtp)==96&&row.len==C545D_AUDIO_ID_BYTES;
    gst_rtp_buffer_unmap(&rtp);
  }
  g_mutex_lock(&bridge_lock);
  BridgeCensus *c=&bridge[stage];
  if(!ok)c->bad++;
  else if(c->n<BRIDGE_ROWS)c->row[c->n++]=row;
  else c->overflow++;
  g_mutex_unlock(&bridge_lock);
}
static GstPadProbeReturn bridge_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;guint code=GPOINTER_TO_UINT(data),stage=code%3,generation=code/3;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    bridge_packet(GST_PAD_PROBE_INFO_BUFFER(info),stage,generation);
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *list=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    for(guint i=0;i<gst_buffer_list_length(list);i++)bridge_packet(gst_buffer_list_get(list,i),stage,generation);
  }
  return GST_PAD_PROBE_OK;
}
static void bridge_attach(GstElement *bin,const gchar *name,guint stage){
  GstElement *e=gst_bin_get_by_name_recurse_up(GST_BIN(bin),name);
  GstPad *pad=e?gst_element_get_static_pad(e,"src"):NULL;
  if(e)gst_object_unref(e);
  /* Media configuration occurs before the corresponding source starts.
   * Serialize attachment ordinal assignment across media constructors. */
  g_mutex_lock(&bridge_lock);
  guint generation=bridge_attached[stage]+1;
  gulong token=pad?gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
    bridge_probe,GUINT_TO_POINTER(generation*3+stage),NULL):0;
  if(token)bridge_attached[stage]++;
  else if(stage==2)bridge_jitter_attach_failed++;
  else bridge_attach_failed++;
  g_mutex_unlock(&bridge_lock);
  if(pad)gst_object_unref(pad);
}
static void bridge_dump(void){
  BridgeCensus snapshot[3];guint attached[3],failed,jitter_failed;
  g_mutex_lock(&bridge_lock);
  memcpy(snapshot,bridge,sizeof snapshot);
  memcpy(attached,bridge_attached,sizeof attached);failed=bridge_attach_failed;
  jitter_failed=bridge_jitter_attach_failed;
  g_mutex_unlock(&bridge_lock);
  BridgeCensus *tx=&snapshot[0],*rx=&snapshot[1];
  gboolean valid=attached[0]==1&&attached[1]>0&&!failed&&tx->n==C545D_AUDIO_ID_LIMIT&&
    !tx->bad&&!rx->bad&&!tx->overflow&&!rx->overflow;
  guint matched[C545D_AUDIO_ID_LIMIT]={0},unknown=0;
  if(valid)for(guint i=0;i<tx->n;i++){
    BridgeRow *b=&tx->row[i],*first=&tx->row[0];
    /* Fail closed unless the source-block-to-packet join is one-to-one. */
    if(b->pts!=continuous_rows[i].pts||b->ssrc!=first->ssrc||
       (guint32)(b->rtp-first->rtp)!=i*320u||
       (guint16)(b->seq-first->seq)!=(guint16)i){valid=FALSE;break;}
  }
  if(valid)for(guint j=0;j<rx->n;j++){
    BridgeRow *b=&rx->row[j],*first=&tx->row[0];
    guint i=(guint16)(b->seq-first->seq);
    if(i>=tx->n||b->ssrc!=tx->row[i].ssrc||b->rtp!=tx->row[i].rtp)unknown++;
    else matched[i]++;
  }
  if(unknown)valid=FALSE;
  g_print("C545D_CONTINUOUS_BRIDGE_SUMMARY,valid=%u,tx=%u,rx=%u,tx_attached=%u,rx_attached=%u,attach_failed=%u,bad=%u/%u,overflow=%u/%u,unknown=%u,publication=0\n",
    (guint)valid,tx->n,rx->n,attached[0],attached[1],failed,tx->bad,rx->bad,tx->overflow,rx->overflow,unknown);
  if(valid)for(guint i=0;i<C545D_AUDIO_ID_LIMIT;i++)
    g_print("C545D_CONTINUOUS_BRIDGE_ROW,id=%u,tx=1,rx=%u,publication=0\n",i,matched[i]);
  /* Common Windows uptime clock; TX is payloader observation, RX is
   * udpsrc delivery, neither is a wire capture. Dump only after census. */
  if(bridge_timing&&valid&&attached[1]==2){
    for(guint i=0;i<tx->n;i++)
      g_print("C545D_SOURCE_TIMING,stage=0,id=%u,generation=%u,tick_ms=%llu,publication=0\n",
        i,tx->row[i].generation,(unsigned long long)tx->row[i].tick_ms);
    for(guint j=0;j<rx->n;j++){
      BridgeRow *b=&rx->row[j];guint i=(guint16)(b->seq-tx->row[0].seq);
      g_print("C545D_SOURCE_TIMING,stage=1,id=%u,generation=%u,tick_ms=%llu,publication=0\n",
        i,b->generation,(unsigned long long)b->tick_ms);
    }
  }
  if(g_strcmp0(g_getenv("C545D_CI_PERSISTENT_UDP"),"1"))return;
  /* Separate diagnostic validity: do not alter the existing bridge gate.
   * Match exact RTP identity and media attachment ordinal. */
  guint counts[2][2][C545D_AUDIO_ID_LIMIT]={0},unmatched=0;
  gboolean jitter_valid=valid&&attached[1]==2&&attached[2]==2&&
    !jitter_failed&&!snapshot[2].bad&&!snapshot[2].overflow;
  if(jitter_valid)for(guint stage=1;stage<=2;stage++){
    BridgeCensus *c=&snapshot[stage];
    for(guint j=0;j<c->n;j++){
      BridgeRow *b=&c->row[j];
      guint i=(guint16)(b->seq-tx->row[0].seq);
      if(i>=tx->n||b->ssrc!=tx->row[i].ssrc||b->rtp!=tx->row[i].rtp||
         b->generation<1||b->generation>2){unmatched++;continue;}
      counts[stage-1][b->generation-1][i]++;
    }
  }
  if(jitter_valid)for(guint g=0;g<2;g++)for(guint i=0;i<C545D_AUDIO_ID_LIMIT;i++)
    if(counts[1][g][i]>counts[0][g][i])unmatched++;
  jitter_valid=jitter_valid&&!unmatched;
  g_print("C545D_CONTINUOUS_JITTER_SUMMARY,valid=%u,attached=%u,attach_failed=%u,rows=%u,bad=%u,overflow=%u,unmatched=%u,publication=0\n",
    (guint)jitter_valid,attached[2],jitter_failed,snapshot[2].n,snapshot[2].bad,snapshot[2].overflow,unmatched);
  if(jitter_valid)for(guint i=0;i<C545D_AUDIO_ID_LIMIT;i++)
    g_print("C545D_CONTINUOUS_JITTER_ROW,id=%u,old_rx=%u,new_rx=%u,old_out=%u,new_out=%u,publication=0\n",
      i,counts[0][0][i],counts[0][1][i],counts[1][0][i],counts[1][1][i]);
}
static gboolean continuous_dump_poll(gpointer unused){
  (void)unused;
  const gchar *path=g_getenv("C545D_CI_CONTINUOUS_DUMP");
  if(!path||!g_file_test(path,G_FILE_TEST_IS_REGULAR)||
     g_atomic_int_get(&continuous_published)!=C545D_AUDIO_ID_LIMIT)
    return G_SOURCE_CONTINUE;
  for(guint id=0;id<C545D_AUDIO_ID_LIMIT;id++)
    g_print("C545D_CONTINUOUS_SOURCE_BLOCK,id=%u,pts_ns=%llu,clock_ns=%llu\n",id,
      (unsigned long long)continuous_rows[id].pts,(unsigned long long)continuous_rows[id].clock);
  bridge_dump();
  if(fflush(stdout)!=0||ferror(stdout))return G_SOURCE_REMOVE;
  g_print("C545D_CONTINUOUS_DUMP_DONE,rows=%u,publication=0\n",C545D_AUDIO_ID_LIMIT);
  fflush(stdout);
  return G_SOURCE_REMOVE;
}
typedef struct { guint track, emitted, sequence; gboolean failed, audio_ids; } SyncTrack;
/* Actual generated blocks are identified BEFORE RTSP session construction.
 * The finite unique-ID budget is deliberately not wrapped or extrapolated. */
static GstPadProbeReturn continuous_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;(void)data;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  guint id=continuous_sequence;
  if(!b||id>=C545D_AUDIO_ID_LIMIT||!GST_BUFFER_PTS_IS_VALID(b)||
     GST_BUFFER_DURATION(b)!=40*GST_MSECOND){
    g_print("C545D_CONTINUOUS_SOURCE_ERROR,reason=buffer\n");fflush(stdout);return GST_PAD_PROBE_DROP;
  }
  b=gst_buffer_make_writable(b);
  if(!b)return GST_PAD_PROBE_DROP;
  GST_PAD_PROBE_INFO_DATA(info)=b;
  GstMapInfo map;
  if(!gst_buffer_map(b,&map,GST_MAP_WRITE))return GST_PAD_PROBE_DROP;
  gboolean ok=c545d_audio_id_fill(map.data,map.size,id)!=0;
  gst_buffer_unmap(b,&map);
  if(!ok){g_print("C545D_CONTINUOUS_SOURCE_ERROR,reason=marker\n");fflush(stdout);return GST_PAD_PROBE_DROP;}
  guint64 observed=gst_clock_get_time(sync_clock);
  continuous_sequence++;
  if(continuous_deferred){
    continuous_rows[id].pts=GST_BUFFER_PTS(b);
    continuous_rows[id].clock=observed;
    g_atomic_int_set(&continuous_published,(gint)continuous_sequence);
  }else{
    g_print("C545D_CONTINUOUS_SOURCE_BLOCK,id=%u,pts_ns=%llu,clock_ns=%llu\n",id,
      (unsigned long long)GST_BUFFER_PTS(b),(unsigned long long)observed);
    fflush(stdout);
  }
  return GST_PAD_PROBE_OK;
}
static gboolean continuous_start(void){
  if(continuous_pipeline)return TRUE;
  continuous_deferred=g_getenv("C545D_CI_CONTINUOUS_DUMP")!=NULL;
#ifdef G_OS_WIN32
  bridge_timing=continuous_deferred&&
    (g_getenv("C545D_CI_AUDIO_GAP_ARM")||
     !g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_REJECT"),"1"))&&
    g_strcmp0(g_getenv("C545D_CI_PERSISTENT_UDP"),"1");
#endif
  GError *error=NULL;
  GstElement *p=gst_parse_launch("audiotestsrc is-live=true num-buffers=256 samplesperbuffer=320 "
    "! audio/x-raw,format=S16LE,rate=8000,channels=1 ! identity name=reference "
    "! audioconvert ! audio/x-raw,format=S16BE,rate=8000,channels=1 "
    "! rtpL16pay name=continuous_tx pt=96 min-ptime=40000000 max-ptime=40000000 "
    "! udpsink host=127.0.0.1 port=15554 sync=true async=false",&error);
  if(error||!p){if(error)g_error_free(error);if(p)gst_object_unref(p);return FALSE;}
  GstElement *e=gst_bin_get_by_name(GST_BIN(p),"reference");
  GstPad *pad=e?gst_element_get_static_pad(e,"src"):NULL;
  if(e)gst_object_unref(e);
  gboolean ok=pad&&gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,continuous_probe,NULL,NULL)!=0;
  if(pad)gst_object_unref(pad);
  if(ok&&continuous_deferred)bridge_attach(p,"continuous_tx",0);
  if(ok){gst_pipeline_use_clock(GST_PIPELINE(p),sync_clock);ok=gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;}
  if(!ok){gst_element_set_state(p,GST_STATE_NULL);gst_object_unref(p);return FALSE;}
  continuous_pipeline=p;
  if(continuous_deferred)g_timeout_add(100,continuous_dump_poll,NULL);
  g_print("C545D_CONTINUOUS_SOURCE_STARTED,limit=256,block_ns=40000000,publication=0\n");fflush(stdout);
  return TRUE;
}
static void sync_fail(SyncTrack *s){
  if(!s->failed){
    s->failed=TRUE;
    g_print("C545D_SYNC_SOURCE_ERROR,track=%u\n",s->track);
    fflush(stdout);
  }
}
static GstPadProbeReturn sync_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  SyncTrack *s=data;
  GstBuffer *buf=GST_PAD_PROBE_INFO_BUFFER(info);
  GstElement *owner=gst_pad_get_parent_element(pad);
  GstEvent *ev=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
  GstClockTime stamp=GST_CLOCK_TIME_NONE,base=GST_CLOCK_TIME_NONE;
  if(owner&&ev&&buf&&GST_BUFFER_PTS_IS_VALID(buf)){
    const GstSegment *seg=NULL;
    gst_event_parse_segment(ev,&seg);
    if(seg&&seg->format==GST_FORMAT_TIME)
      stamp=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
    base=gst_element_get_base_time(owner);
  }
  if(ev)gst_event_unref(ev);
  if(owner)gst_object_unref(owner);
  GstClockTime now=gst_clock_get_time(sync_clock);
  GstClockTime absolute=GST_CLOCK_TIME_NONE,epoch;
  guint ordinal=G_MAXUINT;
  if(GST_CLOCK_TIME_IS_VALID(stamp)&&GST_CLOCK_TIME_IS_VALID(base)&&base>0&&
     stamp<GST_CLOCK_TIME_NONE-base){
    GstClockTime candidate=base+stamp;
    if(candidate<=now+GST_SECOND&&now<=candidate+GST_SECOND)absolute=candidate;
  }
  g_mutex_lock(&sync_lock);
  if(GST_CLOCK_TIME_IS_VALID(absolute)){
    sync_seen|=1u<<s->track;
    if(sync_seen==7&&!GST_CLOCK_TIME_IS_VALID(sync_epoch)){
      sync_epoch=now;
      g_print("C545D_SYNC_SOURCE_EPOCH,tracks=3\n");fflush(stdout);
    }
  }
  epoch=sync_epoch;
  if(s->track<3&&truth_n[s->track]<TRUTH_ROWS){
    ordinal=truth_n[s->track]++;
    truth_time[s->track][ordinal]=GST_CLOCK_TIME_IS_VALID(absolute)&&absolute>=truth_origin?absolute-truth_origin:GST_CLOCK_TIME_NONE;
  } /* deliberately stop the finite census at capacity */
  g_mutex_unlock(&sync_lock);
  /* During preroll or clock negotiation emit only black/silence. */
  guint marker=4;
  if(GST_CLOCK_TIME_IS_VALID(epoch)&&GST_CLOCK_TIME_IS_VALID(absolute)&&absolute>=epoch){
    GstClockTime rel=absolute-epoch;
    for(guint i=0;i<4;i++){
      GstClockTime start=offsets_ms[i]*GST_MSECOND;
      if(rel>=start&&rel<start+240*GST_MSECOND){marker=i;break;}
    }
  }
  if(!buf){sync_fail(s);return GST_PAD_PROBE_DROP;}
  buf=gst_buffer_make_writable(buf);
  if(!buf){sync_fail(s);return GST_PAD_PROBE_DROP;}
  GST_PAD_PROBE_INFO_DATA(info)=buf;
  if(s->track<2){
    GstCaps *caps=gst_pad_get_current_caps(pad);
    GstVideoInfo vi;GstVideoFrame vf;
    gboolean ok=caps&&gst_video_info_from_caps(&vi,caps)&&
      GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&
      gst_video_frame_map(&vf,&vi,buf,GST_MAP_WRITE);
    if(caps)gst_caps_unref(caps);
    if(!ok){sync_fail(s);return GST_PAD_PROBE_DROP;}
    for(guint p=0;p<3;p++){
      guint8 *dst=GST_VIDEO_FRAME_PLANE_DATA(&vf,p);
      gint stride=GST_VIDEO_FRAME_PLANE_STRIDE(&vf,p);
      guint h=GST_VIDEO_FRAME_COMP_HEIGHT(&vf,p),w=GST_VIDEO_FRAME_COMP_WIDTH(&vf,p);
      for(guint y=0;y<h;y++)memset(dst+y*stride,p?128:(marker<4?235:16),w);
    }
    /* Synthetic-only top-band barcode: two sentinels, 10-bit identity.
     * Main bright-marker classifier samples the central image, not this band. */
    guint seq=s->sequence++;
    guint id=s->track*512+(seq%512); /* startup barcode unchanged, wraps only after startup */
    guint w=GST_VIDEO_FRAME_COMP_WIDTH(&vf,0),height=GST_VIDEO_FRAME_COMP_HEIGHT(&vf,0);
    guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
    for(guint b=0;b<12;b++){
      guint value=b==0?1:b==11?0:(id>>(b-1))&1;
      guint x=(b+2)*w/16;
      for(guint yy=height/16;yy<height/8;yy++)
        memset(y+yy*stride+x-w/64,value?235:16,w/32);
    }
    if(seq<330&&GST_CLOCK_TIME_IS_VALID(epoch)&&GST_CLOCK_TIME_IS_VALID(absolute)&&absolute>=epoch)
      g_print("C545D_FRAME_SOURCE,track=%u,id=%u,marker=%u,offset_ns=%llu,pts_ns=%llu\n",
        s->track,id,marker,(unsigned long long)(absolute-epoch),(unsigned long long)GST_BUFFER_PTS(buf));
    if(seq<330&&GST_CLOCK_TIME_IS_VALID(epoch)&&GST_CLOCK_TIME_IS_VALID(absolute)&&absolute>=epoch)
      g_print("C545D_RTP_SOURCE_RAW,track=%u,id=%u,running=%llu\n",s->track,id,(unsigned long long)stamp);
    gst_video_frame_unmap(&vf);
  }else if(s->audio_ids && s->sequence<C545D_AUDIO_ID_LIMIT){
    /* Dedicated short synthetic identity trial, never the legacy marker arm. */
    GstCaps *caps=gst_pad_get_current_caps(pad);
    const GstStructure *st=caps&&gst_caps_get_size(caps)==1?gst_caps_get_structure(caps,0):NULL;
    gint rate=0,ch=0;
    gboolean good=st&&gst_structure_has_name(st,"audio/x-raw")&&
      !g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")&&
      gst_structure_get_int(st,"rate",&rate)&&rate==8000&&
      gst_structure_get_int(st,"channels",&ch)&&ch==1;
    if(caps)gst_caps_unref(caps);
    GstMapInfo map;
    if(!good||!gst_buffer_map(buf,&map,GST_MAP_WRITE)){sync_fail(s);return GST_PAD_PROBE_DROP;}
    guint id=s->sequence++;
    /* Preserve a provable relation between the independent producer and
     * existing generation-local marker audits; do not change product PCM. */
    gint reference_id=continuous_audio?c545d_audio_id_read(map.data,map.size):-1;
    good=(!continuous_audio||reference_id>=0)&&c545d_audio_id_fill(map.data,map.size,id)!=0;
    gst_buffer_unmap(buf,&map);
    if(!good){sync_fail(s);return GST_PAD_PROBE_DROP;}
    gboolean valid=GST_CLOCK_TIME_IS_VALID(absolute)&&absolute>=truth_origin;
    g_print("C545D_AUDIO_ID_SOURCE,id=%u,pts_ns=%llu,truth_valid=%u,offset_ns=%llu\n",
      id,(unsigned long long)GST_BUFFER_PTS(buf),(guint)valid,
      (unsigned long long)(valid?absolute-truth_origin:0));
    if(continuous_audio){
      if(!valid){
        /* Diagnostic only: do not repair a missing or implausible clock
         * observation. Log exactly which existing source check failed. */
        gboolean pair=GST_CLOCK_TIME_IS_VALID(stamp)&&GST_CLOCK_TIME_IS_VALID(base)&&base>0&&stamp<GST_CLOCK_TIME_NONE-base;
        guint64 candidate=pair?base+stamp:0;
        g_print("C545D_CONTINUOUS_CLOCK_INVALID,id=%u,stamp_valid=%u,base_valid=%u,base_positive=%u,pair=%u,within_one_second=%u,origin_ok=%u,stamp=%llu,base=%llu,now=%llu,origin=%llu,publication=0\n",
          id,(guint)GST_CLOCK_TIME_IS_VALID(stamp),(guint)GST_CLOCK_TIME_IS_VALID(base),(guint)(base>0),(guint)pair,
          (guint)(pair&&candidate<=now+GST_SECOND&&now<=candidate+GST_SECOND),
          (guint)(pair&&candidate>=truth_origin),(unsigned long long)stamp,(unsigned long long)base,
          (unsigned long long)now,(unsigned long long)truth_origin);
      }
      GST_BUFFER_DURATION(buf)=40*GST_MSECOND;
      g_print("C545D_CONTINUOUS_SOURCE_MAP,local_id=%u,reference_id=%d\n",id,reference_id);
    }
    fflush(stdout);
  }else{
    if(s->audio_ids&&s->sequence==C545D_AUDIO_ID_LIMIT){
      s->sequence++;
      g_print("C545D_AUDIO_ID_SOURCE_CAPACITY,rows=%u\n",C545D_AUDIO_ID_LIMIT);fflush(stdout);
    }
    if(marker==4)gst_buffer_memset(buf,0,0,gst_buffer_get_size(buf));
  }
  if(marker<4&&!(s->emitted&(1u<<marker))){
    s->emitted|=1u<<marker;
    if(ordinal!=G_MAXUINT&&GST_CLOCK_TIME_IS_VALID(absolute)&&absolute>=truth_origin)
      g_print("C545D_TRUTH_CONTENT_MARKER,track=%u,index=%u,ordinal=%u,offset_ns=%llu\n",
        s->track,marker,ordinal,(unsigned long long)(absolute-truth_origin));
    g_print("C545D_SYNC_SOURCE_MARKER,track=%u,index=%u,offset_ns=%llu\n",
      s->track,marker,(unsigned long long)(absolute-epoch));
    fflush(stdout);
  }
  return GST_PAD_PROBE_OK;
}
static gboolean sync_attach(GstElement *bin,const gchar *name,guint track){
  GstElement *id=gst_bin_get_by_name_recurse_up(GST_BIN(bin),name);
  GstPad *pad=id?gst_element_get_static_pad(id,"src"):NULL;
  if(id)gst_object_unref(id);
  if(!pad)return FALSE;
  SyncTrack *state=g_new0(SyncTrack,1);state->track=track;
  state->audio_ids=track==2&&!g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1");
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,sync_probe,state,g_free);
  gst_object_unref(pad);
  return token!=0;
}
static void pay_packet(GstPad *pad,GstBuffer *buf,guint track){
  GstRTPBuffer rtp=GST_RTP_BUFFER_INIT;
  if(!gst_rtp_buffer_map(buf,GST_MAP_READ,&rtp))return;
  if(gst_rtp_buffer_get_marker(&rtp)){
    GstEvent *e=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
    const GstSegment *seg=NULL;GstClockTime t=GST_CLOCK_TIME_NONE;
    if(e)gst_event_parse_segment(e,&seg);
    if(seg&&seg->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(buf))
      t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
    g_print("C545D_RTP_SOURCE_PAY,track=%u,ssrc=%u,seq=%u,rtp=%u,running=%llu,pts=%llu\n",
      track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_seq(&rtp),gst_rtp_buffer_get_timestamp(&rtp),
      (unsigned long long)t,(unsigned long long)GST_BUFFER_PTS(buf));
    if(e)gst_event_unref(e);
  }
  gst_rtp_buffer_unmap(&rtp);
}
static GstPadProbeReturn pay_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  guint track=GPOINTER_TO_UINT(data);
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    pay_packet(pad,GST_PAD_PROBE_INFO_BUFFER(info),track);
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    for(guint i=0;i<gst_buffer_list_length(l);i++)pay_packet(pad,gst_buffer_list_get(l,i),track);
  }
  return GST_PAD_PROBE_OK;
}
static gboolean attach_pay(GstElement *bin,guint track){
  GstElement *p=gst_bin_get_by_name_recurse_up(GST_BIN(bin),"pay0");
  GstPad *pad=p?gst_element_get_static_pad(p,"src"):NULL;
  if(p)gst_object_unref(p);
  if(!pad)return FALSE;
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,pay_probe,GUINT_TO_POINTER(track),NULL);
  gst_object_unref(pad);return token!=0;
}
/* Opt-in hosted sender SR step, not ordinary source or recorder policy. */
static GMutex source_step_lock;
static guint source_step_packets,source_step_reports,source_step_prepared;
static gint source_step_arm_id=-1;
static gint late_sr_armed;
static gboolean source_step_enabled(void){
  return (!g_strcmp0(g_getenv("C545D_CI_SOURCE_SR_STEP"),"1")||
    g_getenv("C545D_CI_LATE_SR_REQUEST"))&&
    !g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")&&
    !g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted");
}
static void source_step_packet(GstBuffer *b){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;guint8 pcm[640];gint id=-1;
  g_mutex_lock(&source_step_lock);
  if(source_step_packets>=C545D_AUDIO_ID_LIMIT)goto done;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r))goto fail;
  if(gst_rtp_buffer_get_payload_type(&r)==8&&gst_rtp_buffer_get_payload_len(&r)==320){
    const guint8 *data=gst_rtp_buffer_get_payload(&r);
    for(guint j=0;j<320;j++){
      guint u=data[j]^0x55u,seg=(u>>4)&7u;gint value=(gint)((u&15u)<<4);
      if(!seg)value+=8;else{value+=0x108;if(seg>1)value<<=seg-1;}
      GST_WRITE_UINT16_LE(pcm+2*j,(guint16)(gint16)((u&0x80u)?value:-value));
    }
    id=c545d_audio_id_read(pcm,sizeof pcm);
  }
  if(id>=0&&(guint)id==source_step_packets){
    g_print("C545D_SOURCE_AUDIO_SR_RTP,id=%u,ssrc=%u,tick=%u,seq=%u\n",
      (guint)id,gst_rtp_buffer_get_ssrc(&r),gst_rtp_buffer_get_timestamp(&r),(guint)gst_rtp_buffer_get_seq(&r));
    source_step_packets++;gst_rtp_buffer_unmap(&r);goto done;
  }
  gst_rtp_buffer_unmap(&r);
fail:g_print("C545D_SOURCE_AUDIO_SR_ERROR,packet=%u\n",source_step_packets);
done:fflush(stdout);g_mutex_unlock(&source_step_lock);
}
static GstPadProbeReturn source_step_pay(GstPad *pad,GstPadProbeInfo *info,gpointer unused){
  (void)pad;(void)unused;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)source_step_packet(GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)source_step_packet(gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean source_step_report(GObject *session,GstBuffer *b,gboolean early,gpointer unused){
  (void)session;(void)early;(void)unused;
  GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  g_mutex_lock(&source_step_lock);
  if(!b||!gst_rtcp_buffer_validate(b)||!gst_rtcp_buffer_map(b,GST_MAP_READWRITE,&r)){
    g_print("C545D_SOURCE_AUDIO_SR_ERROR,map=0\n");goto done;
  }
  if(gst_rtcp_buffer_get_first_packet(&r,&p))do{
    if(gst_rtcp_packet_get_type(&p)!=GST_RTCP_TYPE_SR)continue;
    guint32 ss,tick,pc,oc;guint64 ntp;
    gst_rtcp_packet_sr_get_sender_info(&p,&ss,&ntp,&tick,&pc,&oc);
    guint index=source_step_reports++;
    gboolean forward=!g_strcmp0(g_getenv("C545D_CI_SOURCE_SR_FORWARD"),"1");
    gboolean unarmed=forward&&!g_strcmp0(g_getenv("C545D_CI_SR_FORWARD_UNARMED"),"1");
    /* Forward fixture only: latch a one-shot receiver readiness request.
     * This is not domain proof, and never changes recorder admission. */
    if(forward&&!unarmed&&index&&source_step_packets>=90&&source_step_arm_id<0){
      const gchar *path=g_getenv("C545D_CI_SR_FORWARD_ARM_FILE");
      if(!path||!*path){g_print("C545D_SOURCE_AUDIO_SR_ERROR,arm_path=0\n");continue;}
      if(g_file_test(path,G_FILE_TEST_EXISTS)){
        gchar *value=NULL;gsize n=0;guint64 id=0;
        gboolean valid=g_file_get_contents(path,&value,&n,NULL)&&n>0&&n<=3&&strlen(value)==n&&
          g_ascii_string_to_unsigned(value,10,89,C545D_AUDIO_ID_LIMIT-2,&id,NULL)&&id<source_step_packets;
        g_free(value);
        if(!valid){g_print("C545D_SOURCE_AUDIO_SR_ERROR,arm_read=0\n");continue;}
        source_step_arm_id=(gint)id;
        g_print("C545D_SOURCE_AUDIO_SR_ARM,id=%d,index=%u,packets=%u\n",source_step_arm_id,index,source_step_packets);
      }
    }
    gboolean late=g_getenv("C545D_CI_LATE_SR_REQUEST")!=NULL;
    gboolean compatible=late&&!g_strcmp0(g_getenv("C545D_CI_PARTIAL_WIRE_COMPATIBLE"),"1");
    /* The separate second request alone enables a rolling wire fault.
     * The initial compatible request must never change the first SR. */
    gboolean rolling_fault=compatible&&g_getenv("C545D_CI_ROLLING_SR_REQUEST")&&
      g_atomic_int_get(&late_sr_armed)==2;
    guint64 shift=(!compatible||rolling_fault)&&index&&source_step_packets>=90&&
      (late?g_atomic_int_get(&late_sr_armed)!=0:(!forward||unarmed||source_step_arm_id>=0))?
      gst_util_uint64_scale(G_GUINT64_CONSTANT(12111000),G_GUINT64_CONSTANT(1)<<32,GST_SECOND):0;
    if(index>=32||ntp<=shift||(forward&&shift>G_MAXUINT64-ntp)){g_print("C545D_SOURCE_AUDIO_SR_ERROR,report=%u\n",index);continue;}
    guint64 wire=forward?ntp+shift:ntp-shift;
    if(shift)gst_rtcp_packet_sr_set_sender_info(&p,ss,wire,tick,pc,oc);
    guint32 a,t,x,y;guint64 n;
    gst_rtcp_packet_sr_get_sender_info(&p,&a,&n,&t,&x,&y);
    if(a!=ss||t!=tick||x!=pc||y!=oc||n!=wire){g_print("C545D_SOURCE_AUDIO_SR_ERROR,readback=0\n");continue;}
    g_print("C545D_SOURCE_AUDIO_SR_REPORT,index=%u,packets=%u,ssrc=%u,tick=%u,original=%llu,wire=%llu\n",
      index,source_step_packets,ss,tick,(unsigned long long)ntp,(unsigned long long)n);
  }while(gst_rtcp_packet_move_to_next(&p));
  gst_rtcp_buffer_unmap(&r);
done:fflush(stdout);g_mutex_unlock(&source_step_lock);return FALSE;
}
/* CI-only one-shot request on the actual sender RTP session. Scheduling
 * success is not wire proof. The fixture timer owns a bounded session ref. */
typedef struct {GObject *session;gint64 until;gboolean second;} LateSrRequest;
static void late_sr_request_free(gpointer data){
  LateSrRequest *r=data;g_object_unref(r->session);g_free(r);
}
static gboolean late_sr_request_poll(gpointer data){
  LateSrRequest *r=data;const gchar *path=g_getenv(r->second?"C545D_CI_ROLLING_SR_REQUEST":"C545D_CI_LATE_SR_REQUEST");
  if(!path||g_get_monotonic_time()>=r->until)return G_SOURCE_REMOVE;
  if(!g_file_test(path,G_FILE_TEST_EXISTS))return G_SOURCE_CONTINUE;
  gchar *value=NULL;gsize n=0;
  gboolean valid=g_file_get_contents(path,&value,&n,NULL)&&n==1&&value[0]=='1';
  g_free(value);
  const gchar *label=r->second?"C545D_SOURCE_ROLLING_SR_REQUEST":"C545D_SOURCE_LATE_SR_REQUEST";
  if(!valid||!g_signal_lookup("send-rtcp-full",G_OBJECT_TYPE(r->session))||
     (r->second&&(g_strcmp0(g_getenv("C545D_CI_PARTIAL_WIRE_COMPATIBLE"),"1")||
       g_atomic_int_get(&late_sr_armed)!=1))){
    g_print("%s,valid=0,scheduled=0,publication=0\n",label);fflush(stdout);
    return G_SOURCE_REMOVE;
  }
  if(r->second){
    /* Serialize the exact first altered report index with the sender's
     * existing SR lock. Never hold it while requesting an RTCP send. */
    g_mutex_lock(&source_step_lock);
    g_print("C545D_SOURCE_ROLLING_SR_ARM,index=%u,packets=%u,publication=0\n",source_step_reports,source_step_packets);
    g_atomic_int_set(&late_sr_armed,2);
    fflush(stdout);g_mutex_unlock(&source_step_lock);
  }else g_atomic_int_set(&late_sr_armed,1);
  gboolean scheduled=FALSE;
  /* Distinct natural-cadence fixture: second request arms the next
   * ordinarily scheduled sender report, not a request for early RTCP. */
  gboolean natural=r->second&&!g_strcmp0(g_getenv("C545D_CI_ROLLING_SR_NATURAL"),"1");
  if(!natural)g_signal_emit_by_name(r->session,"send-rtcp-full",(guint64)(20*GST_MSECOND),&scheduled);
  if(natural)g_print("C545D_SOURCE_ROLLING_SR_NATURAL,early_request=0,publication=0\n");
  g_print("%s,valid=1,scheduled=%u,publication=0\n",label,(guint)scheduled);fflush(stdout);
  return G_SOURCE_REMOVE;
}
static void source_step_prepared_cb(GstRTSPMedia *media,gpointer unused){
  (void)unused;
  GstRTSPStream *stream=gst_rtsp_media_get_stream(media,1);
  GObject *session=stream?gst_rtsp_stream_get_rtpsession(stream):NULL;
  guint64 actual=0;
  gboolean ok=session&&g_object_class_find_property(G_OBJECT_GET_CLASS(session),"rtcp-min-interval")&&
    g_signal_lookup("on-sending-rtcp",G_OBJECT_TYPE(session));
  if(ok){
    g_object_set(session,"rtcp-min-interval",(guint64)GST_SECOND,NULL);
    g_object_get(session,"rtcp-min-interval",&actual,NULL);
    ok=actual==GST_SECOND&&g_signal_connect(session,"on-sending-rtcp",G_CALLBACK(source_step_report),NULL)!=0;
  }
  g_mutex_lock(&source_step_lock);
  if(++source_step_prepared!=1||!ok)g_print("C545D_SOURCE_AUDIO_SR_ERROR,prepared=0\n");
  g_print("C545D_SOURCE_AUDIO_SR_ATTACH,session=1,attached=%u,interval_ns=%llu\n",(guint)ok,(unsigned long long)actual);
  fflush(stdout);g_mutex_unlock(&source_step_lock);
  if(ok&&g_getenv("C545D_CI_LATE_SR_REQUEST")){
    LateSrRequest *request=g_new0(LateSrRequest,1);
    request->session=g_object_ref(session);request->until=g_get_monotonic_time()+15000000;
    g_timeout_add_full(G_PRIORITY_DEFAULT,5,late_sr_request_poll,request,late_sr_request_free);
    if(g_getenv("C545D_CI_ROLLING_SR_REQUEST")){
      LateSrRequest *second=g_new0(LateSrRequest,1);
      second->session=g_object_ref(session);second->until=g_get_monotonic_time()+15000000;second->second=TRUE;
      g_timeout_add_full(G_PRIORITY_DEFAULT,5,late_sr_request_poll,second,late_sr_request_free);
    }
  }
  if(session)g_object_unref(session);
}
static gboolean source_step_attach(GstRTSPMedia *media,GstElement *bin){
  GstElement *pay=gst_bin_get_by_name_recurse_up(GST_BIN(bin),"pay1");
  GstPad *pad=pay?gst_element_get_static_pad(pay,"src"):NULL;
  gboolean ok=pad&&gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,source_step_pay,NULL,NULL);
  if(ok)ok=g_signal_connect(media,"prepared",G_CALLBACK(source_step_prepared_cb),NULL)!=0;
  if(pad)gst_object_unref(pad);if(pay)gst_object_unref(pay);
  return ok;
}
static void sync_media(GstRTSPMedia *media,gboolean wide){
  GstElement *bin=gst_rtsp_media_get_element(media);
  gboolean ok=bin&&sync_attach(bin,"syncv",wide?0:1);
  if(ok&&wide)ok=sync_attach(bin,"synca",2);
  if(ok&&wide&&source_step_enabled())ok=source_step_attach(media,bin);
  if(ok&&wide&&continuous_deferred){
    bridge_attach(bin,"continuous_rx",1);
    if(!g_strcmp0(g_getenv("C545D_CI_PERSISTENT_UDP"),"1"))
      bridge_attach(bin,"continuous_jitter",2);
  }
#ifdef G_OS_WIN32
  if(ok)ok=upstream_attach(bin,"pay0",wide?0:1);
  if(ok&&wide)ok=upstream_attach(bin,"pay1",2);
  if(ok&&upstream_restore&&g_atomic_int_get(&upstream_active)==0)
    g_signal_connect(media,"unprepared",G_CALLBACK(upstream_old_unprepared),GUINT_TO_POINTER(wide?5u:2u));
#endif
  /* No per-packet log during the long fixture. Receiver startup probes remain. */
  if(bin)gst_object_unref(bin);
  if(!ok){g_print("C545D_SYNC_SOURCE_ATTACH_FAIL\n");fflush(stdout);}
}
