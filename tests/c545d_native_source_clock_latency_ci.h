/* Opt-in hosted CI source timing fixture. Three tracks share a GstClock
 * epoch, not their independently negotiated RTSP running-time zero. */
#include <gst/video/video.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <windows.h>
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
typedef struct { guint track, emitted, sequence; gboolean failed; } SyncTrack;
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
  }else if(marker==4){
    gst_buffer_memset(buf,0,0,gst_buffer_get_size(buf));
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
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,sync_probe,state,g_free);
  gst_object_unref(pad);
  return token!=0;
}
/* Independent sender-media-time observation: not physical capture truth.
 * Bracket real-time reading with the factory's shared monotonic clock.
 * 1800 marker rows per video track; never retain media or use for admission. */
static gint clock_rows[3];
/* Observation only. A propagated upstream event is not a direct read of
 * GstRtpSessionPrivate.send_latency. No live property changes. */
static GMutex latency_lock;
static guint latency_count[3];
static guint64 latency_last[3]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};
static GstPadProbeReturn latency_event(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;guint track=GPOINTER_TO_UINT(data);
  GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
  if(track<3&&e&&GST_EVENT_TYPE(e)==GST_EVENT_LATENCY){
    GstClockTime value=GST_CLOCK_TIME_NONE;gst_event_parse_latency(e,&value);
    g_mutex_lock(&latency_lock);
    if(latency_count[track]<32){
      latency_count[track]++;
      latency_last[track]=value;
      g_print("%s,track=%u,index=%u,valid=%u,ns=%llu\n",track==2?"C545D_AUDIO_SOURCE_LATENCY_EVENT":"C545D_SOURCE_LATENCY_EVENT",track,latency_count[track],GST_CLOCK_TIME_IS_VALID(value)?1u:0u,(unsigned long long)value);
      fflush(stdout);
    }else latency_last[track]=GST_CLOCK_TIME_NONE; /* fail closed for overflow */
    g_mutex_unlock(&latency_lock);
  }
  return GST_PAD_PROBE_OK;
}
/* Observe actual wire SR and latest propagated event at the outgoing
 * session pad. This does NOT measure the private generation-time state. */
static gint sr_wire_count[2];
/* CI-only controlled fault, opt-in on the owned loopback sender.
 * Modify only selected right-video SR NTP field, not RTP/media/PTS.
 * Do not change the real recording pipeline or system clock. */
static gint fault_sr_count;
static gboolean sr_fault_enabled(void){
  return !g_strcmp0(g_getenv("C545D_CI_SR_FAULT"),"right-second-plus-1389890ns")&&
    !g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")&&
    !g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted");
}
/* Separate hosted fixture mode. Regular RTCP remains scheduled by
 * GStreamer; a marker-window gate never claims deterministic send time. */
static gboolean sr_recovery_trial(void){
  return sr_fault_enabled()&&!g_strcmp0(g_getenv("C545D_CI_SR_RECOVERY"),"window-60-90");
}
static gint window_injected;
#if defined(C545D_CI_LATENCY_SR_SCHEDULE) && defined(C545D_CI_PAY_PROJECTION)
static gint latency_projection_passes;
#endif
static gboolean sr_fault_pending(void){
  if(sr_recovery_trial())return g_atomic_int_get(&window_injected)==0;
#if defined(C545D_CI_LATENCY_SR_SCHEDULE) && defined(C545D_CI_PAY_PROJECTION)
  return g_atomic_int_get(&window_injected)==0;
#else
  return g_atomic_int_get(&fault_sr_count)<2;
#endif
}
static void source_sr_fault(GstBuffer *buf){
  GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(!buf||!gst_rtcp_buffer_validate(buf)||!gst_rtcp_buffer_map(buf,GST_MAP_READWRITE,&r)){
    g_print("C545D_SR_FAULT_ERROR,map=0\n");fflush(stdout);return;
  }
  if(gst_rtcp_buffer_get_first_packet(&r,&p))do{
    if(gst_rtcp_packet_get_type(&p)!=GST_RTCP_TYPE_SR)continue;
    guint32 ssrc,tick,packets,octets;guint64 ntp;
    gst_rtcp_packet_sr_get_sender_info(&p,&ssrc,&ntp,&tick,&packets,&octets);
    if(!ntp)continue;
    gint ordinal=g_atomic_int_add(&fault_sr_count,1);
    if(sr_recovery_trial()){
      gint frames=g_atomic_int_get(&clock_rows[1]);
      if(ordinal<1||frames<60||frames>90||
         !g_atomic_int_compare_and_exchange(&window_injected,0,1))continue;
      g_print("C545D_SR_RECOVERY_WINDOW,ordinal=%d,source_markers=%d\n",ordinal+1,frames);
    }else{
#if defined(C545D_CI_LATENCY_SR_SCHEDULE) && defined(C545D_CI_PAY_PROJECTION)
      /* Separate correlation fixture: establish all original independent
       * projection controls before choosing a regular SR to perturb. */
      if(ordinal<1||g_atomic_int_get(&latency_projection_passes)!=12||
         !g_atomic_int_compare_and_exchange(&window_injected,0,1))continue;
      g_print("C545D_LATENCY_SR_AFTER_PROJECTION,ordinal=%d,paired=12,publication=0\n",ordinal+1);
#else
      if(ordinal!=1)continue;
#endif
    }
    const guint64 shift=G_GUINT64_CONSTANT(5969532);
    if(ntp>G_MAXUINT64-shift){g_print("C545D_SR_FAULT_ERROR,overflow=1\n");break;}
    gst_rtcp_packet_sr_set_sender_info(&p,ssrc,ntp+shift,tick,packets,octets);
    guint64 actual;guint32 a,b,c,d;
    gst_rtcp_packet_sr_get_sender_info(&p,&a,&actual,&b,&c,&d);
    if(a!=ssrc||b!=tick||c!=packets||d!=octets||actual!=ntp+shift){
      g_print("C545D_SR_FAULT_ERROR,readback=0\n");break;
    }
    g_print("C545D_SR_FAULT,track=1,ssrc=%u,tick=%u,original_ntp=%llu,shifted_ntp=%llu,delta_fixed=%llu\n",
      ssrc,tick,(unsigned long long)ntp,(unsigned long long)actual,(unsigned long long)shift);
  }while(gst_rtcp_packet_move_to_next(&p));
  gst_rtcp_buffer_unmap(&r);fflush(stdout);
}
static void source_sr_packet(GstBuffer *buf,guint track){
  GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(track>=2||!buf||!gst_rtcp_buffer_validate(buf)||!gst_rtcp_buffer_map(buf,GST_MAP_READ,&r))return;
  if(gst_rtcp_buffer_get_first_packet(&r,&p))do{
    if(gst_rtcp_packet_get_type(&p)==GST_RTCP_TYPE_SR){
      guint32 ssrc,tick,packets,octets;guint64 ntp;
      gst_rtcp_packet_sr_get_sender_info(&p,&ssrc,&ntp,&tick,&packets,&octets);
      if(ntp&&g_atomic_int_add(&sr_wire_count[track],1)<32){
        g_mutex_lock(&latency_lock);
        guint count=latency_count[track];guint64 latency=latency_last[track];
        g_mutex_unlock(&latency_lock);
        g_print("C545D_SOURCE_SR,track=%u,ssrc=%u,tick=%u,ntp=%llu,event=%u,valid=%u,latency_ns=%llu\n",
          track,ssrc,tick,(unsigned long long)ntp,count,GST_CLOCK_TIME_IS_VALID(latency)?1u:0u,(unsigned long long)latency);
        fflush(stdout);
      }
    }
  }while(gst_rtcp_packet_move_to_next(&p));
  gst_rtcp_buffer_unmap(&r);
}
static GstPadProbeReturn source_sr_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;guint track=GPOINTER_TO_UINT(data);
  gboolean fault=track==1&&sr_fault_enabled()&&sr_fault_pending();
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
    if(fault&&b){
      b=gst_buffer_make_writable(b);GST_PAD_PROBE_INFO_DATA(info)=b;
      source_sr_fault(b);
    }
    source_sr_packet(b,track);
  }else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(fault&&l){l=gst_buffer_list_make_writable(l);GST_PAD_PROBE_INFO_DATA(info)=l;}
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++){
      GstBuffer *b=fault?gst_buffer_list_get_writable(l,i):gst_buffer_list_get(l,i);
      if(fault&&sr_fault_pending())source_sr_fault(b);
      source_sr_packet(b,track);
    }
  }
  return GST_PAD_PROBE_OK;
}
/* Dedicated sender-latency CI only. Fixed scalar evidence for four
 * RTP marker identities per track. No sleeps, retained GstBuffers,
 * event mutations, or new source-oracle rows. */
#ifdef C545D_CI_PAY_PROJECTION
typedef struct {
  guint64 media,base,lo,hi,due,ci,ce,cn,cd;
  guint32 ssrc,tick;guint16 seq;
  gboolean done;
} PayProjection;
static GMutex projection_lock;
static PayProjection projection_rows[3][4];
static guint projection_n[3];
static guint64 projection_distance(guint64 a,guint64 b){return a>=b?a-b:b-a;}
static void pay_projection(GstClock *clock,guint track,guint64 media,guint64 base,
                           guint32 ssrc,guint32 tick,guint16 seq,
                           guint64 before,guint64 after,guint64 ticks){
  if(track>=3||clock!=sync_clock||!GST_CLOCK_TIME_IS_VALID(before)||
     !GST_CLOCK_TIME_IS_VALID(after)||after<before||after-before>GST_MSECOND)return;
  const guint64 epoch=G_GUINT64_CONSTANT(94354848000000000);
  if(ticks<epoch||ticks-epoch>=(G_GUINT64_CONSTANT(1)<<32)*10000000u)return;
  GstClockType type=GST_CLOCK_TYPE_REALTIME;
  g_object_get(clock,"clock-type",&type,NULL);
  GstClock *master=gst_clock_get_master(clock);
  gboolean qualified=type==GST_CLOCK_TYPE_MONOTONIC&&!master;
  if(master)gst_object_unref(master);
  GstClockTime ci,ce,cn,cd;gst_clock_get_calibration(clock,&ci,&ce,&cn,&cd);
  if(!qualified||cn!=1||cd!=1)return;
  guint64 utc=(ticks-epoch)*100u;
  const guint waits[4]={1200,1500,1900,2500};
  g_mutex_lock(&projection_lock);
  for(guint j=0;j<projection_n[track];j++){
    PayProjection *r=&projection_rows[track][j];
    if(r->done||before<r->due)continue;
    gboolean valid=r->ssrc==ssrc&&r->base==base&&r->ci==ci&&r->ce==ce&&r->cn==cn&&r->cd==cd&&
      before>=r->media&&before-r->media>GST_SECOND&&after-r->media<=3*GST_SECOND&&utc>after-r->media+100;
    guint64 lo=valid?utc-(after-r->media)-100:0;
    guint64 hi=valid?utc-(before-r->media)+100:0;
    guint64 worst=valid?MAX(projection_distance(r->lo,hi),projection_distance(r->hi,lo)):G_MAXUINT64;
    gboolean pass=valid&&worst<=500000;
    r->done=TRUE;
    g_print("C545D_PAY_PROJECTION,track=%u,case=%u,ssrc=%u,tick=%u,seq=%u,lag_ns=%llu,worst_ns=%llu,pass=%u,publication=0\n",
      track,j,r->ssrc,r->tick,(guint)r->seq,(unsigned long long)(before>=r->media?before-r->media:0),
      (unsigned long long)worst,pass?1u:0u);
    fflush(stdout);
#if defined(C545D_CI_LATENCY_SR_SCHEDULE) && defined(C545D_CI_PAY_PROJECTION)
    if(pass)g_atomic_int_inc(&latency_projection_passes);
#endif
  }
  guint j=projection_n[track];
  if(j<4&&media<=before&&after-media<=GST_SECOND&&utc>after-media+100&&
     after-media<=(guint64)(2900-waits[j])*GST_MSECOND&&
     after<GST_CLOCK_TIME_NONE-(guint64)waits[j]*GST_MSECOND&&
     (!j||(projection_rows[track][j-1].ssrc==ssrc&&projection_rows[track][j-1].tick!=tick))){
    PayProjection *r=&projection_rows[track][j];
    r->media=media;r->base=base;r->ssrc=ssrc;r->tick=tick;r->seq=seq;
    r->lo=utc-(after-media)-100;r->hi=utc-(before-media)+100;
    r->ci=ci;r->ce=ce;r->cn=cn;r->cd=cd;r->due=after+(guint64)waits[j]*GST_MSECOND;
    projection_n[track]++;
    g_print("C545D_PAY_PROJECTION_EARLY,track=%u,case=%u,ssrc=%u,tick=%u,seq=%u,publication=0\n",track,j,ssrc,tick,(guint)seq);
    fflush(stdout);
  }
  g_mutex_unlock(&projection_lock);
}
#endif
/* Observation only: for naturally late RTP identities, project the
 * media tick from a previously sampled wall/monotonic clock anchor.
 * Do not emit source-oracle rows or change the one-second admission.
 * At most 64 scalar anchors per track, spaced >=50ms apart.
 * Require same SSRC/base/calibration and an anchor <=250ms before
 * media time. This is a clock comparison, not physical capture truth. */
#ifdef C545D_CI_NATURAL_LATE_CLOCK
#define LATE_ANCHORS 64u
typedef struct {
  guint64 before,after,utc,base,ci,ce,cn,cd;
  guint32 ssrc;
} LateAnchor;
static GMutex late_clock_lock;
static LateAnchor late_anchors[3][LATE_ANCHORS];
static guint late_next[3],late_count[3];
static guint64 late_dist(guint64 a,guint64 b){return a>=b?a-b:b-a;}
typedef struct {guint64 lo,hi,worst;gboolean qualified;guint64 early_lo,early_hi,late_lo,late_hi;} LateEvidence;
/* Same numerical and identity predicates for live observation and
 * deterministic native regression. No clock adjustment or RTP mutation. */
static LateEvidence late_evaluate(const LateAnchor *anchors,guint n,
    const LateAnchor *now,guint64 media,gboolean *paired,guint64 *age,guint64 *worst){
  LateEvidence evidence={0};
  *paired=FALSE;*age=0;*worst=G_MAXUINT64;
  if(n>LATE_ANCHORS||!GST_CLOCK_TIME_IS_VALID(media)||
     !GST_CLOCK_TIME_IS_VALID(now->before)||!GST_CLOCK_TIME_IS_VALID(now->after)||
     now->after<now->before||now->after-now->before>GST_MSECOND||
     now->before<=media||now->before-media<=GST_SECOND||
     now->after-media>3*GST_SECOND||now->utc<=now->after-media+100||
     !now->base||now->cn!=1||now->cd!=1)return evidence;
  const LateAnchor *best=NULL;
  for(guint j=0;j<n;j++){
    const LateAnchor *r=&anchors[j];
    if(r->ssrc==now->ssrc&&r->base==now->base&&r->ci==now->ci&&r->ce==now->ce&&
       r->cn==now->cn&&r->cd==now->cd&&GST_CLOCK_TIME_IS_VALID(r->before)&&
       GST_CLOCK_TIME_IS_VALID(r->after)&&r->before<=r->after&&
       r->after-r->before<=GST_MSECOND&&r->after<=media&&
       media-r->after<=250*GST_MSECOND&&r->utc>100&&
       r->utc<=G_MAXUINT64-(media-r->before)-100&&(!best||r->after>best->after))best=r;
  }
  if(!best||now->utc-(now->before-media)>G_MAXUINT64-100)return evidence;
  *paired=TRUE;*age=media-best->after;
  guint64 elo=best->utc+(media-best->after)-100,ehi=best->utc+(media-best->before)+100;
  guint64 llo=now->utc-(now->after-media)-100,lhi=now->utc-(now->before-media)+100;
  *worst=MAX(late_dist(elo,lhi),late_dist(ehi,llo));
  guint64 lo=MIN(elo,llo),hi=MAX(ehi,lhi);
  if(*worst<=500000&&lo>0&&hi>=lo&&hi-lo<=500000)
    evidence=(LateEvidence){lo,hi,*worst,TRUE,elo,ehi,llo,lhi};
  return evidence;
}
#ifdef C545D_CI_NATURAL_LATE_ADMIT
static gboolean late_admission(const LateEvidence *e,guint common,guint precise,guint legacy,
    gboolean precise_logged,gboolean legacy_logged,guint count,guint64 latency){
  return common==0&&precise==16u&&legacy==16u&&!precise_logged&&!legacy_logged&&
    e->qualified&&count&&GST_CLOCK_TIME_IS_VALID(latency);
}
/* Not a live network test. Exact same evaluator and final admission
 * predicate exercised with positive and adversarial scalar inputs. */
static gboolean late_native_selftest(void){
  const guint64 media=2*GST_SECOND,utc=G_GUINT64_CONSTANT(4000000000000000000);
  const LateAnchor anchor={media-100000100,media-100000000,utc-100000000,GST_SECOND,0,0,1,1,7};
  const LateAnchor current={media+1200000000,media+1200000100,utc+1200000100,GST_SECOND,0,0,1,1,7};
  gboolean paired;guint64 age,worst;guint accepted=0,rejected=0;
  LateEvidence e=late_evaluate(&anchor,1,&current,media,&paired,&age,&worst);
  if(!paired||!e.qualified||age!=100000000||worst!=300||
     e.lo!=utc-100||e.hi!=utc+200||!late_admission(&e,0,16,16,FALSE,FALSE,1,1000))return FALSE;
  accepted++;
  /* Choose the most recent eligible anchor regardless of ring order. */
  LateAnchor two[2]={anchor,anchor};
  two[0].before-=50000000;two[0].after-=50000000;two[0].utc-=50000000;
  e=late_evaluate(two,2,&current,media,&paired,&age,&worst);
  if(!e.qualified||age!=100000000)return FALSE;
  accepted++;
  for(guint fault=0;fault<14;fault++){
    LateAnchor old=anchor,now=current;guint n=1;
    switch(fault){
      case 0:n=0;break;
      case 1:old.ssrc++;break;
      case 2:old.base++;break;
      case 3:old.ci++;break;
      case 4:old.before-=200000000;old.after-=200000000;old.utc-=200000000;break;
      case 5:now.before=media+GST_SECOND;now.after=now.before+100;break;
      case 6:now.after=media+3*GST_SECOND+1;now.before=now.after-100;break;
      case 7:now.after=now.before-1;break;
      case 8:now.after=now.before+GST_MSECOND+1;break;
      case 9:now.utc+=1000000;break;
      case 10:old.before=old.after+1;break;
      case 11:now.cn=2;break;
      case 12:old.utc=G_MAXUINT64;break;
      case 13:now.utc=100;break;
    }
    e=late_evaluate(&old,n,&now,media,&paired,&age,&worst);
    if(e.qualified||late_admission(&e,0,16,16,FALSE,FALSE,1,1000))return FALSE;
    rejected++;
  }
  e=late_evaluate(&anchor,1,&current,media,&paired,&age,&worst);
  if(!e.qualified)return FALSE;
  for(guint fault=0;fault<7;fault++){
    if(late_admission(&e,fault==0?1:0,fault==1?20:16,fault==2?20:16,
       fault==3,fault==4,fault==5?0:1,fault==6?GST_CLOCK_TIME_NONE:1000))return FALSE;
    rejected++;
  }
  g_print("C545D_LATE_NATIVE_SELFTEST_PASS,accepted=%u,rejected=%u,wire_live=0,publication=0\n",accepted,rejected);
  return accepted==2&&rejected==21;
}
#endif
static LateEvidence natural_late_clock(GstClock *clock,guint track,guint64 media,guint64 base,
                               guint32 ssrc,guint32 tick,guint16 seq,
                               guint64 before,guint64 after,guint64 ticks){
  LateEvidence evidence={0};
  const guint64 epoch=G_GUINT64_CONSTANT(94354848000000000);
  if(track>=3||clock!=sync_clock||!GST_CLOCK_TIME_IS_VALID(before)||
     !GST_CLOCK_TIME_IS_VALID(after)||after<before||after-before>GST_MSECOND||
     ticks<epoch||ticks-epoch>=(G_GUINT64_CONSTANT(1)<<32)*10000000u)return evidence;
  GstClockType type=GST_CLOCK_TYPE_REALTIME;g_object_get(clock,"clock-type",&type,NULL);
  GstClock *master=gst_clock_get_master(clock);
  gboolean qualified=type==GST_CLOCK_TYPE_MONOTONIC&&!master;
  if(master)gst_object_unref(master);
  GstClockTime ci,ce,cn,cd;gst_clock_get_calibration(clock,&ci,&ce,&cn,&cd);
  if(!qualified||cn!=1||cd!=1)return evidence;
  guint64 utc=(ticks-epoch)*100u;
  g_mutex_lock(&late_clock_lock);
  if(before>media&&before-media>GST_SECOND){
    const LateAnchor now={before,after,utc,base,ci,ce,cn,cd,ssrc};
    gboolean valid=FALSE;guint64 age=0,worst=G_MAXUINT64;
    evidence=late_evaluate(late_anchors[track],late_count[track],&now,media,&valid,&age,&worst);
    g_print("C545D_NATURAL_LATE_CLOCK,track=%u,ssrc=%u,tick=%u,seq=%u,lag_ns=%llu,anchor_age_ns=%llu,paired=%u,worst_ns=%llu,pass=%u,publication=0\n",
      track,ssrc,tick,(guint)seq,(unsigned long long)(before-media),(unsigned long long)age,
      valid?1u:0u,(unsigned long long)worst,evidence.qualified?1u:0u);
  }
  guint n=late_count[track],last=(late_next[track]+LATE_ANCHORS-1)%LATE_ANCHORS;
  if(!n||(after>=late_anchors[track][last].after&&after-late_anchors[track][last].after>=50*GST_MSECOND)){
    late_anchors[track][late_next[track]]=(LateAnchor){before,after,utc,base,ci,ce,cn,cd,ssrc};
    late_next[track]=(late_next[track]+1)%LATE_ANCHORS;
    if(n<LATE_ANCHORS)late_count[track]++;
  }
  g_mutex_unlock(&late_clock_lock);
  return evidence;
}
#endif
static void pay_packet(GstPad *pad,GstBuffer *buf,guint track){
  GstRTPBuffer rtp=GST_RTP_BUFFER_INIT;
  if(track>=3||!gst_rtp_buffer_map(buf,GST_MAP_READ,&rtp))return;
  if((track==2||gst_rtp_buffer_get_marker(&rtp))&&g_atomic_int_add(&clock_rows[track],1)<1800){
    if(track==2){
      guint bytes=gst_rtp_buffer_get_payload_len(&rtp);
      const guchar *payload=gst_rtp_buffer_get_payload(&rtp);
      if(bytes==320&&payload){
        gchar *hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,payload,bytes);
        g_print("C545D_AUDIO_SOURCE_PAYLOAD,ssrc=%u,tick=%u,seq=%u,bytes=%u,sha256=%s\n",
          gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),bytes,hash);
        g_free(hash);
      }
    }
    GstElement *owner=gst_pad_get_parent_element(pad);
    GstClock *clock=owner?gst_element_get_clock(owner):NULL;
    GstEvent *e=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
    const GstSegment *seg=NULL;guint64 run=GST_CLOCK_TIME_NONE;
    if(e)gst_event_parse_segment(e,&seg);
    if(seg&&seg->format==GST_FORMAT_TIME&&seg->rate==1.0&&seg->applied_rate==1.0&&GST_BUFFER_PTS_IS_VALID(buf))
      run=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
    guint64 base=owner?gst_element_get_base_time(owner):GST_CLOCK_TIME_NONE;
    /* Capture rejection reasons at the observation point. No retry,
     * no substitute clock and no extension of the existing time gate. */
    guint common=(!owner?1u:0u)|(!clock?2u:0u)|(clock&&clock!=sync_clock?4u:0u)|
      (!e?8u:0u)|(!seg||seg->format!=GST_FORMAT_TIME?16u:0u)|
      (seg&&(seg->rate!=1.0||seg->applied_rate!=1.0)?32u:0u)|
      (!GST_BUFFER_PTS_IS_VALID(buf)?64u:0u)|(!GST_CLOCK_TIME_IS_VALID(run)?128u:0u)|
      (!GST_CLOCK_TIME_IS_VALID(base)||!base?256u:0u)|
      (GST_CLOCK_TIME_IS_VALID(base)&&GST_CLOCK_TIME_IS_VALID(run)&&run>=GST_CLOCK_TIME_NONE-base?512u:0u);
    guint precise_reason=0,legacy_reason=0;
    guint64 diag_media=GST_CLOCK_TIME_NONE,diag_pb=GST_CLOCK_TIME_NONE,diag_pa=GST_CLOCK_TIME_NONE;
    guint64 diag_lb=GST_CLOCK_TIME_NONE,diag_la=GST_CLOCK_TIME_NONE;
    gboolean precise_logged=FALSE,legacy_logged=FALSE;
    if(clock&&clock==sync_clock&&GST_CLOCK_TIME_IS_VALID(run)&&GST_CLOCK_TIME_IS_VALID(base)&&base>0&&run<GST_CLOCK_TIME_NONE-base){
      guint64 media=base+run;
      guint64 before=gst_clock_get_time(clock);gint64 real_us=g_get_real_time();guint64 after=gst_clock_get_time(clock);
      /* Paired high-resolution UTC observation of the identical media time.
       * FILETIME is 100ns since 1601; NTP era 0 starts in 1900.
       * Separate brackets: neither API is a certified external clock. */
      guint64 precise_before=gst_clock_get_time(clock);
      FILETIME ft;GetSystemTimePreciseAsFileTime(&ft);
      guint64 precise_after=gst_clock_get_time(clock);
      guint64 ticks=((guint64)ft.dwHighDateTime<<32)|ft.dwLowDateTime;
      const guint64 ntp_epoch=G_GUINT64_CONSTANT(94354848000000000);
#ifdef C545D_CI_PAY_PROJECTION
      pay_projection(clock,track,media,base,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),
        gst_rtp_buffer_get_seq(&rtp),precise_before,precise_after,ticks);
#endif
#ifdef C545D_CI_NATURAL_LATE_CLOCK
      LateEvidence late=natural_late_clock(clock,track,media,base,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),
        gst_rtp_buffer_get_seq(&rtp),precise_before,precise_after,ticks);
#ifndef C545D_CI_NATURAL_LATE_ADMIT
      (void)late;
#endif
#endif
      diag_media=media;diag_pb=precise_before;diag_pa=precise_after;diag_lb=before;diag_la=after;
      precise_reason=(ticks<ntp_epoch||ticks-ntp_epoch>=(G_GUINT64_CONSTANT(1)<<32)*10000000u?1u:0u)|
        (precise_after<precise_before?2u:0u)|
        (precise_after>=precise_before&&precise_after-precise_before>GST_MSECOND?4u:0u)|
        (media>precise_after+GST_SECOND?8u:0u)|(precise_before>media+GST_SECOND?16u:0u);
      if(ticks>=ntp_epoch&&ticks-ntp_epoch<(G_GUINT64_CONSTANT(1)<<32)*10000000u&&
         precise_after>=precise_before&&precise_after-precise_before<=GST_MSECOND&&
         media<=precise_after+GST_SECOND&&precise_before<=media+GST_SECOND){
        guint64 ntp=(ticks-ntp_epoch)*100u;
        gint64 low=(gint64)ntp+(gint64)media-(gint64)precise_after;
        gint64 high=(gint64)ntp+(gint64)media-(gint64)precise_before;
        if(low>0&&high>=low){
          precise_logged=TRUE;
          g_print("%s,track=%u,ssrc=%u,tick=%u,seq=%u,low_ns=%llu,high_ns=%llu,bracket_ns=%llu\n",
            track==2?"C545D_AUDIO_SOURCE_PRECISE_ROW":"C545D_SOURCE_PRECISE_ROW",track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
            (unsigned long long)low,(unsigned long long)high,(unsigned long long)(precise_after-precise_before));
        }else precise_reason|=32u;
      }
      /* Limit arithmetic to the current NTP era and a local one-second bracket.
       * Wallclock resolution/steps and encoder scheduling errors are NOT
       * bounded by the bracket alone. Treat the resulting interval as diagnostic. */
      legacy_reason=(real_us<=0||real_us>=2085978496000000LL?1u:0u)|(after<before?2u:0u)|
        (after>=before&&after-before>GST_MSECOND?4u:0u)|
        (media>after+GST_SECOND?8u:0u)|(before>media+GST_SECOND?16u:0u);
      if(real_us>0&&real_us<2085978496000000LL&&after>=before&&after-before<=GST_MSECOND&&
         media<=after+GST_SECOND&&before<=media+GST_SECOND){
        legacy_logged=TRUE;
        guint64 ntp=(guint64)real_us*1000u+G_GUINT64_CONSTANT(2208988800000000000);
        gint64 dlo=(gint64)media-(gint64)after,dhi=(gint64)media-(gint64)before;
        guint64 low=(guint64)((gint64)ntp+dlo),high=(guint64)((gint64)ntp+dhi);
        g_print("%s,track=%u,ssrc=%u,tick=%u,seq=%u,low_ns=%llu,high_ns=%llu,bracket_ns=%llu\n",
          track==2?"C545D_AUDIO_SOURCE_CLOCK_ROW":"C545D_SOURCE_CLOCK_ROW",track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
          (unsigned long long)low,(unsigned long long)high,(unsigned long long)(after-before));
        g_mutex_lock(&latency_lock);
        guint count=latency_count[track];guint64 latency=latency_last[track];
        g_mutex_unlock(&latency_lock);
        g_print("%s,track=%u,ssrc=%u,tick=%u,seq=%u,events=%u,valid=%u,latency_ns=%llu\n",
          track==2?"C545D_AUDIO_SOURCE_LATENCY_JOIN":"C545D_SOURCE_CLOCK_LATENCY_JOIN",track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
          count,GST_CLOCK_TIME_IS_VALID(latency)?1u:0u,(unsigned long long)latency);
        fflush(stdout);
      }
#if defined(C545D_CI_NATURAL_LATE_CLOCK) && defined(C545D_CI_NATURAL_LATE_ADMIT)
      /* Only the demonstrated pure lateness rejection. No fabricated
       * legacy-clock row; snapshot the actual latency event independently.
       * The existing receiver oracles still test the whole interval. */
      if(common==0&&precise_reason==16u&&legacy_reason==16u&&
         !precise_logged&&!legacy_logged&&late.qualified){
        g_mutex_lock(&latency_lock);
        guint count=latency_count[track];guint64 latency=latency_last[track];
        g_mutex_unlock(&latency_lock);
        if(late_admission(&late,common,precise_reason,legacy_reason,precise_logged,legacy_logged,count,latency)){
          g_print("%s,track=%u,ssrc=%u,tick=%u,seq=%u,low_ns=%llu,high_ns=%llu,bracket_ns=%llu\n",
            track==2?"C545D_AUDIO_SOURCE_PRECISE_ROW":"C545D_SOURCE_PRECISE_ROW",track,
            gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
            (unsigned long long)late.lo,(unsigned long long)late.hi,(unsigned long long)(late.hi-late.lo));
          g_print("%s,track=%u,ssrc=%u,tick=%u,seq=%u,events=%u,valid=1,latency_ns=%llu\n",
            track==2?"C545D_AUDIO_SOURCE_LATENCY_JOIN":"C545D_SOURCE_CLOCK_LATENCY_JOIN",track,
            gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),count,(unsigned long long)latency);
          g_print("C545D_NATURAL_LATE_ADMITTED,track=%u,ssrc=%u,tick=%u,seq=%u,low_ns=%llu,high_ns=%llu,worst_ns=%llu,publication=0\n",
            track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
            (unsigned long long)late.lo,(unsigned long long)late.hi,(unsigned long long)late.worst);
          g_print("C545D_NATURAL_LATE_INTERVALS,track=%u,ssrc=%u,tick=%u,seq=%u,early_lo=%llu,early_hi=%llu,late_lo=%llu,late_hi=%llu,publication=0\n",
            track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
            (unsigned long long)late.early_lo,(unsigned long long)late.early_hi,(unsigned long long)late.late_lo,(unsigned long long)late.late_hi);
          precise_logged=TRUE;fflush(stdout);
        }
      }
#endif
    }
    if(!precise_logged||!legacy_logged){
      g_print("C545D_SOURCE_OBSERVATION_REJECT,track=%u,ssrc=%u,tick=%u,seq=%u,common_mask=%u,precise_mask=%u,legacy_mask=%u,precise_logged=%u,legacy_logged=%u,media_ns=%llu,base_ns=%llu,run_ns=%llu,precise_before_ns=%llu,precise_after_ns=%llu,legacy_before_ns=%llu,legacy_after_ns=%llu,publication=0\n",
        track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),gst_rtp_buffer_get_seq(&rtp),
        common,precise_reason,legacy_reason,precise_logged?1u:0u,legacy_logged?1u:0u,
        (unsigned long long)diag_media,(unsigned long long)base,(unsigned long long)run,
        (unsigned long long)diag_pb,(unsigned long long)diag_pa,(unsigned long long)diag_lb,(unsigned long long)diag_la);
      fflush(stdout);
    }
    if(e)gst_event_unref(e);if(clock)gst_object_unref(clock);if(owner)gst_object_unref(owner);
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
  GstElement *p=gst_bin_get_by_name_recurse_up(GST_BIN(bin),track==2?"pay1":"pay0");
  GstPad *pad=p?gst_element_get_static_pad(p,"src"):NULL;
  if(p)gst_object_unref(p);
  if(!pad)return FALSE;
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,pay_probe,GUINT_TO_POINTER(track),NULL);
  gulong event_token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_EVENT_UPSTREAM,latency_event,GUINT_TO_POINTER(track),NULL);
  if(!token||!event_token){if(token)gst_pad_remove_probe(pad,token);if(event_token)gst_pad_remove_probe(pad,event_token);}
  gst_object_unref(pad);return token!=0&&event_token!=0;
}
/* After prepare, enumerate the actual media pipeline. Reject ambiguous
 * topology; inspect the video GstRtpSession behind send_rtp_src_0 rather
 * than trusting only the rtpbin default. */
static void clock_settings_prepared(GstRTSPMedia *media,gpointer data){
  guint track=GPOINTER_TO_UINT(data),found=0;gboolean ok=FALSE,send=FALSE,session_send=FALSE;
  gint ntp=-1,session_ntp=-1;GstElement *root=gst_rtsp_media_get_element(media),*manager=NULL;
  if(root){
    for(guint depth=0;depth<16;depth++){
      GstObject *parent=gst_object_get_parent(GST_OBJECT(root));
      if(!parent)break;
      if(!GST_IS_ELEMENT(parent)){gst_object_unref(parent);break;}
      gst_object_unref(root);root=GST_ELEMENT(parent);
    }
    if(GST_IS_BIN(root)){
      GstIterator *it=gst_bin_iterate_recurse(GST_BIN(root));GValue item=G_VALUE_INIT;guint steps=0;
      if(it){
        while(steps++<256){
          GstIteratorResult r=gst_iterator_next(it,&item);
          if(r==GST_ITERATOR_DONE){ok=TRUE;break;}
          if(r!=GST_ITERATOR_OK)break; /* topology change: unknown, no retry */
          GstElement *e=g_value_get_object(&item);GstElementFactory *factory=e?gst_element_get_factory(e):NULL;
          if(factory&&!g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)),"rtpbin")){
            found++;if(!manager)manager=gst_object_ref(e);
          }
          g_value_reset(&item);
        }
        if(G_VALUE_TYPE(&item))g_value_unset(&item);
        gst_iterator_free(it);
      }
    }
  }
  ok=ok&&found==1&&manager&&g_object_class_find_property(G_OBJECT_GET_CLASS(manager),"rtcp-sync-send-time")&&g_object_class_find_property(G_OBJECT_GET_CLASS(manager),"ntp-time-source");
  if(ok){
    g_object_get(manager,"rtcp-sync-send-time",&send,"ntp-time-source",&ntp,NULL);
    GstPad *ghost=gst_element_get_static_pad(manager,track==2?"send_rtp_src_1":"send_rtp_src_0");
    GstPad *target=ghost&&GST_IS_GHOST_PAD(ghost)?gst_ghost_pad_get_target(GST_GHOST_PAD(ghost)):NULL;
    GstElement *session=target?gst_pad_get_parent_element(target):NULL;
    GstElementFactory *factory=session?gst_element_get_factory(session):NULL;
    ok=factory&&!g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)),"rtpsession")&&
      g_object_class_find_property(G_OBJECT_GET_CLASS(session),"rtcp-sync-send-time")&&g_object_class_find_property(G_OBJECT_GET_CLASS(session),"ntp-time-source");
    if(ok){
      g_object_get(session,"rtcp-sync-send-time",&session_send,"ntp-time-source",&session_ntp,NULL);
#ifdef C545D_CI_LATENCY_SR_SCHEDULE
      /* Dedicated correlation fixture: retain the exact NTP perturbation,
       * improve opportunity for regular reports after baseline projection.
       * Not a guarantee of report timing or a receiver setting. */
      if(track==1&&sr_fault_enabled()&&!sr_recovery_trial()){
        guint64 old_interval=0,actual_interval=0;
        if(g_object_class_find_property(G_OBJECT_GET_CLASS(session),"rtcp-min-interval")){
          g_object_get(session,"rtcp-min-interval",&old_interval,NULL);
          g_object_set(session,"rtcp-min-interval",(guint64)GST_SECOND,NULL);
          g_object_get(session,"rtcp-min-interval",&actual_interval,NULL);
        }
        g_print("C545D_LATENCY_SR_SCHEDULE,track=1,old_ns=%llu,actual_ns=%llu,valid=%u\n",
          (unsigned long long)old_interval,(unsigned long long)actual_interval,actual_interval==GST_SECOND?1u:0u);
      }
#endif
      if(track==1&&sr_recovery_trial()){
        guint64 old=0,actual=0;
        if(g_object_class_find_property(G_OBJECT_GET_CLASS(session),"rtcp-min-interval")){
          g_object_get(session,"rtcp-min-interval",&old,NULL);
          g_object_set(session,"rtcp-min-interval",(guint64)1500000000,NULL);
          g_object_get(session,"rtcp-min-interval",&actual,NULL);
        }
        g_print("C545D_SR_RECOVERY_SCHEDULE,old_ns=%llu,actual_ns=%llu,valid=%u\n",
          (unsigned long long)old,(unsigned long long)actual,actual==1500000000u?1u:0u);
      }
      GstPad *rtcp=track==2?NULL:gst_element_get_static_pad(session,"send_rtcp_src");
      gulong tap=rtcp?gst_pad_add_probe(rtcp,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,source_sr_probe,GUINT_TO_POINTER(track),NULL):0;
      g_print("C545D_SOURCE_SR_TAP,track=%u,attached=%u\n",track,tap?1u:0u);
      if(rtcp)gst_object_unref(rtcp);
    }
    if(session)gst_object_unref(session);if(target)gst_object_unref(target);if(ghost)gst_object_unref(ghost);
  }
  g_print("%s,track=%u,valid=%u,managers=%u,bin_send=%u,bin_ntp=%d,session_send=%u,session_ntp=%d\n",
    track==2?"C545D_AUDIO_SOURCE_CLOCK_SETTINGS":"C545D_SOURCE_CLOCK_SETTINGS",track,ok?1u:0u,found,send?1u:0u,ntp,session_send?1u:0u,session_ntp);
  fflush(stdout);if(manager)gst_object_unref(manager);if(root)gst_object_unref(root);
}
static void sync_media(GstRTSPMedia *media,gboolean wide){
  GstElement *bin=gst_rtsp_media_get_element(media);
  gboolean ok=bin&&sync_attach(bin,"syncv",wide?0:1);
  if(ok&&wide)ok=sync_attach(bin,"synca",2);
  if(ok)ok=attach_pay(bin,wide?0:1);
  if(ok)g_signal_connect(media,"prepared",G_CALLBACK(clock_settings_prepared),GUINT_TO_POINTER(wide?0:1));
#ifdef C545D_CI_AUDIO_EPOCH_OBSERVE
  if(ok&&wide){
    ok=attach_pay(bin,2);
    if(ok)g_signal_connect(media,"prepared",G_CALLBACK(clock_settings_prepared),GUINT_TO_POINTER(2));
  }
#endif
  if(bin)gst_object_unref(bin);
  if(!ok){g_print("C545D_SYNC_SOURCE_ATTACH_FAIL\n");fflush(stdout);}
}
