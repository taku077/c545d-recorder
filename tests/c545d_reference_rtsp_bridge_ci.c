/* Hosted loopback RTSP only: bounded, serialized bridge from decoded
 * appsinks to appsrc. No production changes, no physical-clock claims.
 * This first bridge deliberately fails closed on startup/retiming rejects. */
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif
#include "c545d_reference_normalize_ci.h"
#include <gst/app/gstappsrc.h>
#include <gst/gsttracer.h> /* installed public tracer API */
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include <gst/video/video.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#define OUT_LIMIT 8u
/* Only synthetic media has this visual ID. Audio requires exact received
 * RTP PTS, SSRC/sequence/timestamp progression, count and canonical PCM hash.
 * Fixed numeric table, no retained packet references or streaming logs. */
#define AUDIO_ROWS 600u
typedef struct {guint64 pts,hash;guint32 ssrc,stamp;guint16 seq;} AudioRow;
typedef struct {GMutex lock;AudioRow rows[AUDIO_ROWS];guint n,used,bad;} AudioEvidence;
static guint16 alaw_word(guint8 x){
  guint a=x^0x55u,seg=(a>>4)&7u,q=a&15u;
  gint t=(gint)(seg?((2u*q+33u)<<(seg+2)):((2u*q+1u)<<3));
  return (guint16)((a&128u)?t:-t);
}
static guint64 signature(const guint8 *d,gboolean encoded){
  guint64 h=G_GUINT64_CONSTANT(14695981039346656037);
  for(guint i=0;i<320;i++){
    guint16 v=encoded?alaw_word(d[i]):GST_READ_UINT16_LE(d+2*i);
    h=(h^(guint64)v)*G_GUINT64_CONSTANT(1099511628211);
  }
  return h;
}
static void audio_observe(AudioEvidence *e,GstBuffer *b){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  g_mutex_lock(&e->lock);
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r)){e->bad++;goto done;}
  const guint8 *d=(const guint8*)gst_rtp_buffer_get_payload(&r);
  if(e->n>=AUDIO_ROWS||!d||gst_rtp_buffer_get_payload_len(&r)!=320||
     gst_rtp_buffer_get_payload_type(&r)!=8||!GST_BUFFER_PTS_IS_VALID(b)){e->bad++;goto unmap;}
  AudioRow row={GST_BUFFER_PTS(b),signature(d,TRUE),gst_rtp_buffer_get_ssrc(&r),
    gst_rtp_buffer_get_timestamp(&r),gst_rtp_buffer_get_seq(&r)};
  if(e->n){
    AudioRow *p=&e->rows[e->n-1];
    if(row.ssrc!=p->ssrc||(guint16)(row.seq-p->seq)!=1||
       (guint32)(row.stamp-p->stamp)!=320)e->bad++;
  }
  e->rows[e->n++]=row;
unmap:
  gst_rtp_buffer_unmap(&r);
done:
  g_mutex_unlock(&e->lock);
}
static GstPadProbeReturn audio_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;AudioEvidence *e=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)audio_observe(e,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *list=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(list)for(guint i=0;i<gst_buffer_list_length(list);i++)audio_observe(e,gst_buffer_list_get(list,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean audio_verify(AudioEvidence *e,GstBuffer *b){
  GstMapInfo m;
  if(!gst_buffer_map(b,&m,GST_MAP_READ))return FALSE;
  gboolean ok=m.size==640;
  guint64 hash=ok?signature(m.data,FALSE):0;
  gst_buffer_unmap(b,&m);
  g_mutex_lock(&e->lock);
  ok=ok&&!e->bad&&e->used<e->n&&e->rows[e->used].pts==GST_BUFFER_PTS(b)&&e->rows[e->used].hash==hash;
  if(ok)e->used++;
  g_mutex_unlock(&e->lock);return ok;
}
static gboolean video_verify(GstSample *sample,guint k,guint count,guint *last){
  GstVideoInfo vi;GstVideoFrame vf={0};GstBuffer *b=gst_sample_get_buffer(sample);
  if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(sample))||GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||
     GST_VIDEO_INFO_WIDTH(&vi)!=1280||GST_VIDEO_INFO_HEIGHT(&vi)!=720||!gst_video_frame_map(&vf,&vi,b,GST_MAP_READ))return FALSE;
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  guint id=0;gboolean ok=stride>0;
  for(guint bit=0;ok&&bit<12;bit++){
    guint x=(bit+2)*1280/16,yy=3*720/32,sum=0;
    for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
    guint v=sum>=25*180?1:sum<=25*70?0:2;
    if(v==2||(bit==0&&v!=1)||(bit==11&&v!=0))ok=FALSE;
    if(bit>0&&bit<11&&v==1)id|=1u<<(bit-1);
  }
  gst_video_frame_unmap(&vf);
  ok=ok&&id>=k*512&&id<k*512+330&&(!count||id==*last+1);
  if(ok)*last=id;return ok;
}

/* Finite synthetic-only provenance trace. No payload reads, retained
 * buffers, per-packet logging or timestamp selection. Exact PTS join is
 * diagnostic only: a multi-row match is reported, not silently resolved. */
#define VIDEO_TRACE_RTP 16384u
#define VIDEO_TRACE_MEDIA 1024u
typedef struct {
  guint64 pts,lo,hi,observed;
  guint32 ssrc,stamp;
  guint count,invalid,marker,seq;
} VRefRow;
typedef struct {
  GMutex lock;
  VRefRow *rows;
  guint n,capacity,dropped,bad;
  GstPad *pad;gulong token;
  guint stage;
} VRefTrace;
static void vref_read(GstBuffer *b,VRefRow *r){
  r->pts=GST_BUFFER_PTS(b);r->lo=GST_CLOCK_TIME_NONE;r->hi=0;r->observed=gst_util_get_timestamp();
  gpointer it=NULL;GstMeta *m;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *ref=(GstReferenceTimestampMeta*)m;
    if(!is_ntp_meta(ref))continue;
    r->count++;
    if(!GST_CLOCK_TIME_IS_VALID(ref->timestamp))r->invalid++;
    else{r->lo=MIN(r->lo,ref->timestamp);r->hi=MAX(r->hi,ref->timestamp);}
  }
}
static void vref_record(VRefTrace *t,GstBuffer *b){
  VRefRow r={0};if(!b)return;
  vref_read(b,&r);
  gboolean good=TRUE;
  if(t->stage==0){
    GstRTPBuffer p=GST_RTP_BUFFER_INIT;
    if(!gst_rtp_buffer_map(b,GST_MAP_READ,&p))good=FALSE;
    else{
      r.ssrc=gst_rtp_buffer_get_ssrc(&p);r.stamp=gst_rtp_buffer_get_timestamp(&p);
      r.marker=gst_rtp_buffer_get_marker(&p);r.seq=gst_rtp_buffer_get_seq(&p);
      gst_rtp_buffer_unmap(&p);
    }
  }
  g_mutex_lock(&t->lock);
  if(!good)t->bad++;
  else if(t->n<t->capacity)t->rows[t->n++]=r;
  else t->dropped++;
  g_mutex_unlock(&t->lock);
}
static GstPadProbeReturn vref_probe(GstPad *pad,GstPadProbeInfo *info,gpointer user){
  (void)pad;VRefTrace *t=user;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)vref_record(t,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)vref_record(t,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean vref_attach(VRefTrace *t,GstElement *pipe,const gchar *name,guint stage){
  t->stage=stage;t->capacity=stage?VIDEO_TRACE_MEDIA:VIDEO_TRACE_RTP;
  t->rows=g_try_new0(VRefRow,t->capacity);
  GstElement *e=gst_bin_get_by_name(GST_BIN(pipe),name);
  if(!e||!t->rows){if(e)gst_object_unref(e);return FALSE;}
  t->pad=gst_element_get_static_pad(e,stage?"src":"sink");gst_object_unref(e);
  if(!t->pad)return FALSE;
  t->token=gst_pad_add_probe(t->pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,vref_probe,t,NULL);
  return t->token!=0;
}
static void vref_report(VRefTrace *t,guint track,guint stage,const VRefRow *target){
  guint hits=0,with_ref=0,multi=0,invalid=0,lo_match=0,hi_match=0,markers=0,distinct=0;
  guint64 lo=GST_CLOCK_TIME_NONE,hi=0;
  guint32 ssrc=0,stamp=0;
  for(guint i=0;i<t->n;i++){
    const VRefRow *r=&t->rows[i];
    if(!target||!GST_CLOCK_TIME_IS_VALID(target->pts)||r->pts!=target->pts)continue;
    if(stage==0){
      if(!hits){ssrc=r->ssrc;stamp=r->stamp;distinct=1;}
      else if(r->ssrc!=ssrc||r->stamp!=stamp)distinct=2; /* 2 means >=2 */
      markers+=r->marker;
    }
    hits++;multi+=r->count>1;invalid+=r->invalid;
    if(GST_CLOCK_TIME_IS_VALID(r->lo)){
      with_ref++;lo=MIN(lo,r->lo);hi=MAX(hi,r->hi);
      lo_match+=r->lo==target->lo||r->hi==target->lo;
      hi_match+=r->lo==target->hi||r->hi==target->hi;
    }
  }
  printf("C545D_RTSP_VREF_STAGE,track=%u,stage=%u,rows=%u,dropped=%u,bad=%u,conflict_join=%u,with_ref=%u,multi=%u,invalid=%u,span_ns=%llu,lo_match=%u,hi_match=%u,markers=%u,rtp_keys_class=%u\n",
    track,stage,t->n,t->dropped,t->bad,hits,with_ref,multi,invalid,
    (unsigned long long)(GST_CLOCK_TIME_IS_VALID(lo)?hi-lo:0),lo_match,hi_match,markers,distinct);
}
static void vref_clear(VRefTrace *t){
  if(t->token)gst_pad_remove_probe(t->pad,t->token);
  if(t->pad)gst_object_unref(t->pad);
  g_free(t->rows);g_mutex_clear(&t->lock);
}

/* CI-only wire SR census: do not modify packets or choose a reference.
 * Observer time is an upper-bound chronology at depay input, not the
 * jitterbuffer's internal anchor-update instant. */
#define SR_LIMIT 512u
typedef struct { guint32 ssrc,stamp; guint64 ntp,observed; } WireSR;
typedef struct { GMutex lock; WireSR rows[SR_LIMIT]; guint n,dropped,bad,pads; } SRAudit;
static gboolean sr_predict(const WireSR *s,guint32 stamp,guint64 *out){
  if(!s->ntp||!GST_CLOCK_TIME_IS_VALID(s->ntp))return FALSE;
  guint32 d=stamp-s->stamp;
  if(d==0x80000000u)return FALSE;
  gboolean backward=d>0x80000000u;
  guint32 ticks=backward?(guint32)(0u-d):d;
  /* bounded extrapolation for the finite 90kHz video fixture */
  if(ticks>90000u*60u)return FALSE;
  guint64 ns=gst_util_uint64_scale(ticks,GST_SECOND,90000);
  if(backward){if(ns>s->ntp)return FALSE;*out=s->ntp-ns;}
  else{if(ns>=GST_CLOCK_TIME_NONE-s->ntp)return FALSE;*out=s->ntp+ns;}
  return TRUE;
}
static void sr_observe(SRAudit *a,GstBuffer *b){
  GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  g_mutex_lock(&a->lock);
  if(!b||!gst_rtcp_buffer_map(b,GST_MAP_READ,&r)){a->bad++;goto done;}
  if(gst_rtcp_buffer_get_first_packet(&r,&p))do{
    if(gst_rtcp_packet_get_type(&p)!=GST_RTCP_TYPE_SR)continue;
    guint32 ssrc=0,stamp=0;guint64 ntp=0;
    gst_rtcp_packet_sr_get_sender_info(&p,&ssrc,&ntp,&stamp,NULL,NULL);
    if(!ntp){a->bad++;continue;}
    if(a->n>=SR_LIMIT){a->dropped++;continue;}
    WireSR row={ssrc,stamp,gst_util_uint64_scale(ntp,GST_SECOND,G_GUINT64_CONSTANT(1)<<32),gst_util_get_timestamp()};
    a->rows[a->n++]=row;
  }while(gst_rtcp_packet_move_to_next(&p));
  gst_rtcp_buffer_unmap(&r);
done:g_mutex_unlock(&a->lock);
}
static GstPadProbeReturn sr_probe(GstPad *pad,GstPadProbeInfo *info,gpointer user){
  (void)pad;SRAudit *a=user;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)sr_observe(a,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)sr_observe(a,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static void sr_pad(GstElement *e,GstPad *pad,gpointer user){
  (void)e;SRAudit *a=user;
  if(g_strcmp0(GST_PAD_NAME(pad),"sink_rtcp"))return;
  GQuark q=g_quark_from_static_string("c545d-bridge-wire-sr");
  if(!g_object_replace_qdata(G_OBJECT(pad),q,NULL,GINT_TO_POINTER(1),NULL,NULL))return;
  gulong id=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,sr_probe,a,NULL);
  g_mutex_lock(&a->lock);if(id)a->pads++;else a->bad++;g_mutex_unlock(&a->lock);
}
static void sr_element(GstBin *root,GstBin *bin,GstElement *e,gpointer user){
  (void)root;(void)bin;
  GstElementFactory *f=gst_element_get_factory(e);
  if(!f||g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(f)),"rtpjitterbuffer"))return;
  g_signal_connect(e,"pad-added",G_CALLBACK(sr_pad),user);
  GstPad *pad=gst_element_get_static_pad(e,"sink_rtcp");
  if(pad){sr_pad(e,pad,user);gst_object_unref(pad);}
}
static void sr_compare(SRAudit *a,VRefTrace *t,guint track,const VRefRow *target){
  guint joins=0,keys=0,markers=0,eligible=0,lo_exact=0,hi_exact=0,lo_prior=0,hi_prior=0;
  guint64 lo_min=GST_CLOCK_TIME_NONE,hi_min=GST_CLOCK_TIME_NONE;
  guint32 ssrc=0,stamp=0;
  if(target)for(guint i=0;i<t->n;i++){
    VRefRow *r=&t->rows[i];
    if(r->pts!=target->pts)continue;
    if(!joins){ssrc=r->ssrc;stamp=r->stamp;keys=1;}
    else if(ssrc!=r->ssrc||stamp!=r->stamp)keys=2;
    joins++;markers+=r->marker;
  }
  if(joins&&keys==1&&markers==1)for(guint i=0;i<a->n;i++){
    WireSR *s=&a->rows[i];guint64 pred;
    if(s->ssrc!=ssrc||!sr_predict(s,stamp,&pred))continue;
    eligible++;
    guint64 dl=rt_distance(pred,target->lo),dh=rt_distance(pred,target->hi);
    lo_min=MIN(lo_min,dl);hi_min=MIN(hi_min,dh);
    lo_exact+=dl==0;hi_exact+=dh==0;
    /* A matching prior report must precede at least one corresponding
     * observed packet. This is necessary, not proof of causation. */
    gboolean lp=FALSE,hp=FALSE;
    for(guint j=0;j<t->n;j++){
      VRefRow *r=&t->rows[j];
      if(r->pts!=target->pts||r->count!=1||r->invalid||s->observed>r->observed)continue;
      lp|=dl==0&&r->lo==target->lo;hp|=dh==0&&r->lo==target->hi;
    }
    lo_prior+=lp;hi_prior+=hp;
  }
  printf("C545D_RTSP_SR_COMPARE,track=%u,joins=%u,keys=%u,markers=%u,eligible=%u,lo_exact=%u,hi_exact=%u,lo_prior=%u,hi_prior=%u,lo_residual_ns=%llu,hi_residual_ns=%llu\n",
    track,joins,keys,markers,eligible,lo_exact,hi_exact,lo_prior,hi_prior,(unsigned long long)lo_min,(unsigned long long)hi_min);
}
static gboolean sr_selftest(void){
  WireSR s={1,0xfffffff0u,10*GST_SECOND,0};guint64 p=0;
  if(!sr_predict(&s,0x20u,&p)||p!=10*GST_SECOND+gst_util_uint64_scale(48,GST_SECOND,90000))return FALSE;
  if(!sr_predict(&s,0xffffffe0u,&p)||p!=10*GST_SECOND-gst_util_uint64_scale(16,GST_SECOND,90000))return FALSE;
  if(sr_predict(&s,s.stamp+0x80000000u,&p)||sr_predict(&s,s.stamp+90000u*61u,&p))return FALSE;
  s.ntp=1;if(sr_predict(&s,s.stamp-90000u,&p))return FALSE;
  puts("C545D_RTSP_SR_SELFTEST,wrap=1,backward=1,half_range=1,distance_bound=1,underflow=1");return TRUE;
}

/* Experimental continuity policy, not physical exposure truth.
 * Only resolve a two-value conflict proven by complete same-key packet
 * group and two prior wire SR mappings. No tolerance-based merging. */
#define SR_CONFLICT_LIMIT GST_MSECOND
typedef struct {guint32 ssrc,stamp;guint64 ref;gboolean valid;} PrevRef;
typedef struct {guint32 ssrc,stamp;guint64 earliest[2];guint count,seen;} RefGroup;
static gboolean group_evidence(VRefTrace *t,const VRefRow *v,RefGroup *g){
  memset(g,0,sizeof(*g));guint seq=0,markers=0;
  if(!GST_CLOCK_TIME_IS_VALID(v->pts)||!GST_CLOCK_TIME_IS_VALID(v->lo)||v->invalid)return FALSE;
  g_mutex_lock(&t->lock);
  gboolean ok=!t->bad&&!t->dropped;
  for(guint i=0;ok&&i<t->n;i++){
    VRefRow *r=&t->rows[i];if(r->pts!=v->pts)continue;
    if(!g->count){g->ssrc=r->ssrc;g->stamp=r->stamp;}
    else if(markers||r->ssrc!=g->ssrc||r->stamp!=g->stamp||(guint16)(r->seq-seq)!=1){ok=FALSE;break;}
    if(r->count!=1||r->invalid||r->lo!=r->hi||(r->lo!=v->lo&&r->lo!=v->hi)){ok=FALSE;break;}
    guint k=r->lo==v->lo?0:1;
    if(!(g->seen&(1u<<k)))g->earliest[k]=r->observed;
    else g->earliest[k]=MIN(g->earliest[k],r->observed);
    g->seen|=1u<<k;g->count++;seq=r->seq;markers+=r->marker;
  }
  /* No second PTS for the same key in the observed packet table. */
  for(guint i=0;ok&&i<t->n;i++){
    VRefRow *r=&t->rows[i];if(r->ssrc==g->ssrc&&r->stamp==g->stamp&&r->pts!=v->pts)ok=FALSE;
  }
  g_mutex_unlock(&t->lock);
  return ok&&g->count&&markers==1&&g->seen==(v->lo==v->hi?1u:3u);
}
static gboolean choose_continuous(const PrevRef *p,const RefGroup *g,guint64 lo,guint64 hi,guint64 *selected){
  if(!p->valid||p->ssrc!=g->ssrc||g->stamp-p->stamp!=6000u||hi<=lo||hi-lo>SR_CONFLICT_LIMIT)return FALSE;
  WireSR prev={p->ssrc,p->stamp,p->ref,0};guint64 expected;
  if(!sr_predict(&prev,g->stamp,&expected))return FALSE;
  guint64 a=rt_distance(lo,expected),b=rt_distance(hi,expected);
  /* One endpoint must agree to within the integer scaling roundoff. */
  if(a==b||MIN(a,b)>1)return FALSE;
  *selected=a<b?lo:hi;return TRUE;
}
static gboolean supported(SRAudit *a,const RefGroup *g,guint64 lo,guint64 hi){
  guint hits=0;g_mutex_lock(&a->lock);
  if(!a->bad&&!a->dropped)for(guint i=0;i<a->n;i++){
    WireSR *s=&a->rows[i];guint64 pred;
    if(s->ssrc!=g->ssrc||!sr_predict(s,g->stamp,&pred))continue;
    if(pred==lo&&s->observed<=g->earliest[0])hits|=1;
    if(pred==hi&&s->observed<=g->earliest[1])hits|=2;
  }
  g_mutex_unlock(&a->lock);return hits==3;
}
static GstBuffer *resolved_copy(GstBuffer *b,guint64 selected){
  GstBuffer *copy=gst_buffer_copy(b);if(!copy)return NULL;
  for(;;){
    gpointer it=NULL;GstMeta *m,*remove=NULL;
    while((m=gst_buffer_iterate_meta_filtered(copy,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
      if(is_ntp_meta(r)&&r->timestamp!=selected){remove=m;break;}
    }
    if(!remove)break;
    if(!gst_buffer_remove_meta(copy,remove)){gst_buffer_unref(copy);return NULL;}
  }
  NtpAudit audit;
  if(audit_ntp(copy,&audit)!=RT_OK||audit.count!=1){gst_buffer_unref(copy);return NULL;}
  return copy;
}
static gboolean conflict_selftest(void){
  PrevRef p={5,0xfffffff0u,10*GST_SECOND,TRUE};
  RefGroup g={0};g.ssrc=5;g.stamp=p.stamp+6000u;
  guint64 expected=p.ref+gst_util_uint64_scale(6000,GST_SECOND,90000),v=0;
  if(!choose_continuous(&p,&g,expected,expected+175332,&v)||v!=expected)return FALSE;
  if(!choose_continuous(&p,&g,expected-175332,expected,&v)||v!=expected)return FALSE;
  if(choose_continuous(&p,&g,expected-100,expected+100,&v)||
     choose_continuous(&p,&g,expected,expected+GST_MSECOND+1,&v)||
     choose_continuous(&p,&g,expected+10,expected+20,&v))return FALSE;
  g.stamp++;if(choose_continuous(&p,&g,expected,expected+1,&v))return FALSE;
  g.stamp--;g.ssrc++;if(choose_continuous(&p,&g,expected,expected+1,&v))return FALSE;
  puts("C545D_RTSP_CONFLICT_SELFTEST,lower=1,upper=1,tie=1,span=1,unexplained=1,gap=1,ssrc=1,wrap=1");return TRUE;
}

/* Common decision path for live capture and deterministic fixtures.
 * Report the failed predicate without revealing absolute clock values. */
typedef enum {RES_OK,RES_META,RES_GROUP,RES_SR,RES_CONTINUITY,RES_COPY} ResolveResult;
static ResolveResult resolve_conflict(GstBuffer *b,VRefTrace *trace,SRAudit *sr,const PrevRef *prev,GstBuffer **out,guint *packets,gboolean *upper){
  NtpAudit meta;VRefRow row={0};RefGroup group;guint64 selected=0;
  if(!b||!out||*out||audit_ntp(b,&meta)!=RT_DOMAIN||meta.count!=2||
     meta.invalid||meta.caps_diff||meta.duration_diff||!meta.span)return RES_META;
  vref_read(b,&row);
  if(!group_evidence(trace,&row,&group))return RES_GROUP;
  if(!supported(sr,&group,row.lo,row.hi))return RES_SR;
  if(!choose_continuous(prev,&group,row.lo,row.hi,&selected))return RES_CONTINUITY;
  GstBuffer *copy=resolved_copy(b,selected);
  if(!copy)return RES_COPY;
  *out=copy;*packets=group.count;*upper=selected==row.hi;return RES_OK;
}
/* Exercise actual GstBuffer metadata/copy/retiming plus the same evidence
 * functions as the live bridge. Numeric packet/SR rows are injected,
 * not claimed to be live network observations. */
static gboolean conflict_integration_fixture(guint arm){
  gboolean ok=FALSE;
  VRefRow rows[3]={{0}};VRefTrace trace={0};SRAudit sr={0};
  g_mutex_init(&trace.lock);g_mutex_init(&sr.lock);
  trace.rows=rows;trace.n=2;trace.capacity=3;
  PrevRef prev={5,0xfffffff0u,10*GST_SECOND,TRUE};
  guint32 stamp=prev.stamp+6000u;
  guint64 expected=prev.ref+gst_util_uint64_scale(6000,GST_SECOND,90000);
  guint64 lo=arm==1?expected-175332:expected,hi=lo+175332;
  GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstCaps *other=gst_caps_new_simple("timestamp/x-ntp","host",G_TYPE_STRING,"fixture.invalid",NULL);
  GstBuffer *b=gst_buffer_new_allocate(NULL,64,NULL),*resolved=NULL,*mapped=NULL;
  guint packets=0;gboolean upper=FALSE;
  ResolveResult want=RES_OK,got=RES_META;
  if(!b||!caps||!other||gst_buffer_memset(b,0,0x5a,64)!=64)goto done;
  GST_BUFFER_PTS(b)=3*GST_SECOND+gst_util_uint64_scale(1,GST_SECOND,15);
  GST_BUFFER_DURATION(b)=gst_util_uint64_scale(1,GST_SECOND,15);
  /* Reverse metadata insertion order in the second positive fixture. */
  if(!gst_buffer_add_reference_timestamp_meta(b,caps,arm==1?hi:lo,GST_CLOCK_TIME_NONE)||
     !gst_buffer_add_reference_timestamp_meta(b,arm==8?other:caps,arm==1?lo:hi,GST_CLOCK_TIME_NONE))goto done;
  for(guint i=0;i<2;i++){
    rows[i].pts=GST_BUFFER_PTS(b);rows[i].lo=rows[i].hi=i?hi:lo;
    rows[i].observed=100+10*i;rows[i].ssrc=5;rows[i].stamp=stamp;
    rows[i].count=1;rows[i].seq=(guint16)(65535u+i);rows[i].marker=i==1;
    sr.rows[i]=(WireSR){5,stamp,i?hi:lo,90+10*i};
  }
  sr.n=2;
  switch(arm){
    case 0:case 1:break;
    case 2:rows[1].seq=1;want=RES_GROUP;break;
    case 3:rows[1].marker=0;want=RES_GROUP;break;
    case 4:rows[1].ssrc=6;want=RES_GROUP;break;
    case 5:rows[2]=rows[1];rows[2].pts+=1;trace.n=3;want=RES_GROUP;break;
    case 6:sr.rows[1].observed=111;want=RES_SR;break;
    case 7:sr.n=1;want=RES_SR;break;
    case 8:want=RES_META;break;
    case 9:prev.stamp--;want=RES_CONTINUITY;break;
    case 10:trace.dropped=1;want=RES_GROUP;break;
    case 11:sr.dropped=1;want=RES_SR;break;
    default:goto done;
  }
  got=resolve_conflict(b,&trace,&sr,&prev,&resolved,&packets,&upper);
  if(got!=want)goto done;
  NtpAudit audit;
  if(audit_ntp(b,&audit)!=RT_DOMAIN||audit.count!=2||audit.span!=175332)goto done;
  if(want!=RES_OK){ok=!resolved&&!packets&&!upper;goto done;}
  guint64 chosen=0;
  if(!resolved||packets!=2||upper!=(arm==1)||start_ref(resolved,&chosen)!=RT_OK||chosen!=expected||
     gst_buffer_peek_memory(b,0)!=gst_buffer_peek_memory(resolved,0)||
     GST_BUFFER_PTS(resolved)!=GST_BUFFER_PTS(b)||GST_BUFFER_DURATION(resolved)!=GST_BUFFER_DURATION(b))goto done;
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
  RtClock clock={0};guint64 refs[3]={prev.ref,prev.ref,prev.ref},runs[3]={3*GST_SECOND,3*GST_SECOND,3*GST_SECOND};
  guint64 first=0;
  if(rt_begin(&clock,1,refs,runs,TRUE)!=RT_OK||
     rt_map(&clock,0,1,&seg,runs[0],prev.ref,FALSE,&first)!=RT_OK||
     rt_buffer(&clock,0,1,&seg,resolved,&mapped)!=RT_OK||
     GST_BUFFER_PTS(mapped)!=runs[0]+gst_util_uint64_scale(6000,GST_SECOND,90000)||
     gst_buffer_peek_memory(b,0)!=gst_buffer_peek_memory(mapped,0))goto done;
  ok=TRUE;
done:
  printf("C545D_RTSP_CONFLICT_FIXTURE,arm=%u,expected=%u,actual=%u,pass=%d\n",arm,(guint)want,(guint)got,ok);
  gst_clear_buffer(&mapped);gst_clear_buffer(&resolved);gst_clear_buffer(&b);
  if(caps)gst_caps_unref(caps);if(other)gst_caps_unref(other);
  g_mutex_clear(&trace.lock);g_mutex_clear(&sr.lock);
  return ok;
}
static gboolean conflict_integration_selftest(void){
  gboolean ok=TRUE;for(guint i=0;i<12;i++)if(!conflict_integration_fixture(i))ok=FALSE;
  if(ok)puts("C545D_RTSP_CONFLICT_INTEGRATION_PASS,positive=2,negative=10,shared_payload=1,source_unchanged=1");
  return ok;
}

typedef struct {guint count,invalid;guint64 last,pts[550];} Census;
#include "c545d_reference_rtsp_mp4_ci.h"
typedef struct {guint64 peak,full_polls,wait_peak_ns;guint stalls;gint flow;} QueueAudit;
static void sink_handoff(GstElement *e,GstBuffer *b,GstPad *pad,gpointer user){
  (void)e;(void)pad;Census *s=user;
  guint64 pts=GST_BUFFER_PTS(b);
  if(!GST_CLOCK_TIME_IS_VALID(pts)||(s->count&&pts<=s->last))s->invalid++;
  if(s->count<G_N_ELEMENTS(s->pts))s->pts[s->count]=pts;else s->invalid++;
  s->last=pts;s->count++;
}
static GstPadProbeReturn mp4_handoff(GstPad *pad,GstPadProbeInfo *info,gpointer user){
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    sink_handoff(NULL,GST_PAD_PROBE_INFO_BUFFER(info),pad,user);
  return GST_PAD_PROBE_OK;
}
/* Single producer. Caller checks capacity before pulling or releasing a
 * batch row; this function rechecks it and never exceeds OUT_LIMIT. */
static gboolean push(GstAppSrc *src,GstBuffer *b,const GstSegment *seg,QueueAudit *a,guint64 origin){
  guint64 t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  guint64 level=gst_app_src_get_current_level_buffers(src);
  a->peak=MAX(a->peak,level);
  if(!GST_CLOCK_TIME_IS_VALID(t)||t<origin||level>=OUT_LIMIT){gst_buffer_unref(b);a->flow=-100;return FALSE;}
  b=gst_buffer_make_writable(b);
  if(!b){a->flow=-101;return FALSE;}
  GST_BUFFER_PTS(b)=t-origin;
  if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=t-origin;
  a->flow=gst_app_src_push_buffer(src,b);
  a->peak=MAX(a->peak,level+1);
  return a->flow==GST_FLOW_OK;
}
static gboolean room(GstAppSrc *src,QueueAudit *a,guint64 *since,gboolean *timeout){
  guint64 now=gst_util_get_timestamp(),level=gst_app_src_get_current_level_buffers(src);
  a->peak=MAX(a->peak,level);*timeout=FALSE;
  if(level<OUT_LIMIT){
    if(*since){a->wait_peak_ns=MAX(a->wait_peak_ns,now-*since);*since=0;}
    return TRUE;
  }
  a->full_polls++;
  if(!*since)*since=now;
  a->wait_peak_ns=MAX(a->wait_peak_ns,now-*since);
  if(now-*since>=GST_SECOND){a->stalls++;*timeout=TRUE;}
  return FALSE;
}
#define C545D_SPLIT_MAX 8u
typedef struct {
  GMutex lock;
  guint opens,closes,bad;
  guint64 opened[C545D_SPLIT_MAX],closed[C545D_SPLIT_MAX];
} SplitAudit;
static GstBusSyncReply split_observe(GstBus *bus,GstMessage *message,gpointer data){
  (void)bus;SplitAudit *a=data;
  if(GST_MESSAGE_TYPE(message)!=GST_MESSAGE_ELEMENT)return GST_BUS_PASS;
  const GstStructure *s=gst_message_get_structure(message);
  if(!s)return GST_BUS_PASS;
  gboolean opening=gst_structure_has_name(s,"splitmuxsink-fragment-opened");
  if(!opening&&!gst_structure_has_name(s,"splitmuxsink-fragment-closed"))return GST_BUS_PASS;
  guint64 t=GST_CLOCK_TIME_NONE;
  const gchar *location=gst_structure_get_string(s,"location");
  gchar *name=location?g_path_get_basename(location):NULL;
  g_mutex_lock(&a->lock);
  guint i=opening?a->opens:a->closes;
  gchar *expected=g_strdup_printf("segment-%03u.mp4",i);
  if(i>=C545D_SPLIT_MAX||!name||g_strcmp0(name,expected)||
     !gst_structure_get_uint64(s,"running-time",&t)||!GST_CLOCK_TIME_IS_VALID(t))a->bad++;
  else if(opening){a->opened[i]=t;a->opens++;}
  else{a->closed[i]=t;a->closes++;}
  g_free(expected);g_mutex_unlock(&a->lock);g_free(name);
  return GST_BUS_PASS;
}
static gboolean split_files(const gchar *dir,SplitAudit *a){
  gboolean ok=!a->bad&&a->opens>=4&&a->opens<=C545D_SPLIT_MAX&&a->opens==a->closes;
  guint count=0;
  for(guint i=0;i<a->opens&&i<C545D_SPLIT_MAX;i++){
    gchar *name=g_strdup_printf("segment-%03u.mp4",i),*path=g_build_filename(dir,name,NULL);
    GStatBuf st;gboolean present=g_file_test(path,G_FILE_TEST_IS_REGULAR)&&g_stat(path,&st)==0&&st.st_size>0;
    printf("C545D_SPLIT_FILE,index=%u,opened_ns=%llu,closed_ns=%llu,present=%d,bytes=%llu\n",
      i,(unsigned long long)a->opened[i],(unsigned long long)a->closed[i],present,(unsigned long long)(present?st.st_size:0));
    if(!present||a->closed[i]<a->opened[i]||(i&&a->opened[i]<=a->opened[i-1]))ok=FALSE;
    g_free(path);g_free(name);
  }
  GDir *d=g_dir_open(dir,0,NULL);
  if(!d)ok=FALSE;
  else{
    const gchar *name;
    while((name=g_dir_read_name(d))){
      if(++count>C545D_SPLIT_MAX){ok=FALSE;break;}
      gboolean known=FALSE;
      for(guint i=0;i<a->opens&&i<C545D_SPLIT_MAX;i++){
        gchar *expected=g_strdup_printf("segment-%03u.mp4",i);
        if(!g_strcmp0(name,expected))known=TRUE;
        g_free(expected);
      }
      if(!known)ok=FALSE;
    }
    g_dir_close(d);
  }
  ok=ok&&count==a->opens;
  printf("C545D_SPLIT_CENSUS,complete=%d,opened=%u,closed=%u,files=%u,bad=%u\n",ok,a->opens,a->closes,count,a->bad);
  return ok;
}
/* Hosted-only lifecycle census. GWeakRef does not keep objects alive.
 * Fixed set of explicitly owned pipeline/bus/element/pad objects; not an
 * exhaustive leak census. Resource measurements are observations, not a
 * slope qualification. The same receiver process supplies both epochs. */
#define LIFE_MAX 16u
typedef struct { GWeakRef refs[LIFE_MAX]; const gchar *labels[LIFE_MAX]; guint n; } LifeAudit;
static void life_watch(LifeAudit *a,GObject *obj,const gchar *label){
  if(!obj||a->n>=LIFE_MAX)return;
  guint i=a->n++;
  a->labels[i]=label;g_weak_ref_init(&a->refs[i],obj);
}
static guint life_alive(LifeAudit *a,gboolean report,guint64 generation){
  guint n=0;
  for(guint i=0;i<a->n;i++){
    GObject *obj=g_weak_ref_get(&a->refs[i]);
    if(obj){
      n++;
      if(report)printf("C545D_LIFECYCLE_RESIDUAL,generation=%llu,object=%s\n",(unsigned long long)generation,a->labels[i]);
      g_object_unref(obj);
    }
  }
  return n;
}
static void life_clear(LifeAudit *a){
  for(guint i=0;i<a->n;i++)g_weak_ref_clear(&a->refs[i]);
}
/* Diagnostic-only snapshots. Do NOT use get-live-objects: its returned
 * structure takes ownership of live references, unsuitable while the
 * process must continue. log-live-objects is observational. */
static gboolean tracer_snapshot(guint64 generation,const gchar *phase){
  if(g_strcmp0(g_getenv("C545D_CI_RECONNECT_TRACER"),"1"))return TRUE;
  GList *tracers=gst_tracing_get_active_tracers();
  GstTracer *chosen=NULL;guint matches=0;
  for(GList *l=tracers;l;l=l->next){
    GstTracer *t=l->data;
    if(g_signal_lookup("log-live-objects",G_OBJECT_TYPE(t))){
      chosen=t;matches++;
    }
  }
  if(matches!=1){g_list_free_full(tracers,(GDestroyNotify)gst_object_unref);return FALSE;}
  fprintf(stderr,"C545D_TRACER_BEGIN,generation=%llu,phase=%s\n",(unsigned long long)generation,phase);fflush(stderr);
  g_signal_emit_by_name(chosen,"log-live-objects");
  fprintf(stderr,"C545D_TRACER_END,generation=%llu,phase=%s\n",(unsigned long long)generation,phase);fflush(stderr);
  g_list_free_full(tracers,(GDestroyNotify)gst_object_unref);
  return TRUE;
}
/* Positive control before any RTSP pipeline: own exactly one buffer
 * and one pad, observe both while held, then release our own references.
 * Never transfer ownership through get-live-objects. */
static gboolean tracer_positive_control(void){
  if(g_strcmp0(g_getenv("C545D_CI_RECONNECT_TRACER"),"1"))return TRUE;
  if(!tracer_snapshot(0,"baseline"))return FALSE;
  GstBuffer *buffer=gst_buffer_new();
  GstPad *pad=gst_pad_new("ci-tracer-control",GST_PAD_SRC);
  gboolean ok=buffer&&pad;
  if(ok)ok=tracer_snapshot(0,"held");
  if(buffer)gst_buffer_unref(buffer);
  if(pad)gst_object_unref(pad);
  if(!tracer_snapshot(0,"released"))ok=FALSE;
  printf("C545D_TRACER_CONTROL_NATIVE,complete=%d\n",ok);fflush(stdout);
  return ok;
}
/* Separate hosted diagnostic; reuse the established HeapWalk semantics.
 * Fixed arrays, no allocation or logging under heap lock, never compact.
 * Region commit is OPTIONAL and excludes some large-block regions.
 * VirtualQuery totals describe address-space pages, not ownership of BUSY
 * blocks or an exact decomposition of PrivateUsage. */
static gboolean heap_snapshot(guint64 generation,const gchar *phase){
  if(g_strcmp0(g_getenv("C545D_CI_RECONNECT_HEAP"),"1"))return TRUE;
#ifdef _WIN32
  HANDLE heaps[256],after[256];
  DWORD n=GetProcessHeaps(G_N_ELEMENTS(heaps),heaps),errors=0,unknown=0,regions=0;
  guint64 busy=0,blocks=0,overhead=0,region_commit=0,free_bytes=0,entries=0;
  guint64 bins[6]={0},bin_bytes[6]={0};
  guint64 begin=gst_util_get_timestamp();
  if(!n||n>G_N_ELEMENTS(heaps))return FALSE;
  for(DWORD i=0;i<n;i++){
    PROCESS_HEAP_ENTRY e={0};
    if(!HeapLock(heaps[i])){errors++;continue;}
    for(;;){
      if(!HeapWalk(heaps[i],&e)){
        if(GetLastError()!=ERROR_NO_MORE_ITEMS)errors++;
        break;
      }
      if(++entries>2000000){errors++;break;}
      if(e.wFlags&PROCESS_HEAP_REGION){
        regions++;
        if(e.Region.dwCommittedSize)region_commit+=e.Region.dwCommittedSize;else unknown++;
      }else if(e.wFlags&PROCESS_HEAP_ENTRY_BUSY){
        guint64 size=e.cbData;
        guint k=size<=64?0:size<=256?1:size<=1024?2:size<=4096?3:size<=65536?4:5;
        busy+=size;blocks++;overhead+=e.cbOverhead;bins[k]++;bin_bytes[k]+=size;
      }else if(!(e.wFlags&PROCESS_HEAP_UNCOMMITTED_RANGE))free_bytes+=e.cbData;
    }
    if(!HeapUnlock(heaps[i]))errors++;
    if(entries>2000000)break;
  }
  DWORD n2=GetProcessHeaps(G_N_ELEMENTS(after),after);
  gboolean stable=n2==n;
  if(stable)for(DWORD i=0;i<n;i++){
    gboolean found=FALSE;
    for(DWORD j=0;j<n2;j++)if(heaps[i]==after[j])found=TRUE;
    if(!found)stable=FALSE;
  }
  SYSTEM_INFO si;GetSystemInfo(&si);
  guintptr pos=(guintptr)si.lpMinimumApplicationAddress,limit=(guintptr)si.lpMaximumApplicationAddress;
  guint64 private_commit=0,private_reserve=0,mapped_commit=0,image_commit=0,other_commit=0;
  guint vm_rows=0,vm_errors=0;
  while(pos<=limit){
    MEMORY_BASIC_INFORMATION m;
    if(++vm_rows>200000||!VirtualQuery((LPCVOID)pos,&m,sizeof(m))){vm_errors++;break;}
    guintptr base=(guintptr)m.BaseAddress;
    if(!m.RegionSize||m.RegionSize>G_MAXSIZE-base||base+m.RegionSize<=pos){vm_errors++;break;}
    if(m.State==MEM_COMMIT){
      if(m.Type==MEM_PRIVATE)private_commit+=m.RegionSize;
      else if(m.Type==MEM_MAPPED)mapped_commit+=m.RegionSize;
      else if(m.Type==MEM_IMAGE)image_commit+=m.RegionSize;
      else other_commit+=m.RegionSize;
    }else if(m.State==MEM_RESERVE&&m.Type==MEM_PRIVATE)private_reserve+=m.RegionSize;
    pos=base+m.RegionSize;
  }
  printf("C545D_HEAP_SNAPSHOT,generation=%llu,phase=%s,heaps=%lu,stable=%d,errors=%lu,entries=%llu,busy_blocks=%llu,busy_bytes=%llu,busy_overhead=%llu,free_bytes=%llu,regions=%u,unknown_regions=%u,reported_region_commit=%llu,private_commit=%llu,private_reserve=%llu,mapped_commit=%llu,image_commit=%llu,other_commit=%llu,vm_errors=%u,elapsed_ns=%llu\n",
    (unsigned long long)generation,phase,(unsigned long)n,stable,(unsigned long)errors,(unsigned long long)entries,
    (unsigned long long)blocks,(unsigned long long)busy,(unsigned long long)overhead,(unsigned long long)free_bytes,
    regions,unknown,(unsigned long long)region_commit,(unsigned long long)private_commit,(unsigned long long)private_reserve,
    (unsigned long long)mapped_commit,(unsigned long long)image_commit,(unsigned long long)other_commit,vm_errors,
    (unsigned long long)(gst_util_get_timestamp()-begin));
  for(guint k=0;k<6;k++)printf("C545D_HEAP_BIN,generation=%llu,phase=%s,bin=%u,blocks=%llu,bytes=%llu\n",
    (unsigned long long)generation,phase,k,(unsigned long long)bins[k],(unsigned long long)bin_bytes[k]);
  return !errors&&stable&&!vm_errors;
#else
  (void)generation;(void)phase;return FALSE;
#endif
}
static gboolean resource_sample(guint64 generation,const gchar *phase){
#ifdef _WIN32
  HANDLE proc=GetCurrentProcess();PROCESS_MEMORY_COUNTERS_EX m={0};
  DWORD handles=0;FILETIME create,exit,kernel,user;
  m.cb=sizeof(m);
  BOOL valid=K32GetProcessMemoryInfo(proc,(PROCESS_MEMORY_COUNTERS *)&m,sizeof(m))&&
    GetProcessHandleCount(proc,&handles)&&GetProcessTimes(proc,&create,&exit,&kernel,&user);
  if(!valid){
    printf("C545D_LIFECYCLE_RESOURCE,generation=%llu,phase=%s,valid=0,error=%lu\n",
      (unsigned long long)generation,phase,(unsigned long)GetLastError());return FALSE;
  }
  ULARGE_INTEGER k,u;k.LowPart=kernel.dwLowDateTime;k.HighPart=kernel.dwHighDateTime;
  u.LowPart=user.dwLowDateTime;u.HighPart=user.dwHighDateTime;
  printf("C545D_LIFECYCLE_RESOURCE,generation=%llu,phase=%s,valid=1,private_bytes=%llu,working_set_bytes=%llu,handles=%lu,cpu_100ns=%llu,wall_ns=%llu\n",
    (unsigned long long)generation,phase,(unsigned long long)m.PrivateUsage,
    (unsigned long long)m.WorkingSetSize,(unsigned long)handles,
    (unsigned long long)(k.QuadPart+u.QuadPart),(unsigned long long)gst_util_get_timestamp());
  return TRUE;
#else
  (void)generation;(void)phase;return FALSE;
#endif
}
static gboolean run(const gchar *mp4_path,gboolean split_mode,guint64 generation,gboolean expect_fault){
  gboolean armed=FALSE,partial_ok=FALSE;
  gboolean lifecycle=g_getenv("C545D_CI_RECONNECT_READY")!=NULL,life_valid=TRUE;
  LifeAudit life={0};
  if(lifecycle){life_valid=resource_sample(generation,"before");
    if(!tracer_snapshot(generation,"before"))life_valid=FALSE;
    if(!heap_snapshot(generation,"before"))life_valid=FALSE;
  }
  gboolean ok=FALSE,active=FALSE;GError *err=NULL;
  GstElement *in=NULL,*out=NULL,*sink[3]={NULL},*src[3]={NULL},*dst[3]={NULL};
  GstBus *ib=NULL,*ob=NULL;GstMessage *msg=NULL;
  GstSample *sample=NULL;GstBuffer *mapped=NULL,*normalized=NULL,*resolved=NULL;
  GstSegment output_seg;gst_segment_init(&output_seg,GST_FORMAT_TIME);
  GstElement *depay=NULL;GstPad *apad=NULL;gulong token=0;
  AudioEvidence audio={0};g_mutex_init(&audio.lock);
  guint video_last[2]={0};guint64 pts_delta[3]={0},last_pts[3]={0};guint pts_reverse[3]={0};
  GstSegment segments[3];gboolean have_seg[3]={FALSE,FALSE,FALSE};
  StartGate gate={0};StartBatch batch={0};RtClock clock={0};Census census[3]={{0}};
  guint received[3]={0},sent[3]={0},valid[3]={0},first_ref[3]={0},peak[3]={0};
  guint inferred=0,reason=0,failed_track=3,failed_stage=0;
  guint64 peak_bytes=0,output_origin=0;
  SplitAudit split_audit={0};g_mutex_init(&split_audit.lock);
  QueueAudit qa[3]={{0}};guint64 full_since[3]={0};
  guint cursor[3]={0};gboolean draining=FALSE;
  guint duplicate_rows[3]={0},duplicate_extra[3]={0},max_meta[3]={0};
  SRAudit sr={0};g_mutex_init(&sr.lock);
  PrevRef prev[2]={0};guint resolved_count[2]={0};
  VRefTrace vt[2][4]={0};VRefRow conflict={0};guint conflict_track=3;
  for(guint k=0;k<2;k++)for(guint j=0;j<4;j++)g_mutex_init(&vt[k][j].lock);
  in=gst_parse_launch(
    "rtspsrc name=w location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay name=vd0 ! h264parse name=vp0 ! avdec_h264 name=vc0 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720 ! appsink name=v0 sync=false async=false max-buffers=8 drop=false "
    "w. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay2 name=ap ! alawdec ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! appsink name=a sync=false async=false max-buffers=8 drop=false "
    "rtspsrc name=t location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay name=vd1 ! h264parse name=vp1 ! avdec_h264 name=vc1 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720 ! appsink name=v1 sync=false async=false max-buffers=8 drop=false "
    "t. ! application/x-rtp,media=audio,encoding-name=PCMA ! fakesink sync=false async=false",&err);
  if(!in||err){failed_stage=1;goto done;}
  if(mp4_path){
    const gchar *mux=split_mode?
      "splitmuxsink name=mux max-size-time=6000000000 max-size-bytes=0 async-finalize=false send-keyframe-requests=true ":
      "mp4mux name=mux ! filesink name=output sync=false ";
    const gchar *video_pad=split_mode?"mux.video":"mux.video_0";
    gchar *pipeline=g_strdup_printf("%s"

      "compositor name=m sink_0::xpos=0 sink_1::xpos=1280 ! video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! video/x-h264,profile=high ! h264parse ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! %s "
      "appsrc name=o0 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! identity name=d0 ! videorate name=rate0 ! m.sink_0 "
      "appsrc name=o1 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! identity name=d1 ! videorate name=rate1 ! m.sink_1 "
      "appsrc name=o2 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! identity name=d2 ! audioresample ! audio/x-raw,rate=48000,channels=1 ! audioconvert ! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=8000000000 ! mux.audio_0",mux,video_pad);
    out=gst_parse_launch(pipeline,&err);g_free(pipeline);
    if(!out||err){failed_stage=2;goto done;}
    GstElement *file=gst_bin_get_by_name(GST_BIN(out),split_mode?"mux":"output");
    if(!file){failed_stage=2;goto done;}
    gchar *location=split_mode?g_build_filename(mp4_path,"segment-%03d.mp4",NULL):g_strdup(mp4_path);
    g_object_set(file,"location",location,NULL);g_free(location);gst_object_unref(file);
  }else out=gst_parse_launch(
    "appsrc name=o0 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! fakesink name=d0 signal-handoffs=true sync=false async=false "
    "appsrc name=o1 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! fakesink name=d1 signal-handoffs=true sync=false async=false "
    "appsrc name=o2 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! fakesink name=d2 signal-handoffs=true sync=false async=false",&err);
  if(!out||err){failed_stage=2;goto done;}
  const gchar *names[]={"v0","v1","a"},*onames[]={"o0","o1","o2"},*dnames[]={"d0","d1","d2"};
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);
    src[k]=gst_bin_get_by_name(GST_BIN(out),onames[k]);
    dst[k]=gst_bin_get_by_name(GST_BIN(out),dnames[k]);
    if(!sink[k]||!src[k]||!dst[k]){failed_stage=3;goto done;}
    if(mp4_path){
      GstPad *p=gst_element_get_static_pad(dst[k],"sink");
      if(!p){failed_stage=3;goto done;}
      gulong hook=gst_pad_add_probe(p,GST_PAD_PROBE_TYPE_BUFFER,mp4_handoff,&census[k],NULL);
      gst_object_unref(p);
      if(!hook){failed_stage=3;goto done;}
    }else g_signal_connect(dst[k],"handoff",G_CALLBACK(sink_handoff),&census[k]);
  }
  depay=gst_bin_get_by_name(GST_BIN(in),"ap");
  if(!depay){failed_stage=19;goto done;}
  apad=gst_element_get_static_pad(depay,"sink");
  if(!apad){failed_stage=19;goto done;}
  token=gst_pad_add_probe(apad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,audio_probe,&audio,NULL);
  if(!token){failed_stage=19;goto done;}
  const gchar *trace_names[2][4]={{"vd0","vd0","vp0","vc0"},{"vd1","vd1","vp1","vc1"}};
  for(guint k=0;k<2;k++)for(guint j=0;j<4;j++)
    if(!vref_attach(&vt[k][j],in,trace_names[k][j],j)){failed_stage=24;failed_track=k;goto done;}
  g_signal_connect(in,"deep-element-added",G_CALLBACK(sr_element),&sr);
  ib=gst_element_get_bus(in);ob=gst_element_get_bus(out);
  if(split_mode&&ob)gst_bus_set_sync_handler(ob,split_observe,&split_audit,NULL);
  if(lifecycle){
    life_watch(&life,G_OBJECT(in),"input_pipeline");life_watch(&life,G_OBJECT(out),"output_pipeline");
    life_watch(&life,G_OBJECT(ib),"input_bus");life_watch(&life,G_OBJECT(ob),"output_bus");
    life_watch(&life,G_OBJECT(depay),"audio_depay");life_watch(&life,G_OBJECT(apad),"audio_depay_pad");
    for(guint k=0;k<3;k++){
      life_watch(&life,G_OBJECT(sink[k]),names[k]);
      life_watch(&life,G_OBJECT(src[k]),onames[k]);
      life_watch(&life,G_OBJECT(dst[k]),dnames[k]);
    }
  }
  if(!ib||!ob||gst_element_set_state(out,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE||
     gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE){failed_stage=4;goto done;}
  guint64 wall=gst_util_get_timestamp(),start=GST_CLOCK_TIME_NONE;
  while(gst_util_get_timestamp()-wall<40*GST_SECOND){
    gboolean progress=FALSE,all_eos=TRUE;
    msg=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR);
    if(msg){failed_stage=5;goto done;}
    msg=gst_bus_pop_filtered(ob,GST_MESSAGE_ERROR);
    if(msg){failed_stage=6;goto done;}
    for(guint k=0;k<3;k++){
      if(!gst_app_sink_is_eos(GST_APP_SINK(sink[k])))all_eos=FALSE;
      if(active){
        gboolean timeout=FALSE;
        if(!room(GST_APP_SRC(src[k]),&qa[k],&full_since[k],&timeout)){
          if(timeout){failed_stage=23;failed_track=k;goto done;}
          all_eos=FALSE;continue;
        }
      }
      if(draining){all_eos=FALSE;continue;}
      sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
      if(!sample)continue;
      progress=TRUE;failed_track=k;received[k]++;
      GstBuffer *b=gst_sample_get_buffer(sample);
      const GstSegment *seg=gst_sample_get_segment(sample);
      if(!b||!seg){failed_stage=7;goto done;}
      guint64 pts=GST_BUFFER_PTS(b);
      if(received[k]>1&&GST_CLOCK_TIME_IS_VALID(pts)&&GST_CLOCK_TIME_IS_VALID(last_pts[k])){
        if(pts<=last_pts[k])pts_reverse[k]++;
        else pts_delta[k]=MAX(pts_delta[k],rt_distance(pts-last_pts[k],k==2?40*GST_MSECOND:GST_SECOND/15));
      }
      last_pts[k]=pts;
      if(k<2?!video_verify(sample,k,received[k]-1,&video_last[k]):!audio_verify(&audio,b)){failed_stage=20;goto done;}
      NtpAudit meta;RtResult rc=audit_ntp(b,&meta);
      max_meta[k]=MAX(max_meta[k],meta.count);
      if(rc!=RT_OK){
        printf("C545D_RTSP_BRIDGE_META_CONFLICT,track=%u,index=%u,count=%u,invalid=%u,caps_diff=%u,duration_diff=%u,span_ns=%llu\n",
          k,received[k],meta.count,meta.invalid,meta.caps_diff,meta.duration_diff,(unsigned long long)meta.span);
        if(k<2){conflict_track=k;vref_read(b,&conflict);}
        guint packets=0;gboolean upper=FALSE;
        ResolveResult decision=k<2&&active?resolve_conflict(b,&vt[k][0],&sr,&prev[k],&resolved,&packets,&upper):RES_META;
        if(decision!=RES_OK){
          printf("C545D_RTSP_CONFLICT_REJECT,track=%u,index=%u,predicate=%u\n",k,received[k],(guint)decision);
          failed_stage=8;reason=rc;goto done;
        }
        printf("C545D_RTSP_CONFLICT_RESOLVED,track=%u,index=%u,packets=%u,selected_upper=%u,span_ns=%llu\n",k,received[k],packets,(guint)upper,(unsigned long long)meta.span);
        resolved_count[k]++;b=resolved;
        if(audit_ntp(b,&meta)!=RT_OK){failed_stage=27;goto done;}
      }
      if(k<2){
        VRefRow row={0};vref_read(b,&row);RefGroup group={0};
        /* For a resolved AU the original two endpoints are still in RTP.
         * Use the saved conflict key, not the canonicalized single value. */
        const VRefRow *evidence=resolved?&conflict:&row;
        prev[k].valid=meta.count>0&&group_evidence(&vt[k][0],evidence,&group);
        if(prev[k].valid){prev[k].ssrc=group.ssrc;prev[k].stamp=group.stamp;prev[k].ref=row.lo;}
      }
      if(meta.count>1){duplicate_rows[k]++;duplicate_extra[k]+=meta.count-1;}
      if(meta.count){valid[k]++;if(!first_ref[k])first_ref[k]=received[k];}
      if(!GST_CLOCK_TIME_IS_VALID(start)){start=gst_util_get_timestamp();start_init(&gate,generation,start);}
      if(have_seg[k]&&(seg->start!=segments[k].start||seg->stop!=segments[k].stop||seg->base!=segments[k].base||
         seg->offset!=segments[k].offset||seg->time!=segments[k].time||seg->rate!=segments[k].rate||
         seg->applied_rate!=segments[k].applied_rate)){failed_stage=10;goto done;}
      if(!have_seg[k]){
        segments[k]=*seg;have_seg[k]=TRUE;
        printf("C545D_RTSP_BRIDGE_SEGMENT,track=%u,start=%llu,base=%llu,offset=%llu,stop=%llu\n",k,
          (unsigned long long)seg->start,(unsigned long long)seg->base,(unsigned long long)seg->offset,(unsigned long long)seg->stop);
      }
      rc=normalize_raw(seg,b,&normalized);
      if(rc!=RT_OK){failed_stage=22;reason=rc;goto done;}
      if(!active){
        rc=start_add_checked(&gate,k,generation,gst_util_get_timestamp(),&output_seg,normalized,TRUE);
        if(rc!=RT_OK){failed_stage=9;reason=rc;goto done;}
        peak[k]=MAX(peak[k],gate.n[k]);peak_bytes=MAX(peak_bytes,gate.bytes);
      }else{
        rc=rt_buffer(&clock,k,generation,&output_seg,normalized,&mapped);
        if(rc!=RT_OK){failed_stage=11;reason=rc;goto done;}
        GstBuffer *take=mapped;mapped=NULL;
        if(!push(GST_APP_SRC(src[k]),take,&output_seg,&qa[k],output_origin)){failed_stage=12;goto done;}sent[k]++;
      }
      gst_clear_buffer(&normalized);gst_clear_buffer(&resolved);gst_sample_unref(sample);sample=NULL;
    }
    if(!active&&GST_CLOCK_TIME_IS_VALID(start)){
      /* Only the known shared synthetic server is trusted. Continuity
       * remains provisional and must pass existing startup guards. */
      RtResult rc=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);
      if(rc==RT_OK){
        inferred=batch.inferred;
        if(generation>1){
          RtClock saved=clock;guint64 stale=GST_CLOCK_TIME_NONE;
          if(rt_map(&clock,0,generation-1,&output_seg,0,0,FALSE,&stale)!=RT_DISCONT||
             memcmp(&saved,&clock,sizeof(clock))||stale!=GST_CLOCK_TIME_NONE){failed_stage=33;goto done;}
          printf("C545D_RECONNECT_STALE_REJECT,generation=%llu,old_generation_rejected=1\n",(unsigned long long)generation);
        }
        if(mp4_path){
          /* All three corrected first buffers are known before any push.
           * Rebase ONCE to the earliest actual media time; never align the
           * three starts separately. No inserted startup silence or frames. */
          guint64 first[3];
          for(guint k=0;k<3;k++){
            if(!batch.n[k]||!batch.buf[k][0]){failed_stage=30;failed_track=k;goto done;}
            first[k]=gst_segment_to_running_time(&output_seg,GST_FORMAT_TIME,GST_BUFFER_PTS(batch.buf[k][0]));
            if(!GST_CLOCK_TIME_IS_VALID(first[k])){failed_stage=30;failed_track=k;goto done;}
          }
          output_origin=MIN(first[0],MIN(first[1],first[2]));
          printf("C545D_RTSP_MP4_ORIGIN,origin_ns=%llu,left_ns=%llu,right_ns=%llu,audio_ns=%llu\n",
            (unsigned long long)output_origin,(unsigned long long)first[0],(unsigned long long)first[1],(unsigned long long)first[2]);
        }
        active=TRUE;draining=TRUE;
        if(lifecycle&&!resource_sample(generation,"active"))life_valid=FALSE;
        printf("C545D_RTSP_BRIDGE_ACTIVE,inferred=%u,wait_ns=%llu,held_bytes=%llu\n",inferred,(unsigned long long)(gst_util_get_timestamp()-start),(unsigned long long)peak_bytes);
      }else if(rc!=RT_WAIT){
        for(guint k=0;k<3;k++){
          guint i=0;while(i<gate.n[k]&&!GST_CLOCK_TIME_IS_VALID(gate.rows[k][i].ref))i++;
          printf("C545D_RTSP_BRIDGE_ANCHOR,track=%u,rows=%u,first_ref_index=%u,first_run=%llu,anchor_run=%llu\n",k,gate.n[k],i,
            (unsigned long long)(gate.n[k]?gate.rows[k][0].run:GST_CLOCK_TIME_NONE),
            (unsigned long long)(i<gate.n[k]?gate.rows[k][i].run:GST_CLOCK_TIME_NONE));
        }
        failed_stage=14;reason=rc;goto done;
      }
    }
    if(draining){
      gboolean pending=FALSE;
      for(guint k=0;k<3;k++){
        if(cursor[k]>=batch.n[k])continue;
        gboolean timeout=FALSE;
        if(room(GST_APP_SRC(src[k]),&qa[k],&full_since[k],&timeout)){
          guint j=cursor[k]++;
          GstBuffer *take=batch.buf[k][j];batch.buf[k][j]=NULL;
          if(!push(GST_APP_SRC(src[k]),take,&output_seg,&qa[k],output_origin)){failed_stage=13;failed_track=k;goto done;}
          sent[k]++;progress=TRUE;
        }else if(timeout){failed_stage=23;failed_track=k;goto done;}
        if(cursor[k]<batch.n[k])pending=TRUE;
      }
      if(!pending){start_batch_clear(&batch);draining=FALSE;}
      all_eos=FALSE;
    }
    if(expect_fault&&!armed&&active&&!draining&&sent[0]>=12&&sent[1]>=12&&sent[2]>=12){
      armed=TRUE;
      printf("C545D_RECONNECT_ARMED,generation=%llu,left=%u,right=%u,audio=%u\n",
        (unsigned long long)generation,sent[0],sent[1],sent[2]);fflush(stdout);
    }
    if(all_eos&&!progress)break;
    if(!progress)g_usleep(1000);
  }
  if(!active||draining){failed_stage=15;goto done;}
  for(guint k=0;k<3;k++){
    if(!gst_app_sink_is_eos(GST_APP_SINK(sink[k]))||gst_app_src_end_of_stream(GST_APP_SRC(src[k]))!=GST_FLOW_OK){failed_stage=16;failed_track=k;goto done;}
  }
  msg=gst_bus_timed_pop_filtered(ob,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS){failed_stage=17;goto done;}
  for(guint k=0;k<3;k++)if(received[k]!=(k==2?550u:330u)||sent[k]!=received[k]||census[k].count!=sent[k]||census[k].invalid){failed_stage=18;failed_track=k;goto done;}
  g_mutex_lock(&audio.lock);gboolean audio_complete=audio.n==550&&audio.used==550&&!audio.bad;g_mutex_unlock(&audio.lock);
  if(!audio_complete){failed_stage=21;goto done;}
  for(guint k=0;k<2;k++)for(guint j=0;j<4;j++){
    VRefTrace *t=&vt[k][j];g_mutex_lock(&t->lock);
    gboolean complete=t->n>0&&!t->dropped&&!t->bad;
    g_mutex_unlock(&t->lock);
    if(!complete){failed_stage=25;failed_track=k;goto done;}
  }
  g_mutex_lock(&sr.lock);
  gboolean sr_complete=sr.n>0&&sr.pads>0&&!sr.dropped&&!sr.bad;
  g_mutex_unlock(&sr.lock);
  if(!sr_complete){failed_stage=26;goto done;}
  if(mp4_path){
    if(MIN(census[0].pts[0],MIN(census[1].pts[0],census[2].pts[0]))!=0){failed_stage=30;goto done;}
    /* Capture counters before NULL resets them. Never infer duplicated
     * content from the counter alone: the decoder barcode is independent. */
    const gchar *rate_names[]={"rate0","rate1"};
    for(guint k=0;k<2;k++){
      GstElement *rate=gst_bin_get_by_name(GST_BIN(out),rate_names[k]);
      if(!rate){failed_stage=29;failed_track=k;goto done;}
      guint64 input=0,output=0,duplicate=0,drop=0;
      g_object_get(rate,"in",&input,"out",&output,"duplicate",&duplicate,"drop",&drop,NULL);
      printf("C545D_RTSP_MP4_RATE,track=%u,in=%llu,out=%llu,duplicate=%llu,drop=%llu\n",k,
        (unsigned long long)input,(unsigned long long)output,(unsigned long long)duplicate,(unsigned long long)drop);
      gst_object_unref(rate);
    }
    /* EOS above is mandatory before closing and decoding the completed file. */
    gst_element_set_state(out,GST_STATE_NULL);
    if(split_mode&&!split_files(mp4_path,&split_audit)){failed_stage=31;goto done;}
    if(!mp4_roundtrip(mp4_path,census,split_mode,FALSE)){failed_stage=28;goto done;}
    if(split_mode&&!mp4_standalone(mp4_path,census,split_audit.opens,split_audit.opened,split_audit.closed)){failed_stage=32;goto done;}
  }
  ok=TRUE;
done:
  /* On an armed input error, stop accepting input, but do not set the
   * independent output pipeline NULL before its queued buffers and mux EOS.
   * Only already submitted data is promised; no concealment of network loss. */
  if(expect_fault&&mp4_path&&armed&&active&&!draining&&failed_stage==5){
    gboolean valid=TRUE,eos=FALSE;
    if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)valid=FALSE;
    if(msg){gst_message_unref(msg);msg=NULL;}
    for(guint k=0;k<3;k++){
      if(sent[k]!=received[k]||sent[k]<12||gst_app_src_end_of_stream(GST_APP_SRC(src[k]))!=GST_FLOW_OK)valid=FALSE;
    }
    msg=gst_bus_timed_pop_filtered(ob,10*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    eos=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS;
    if(!eos)valid=FALSE;
    for(guint k=0;k<3;k++)if(census[k].count!=sent[k]||census[k].invalid)valid=FALSE;
    printf("C545D_RECONNECT_PARTIAL_EOS,complete=%d,eos=%d,left_sent=%u,right_sent=%u,audio_sent=%u,left_mux_input=%u,right_mux_input=%u,audio_mux_input=%u\n",
      valid,eos,sent[0],sent[1],sent[2],census[0].count,census[1].count,census[2].count);
    if(gst_element_set_state(out,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)valid=FALSE;
    if(valid)partial_ok=mp4_roundtrip(mp4_path,census,FALSE,TRUE);
  }
  if(sample)gst_sample_unref(sample);gst_clear_buffer(&mapped);gst_clear_buffer(&normalized);gst_clear_buffer(&resolved);start_batch_clear(&batch);start_clear(&gate);
  if(in)gst_element_set_state(in,GST_STATE_NULL);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  printf("C545D_RTSP_SR_CENSUS,rows=%u,pads=%u,dropped=%u,bad=%u\n",sr.n,sr.pads,sr.dropped,sr.bad);
  for(guint k=0;k<2;k++)sr_compare(&sr,&vt[k][0],k,conflict_track==k?&conflict:NULL);
  for(guint k=0;k<2;k++)for(guint j=0;j<4;j++){
    vref_report(&vt[k][j],k,j,conflict_track==k?&conflict:NULL);
    vref_clear(&vt[k][j]);
  }
  if(token)gst_pad_remove_probe(apad,token);
  if(apad)gst_object_unref(apad);if(depay)gst_object_unref(depay);
  printf("C545D_RTSP_BRIDGE_EVIDENCE,rtp_rows=%u,matched=%u,bad=%u,video_last_left=%u,video_last_right=%u\n",audio.n,audio.used,audio.bad,video_last[0],video_last[1]);
  g_mutex_clear(&audio.lock);
  printf("C545D_RTSP_CONFLICT_CENSUS,left=%u,right=%u\n",resolved_count[0],resolved_count[1]);
  for(guint k=0;k<3;k++){
    for(guint i=0;i<MIN(census[k].count,(guint)G_N_ELEMENTS(census[k].pts));i++)
      printf("C545D_TRUTH_OUTPUT,track=%u,index=%u,pts_ns=%llu\n",k,i,(unsigned long long)census[k].pts[i]);
    printf("C545D_RTSP_BRIDGE_TRACK,track=%u,received=%u,valid=%u,first_ref=%u,sent=%u,output=%u,invalid=%u,peak_held=%u\n",k,received[k],valid[k],first_ref[k],sent[k],census[k].count,census[k].invalid,peak[k]);
    printf("C545D_RTSP_BRIDGE_META,track=%u,duplicate_rows=%u,extra_copies=%u,max_count=%u\n",k,duplicate_rows[k],duplicate_extra[k],max_meta[k]);
    printf("C545D_RTSP_BRIDGE_PTS,track=%u,interval_peak_ns=%llu,nonincreasing=%u\n",k,(unsigned long long)pts_delta[k],pts_reverse[k]);
    printf("C545D_RTSP_BRIDGE_QUEUE,track=%u,peak_bound=%llu,full_polls=%llu,wait_peak_ns=%llu,stalls=%u,last_flow=%d\n",k,
      (unsigned long long)qa[k].peak,(unsigned long long)qa[k].full_polls,(unsigned long long)qa[k].wait_peak_ns,qa[k].stalls,qa[k].flow);
    if(sink[k])gst_object_unref(sink[k]);if(src[k])gst_object_unref(src[k]);if(dst[k])gst_object_unref(dst[k]);
  }
  printf("C545D_RTSP_BRIDGE_RESULT,complete=%d,active=%d,stage=%u,reason=%u,track=%u,peak_held_bytes=%llu,production_qualification_implied=0\n",ok,active,failed_stage,reason,failed_track,(unsigned long long)peak_bytes);
  if(split_mode&&ob)gst_bus_set_sync_handler(ob,NULL,NULL,NULL);
  g_mutex_clear(&split_audit.lock);
  if(msg)gst_message_unref(msg);if(ib)gst_object_unref(ib);if(ob)gst_object_unref(ob);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);if(err)g_error_free(err);
  g_mutex_clear(&sr.lock);
  if(lifecycle){
    guint immediate=life_alive(&life,FALSE,generation);
    if(!resource_sample(generation,"after_unref"))life_valid=FALSE;
    g_usleep(250000);
    if(!resource_sample(generation,"settle_250ms"))life_valid=FALSE;
    g_usleep(1750000);
    guint remaining=life_alive(&life,TRUE,generation);
    if(!resource_sample(generation,"settle_2s"))life_valid=FALSE;
    if(!tracer_snapshot(generation,"settle_2s"))life_valid=FALSE;
    if(!heap_snapshot(generation,"settle_2s"))life_valid=FALSE;
    life_valid=life_valid&&life.n==15&&remaining==0;
    printf("C545D_LIFECYCLE_RESULT,generation=%llu,complete=%d,watched=%u,immediate_alive=%u,remaining=%u,production_qualification_implied=0\n",
      (unsigned long long)generation,life_valid,life.n,immediate,remaining);
    life_clear(&life);fflush(stdout);
  }
  if(expect_fault){
    gboolean detected=armed&&!ok&&(failed_stage==5||failed_stage==18)&&
      sent[0]>=12&&sent[1]>=12&&sent[2]>=12&&
      received[0]<330&&received[1]<330&&received[2]<550&&(!mp4_path||partial_ok)&&life_valid;
    printf("C545D_RECONNECT_FAULT_RESULT,complete=%d,stage=%u,armed=%d,left=%u,right=%u,audio=%u\n",
      detected,failed_stage,armed,received[0],received[1],received[2]);fflush(stdout);
    return detected;
  }
  return ok&&life_valid;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);if(!sr_selftest()||!conflict_selftest()||!conflict_integration_selftest())return 3;
  if(!tracer_positive_control())return 3;
  const gchar *reconnect=g_getenv("C545D_CI_RECONNECT_READY");
  guint64 generation=1;
  if(reconnect){
    gboolean repeat=!g_strcmp0(g_getenv("C545D_CI_RECONNECT_REPEAT"),"1");
    guint interrupted=repeat?5u:1u;
    if(repeat&&g_strcmp0(g_getenv("C545D_CI_RECONNECT_PARTIAL"),"1"))return 3;
    for(guint i=1;i<=interrupted;i++){
      gchar *ready=i==1?g_strdup(reconnect):g_strdup_printf("%s.%u",reconnect,i+1);
      if(g_file_test(ready,G_FILE_TEST_EXISTS)){g_free(ready);return 3;}
      gboolean first_ok=FALSE;
      if(!g_strcmp0(g_getenv("C545D_CI_RECONNECT_PARTIAL"),"1")){
        GError *first_err=NULL;gchar *first_dir=g_dir_make_tmp("c545d-rtsp-interrupted-XXXXXX",&first_err);
        if(!first_dir){if(first_err)g_error_free(first_err);g_free(ready);return 3;}
        gchar *first_path=g_build_filename(first_dir,"interrupted.mp4",NULL);
        first_ok=run(first_path,FALSE,i,TRUE);
        if(g_file_test(first_path,G_FILE_TEST_EXISTS)&&g_remove(first_path)!=0)first_ok=FALSE;
        if(g_rmdir(first_dir)!=0)first_ok=FALSE;
        g_free(first_path);g_free(first_dir);
      }else first_ok=run(NULL,FALSE,i,TRUE);
      if(!first_ok){g_free(ready);return 3;}
      if(i==1)puts("C545D_RECONNECT_FIRST_CLEANUP,complete=1");
      printf("C545D_RECONNECT_EPOCH_CLEANUP,generation=%u,complete=1\n",i);fflush(stdout);
      guint64 begin=gst_util_get_timestamp();
      while(!g_file_test(ready,G_FILE_TEST_IS_REGULAR)&&gst_util_get_timestamp()-begin<90*GST_SECOND)g_usleep(100000);
      gboolean ready_ok=g_file_test(ready,G_FILE_TEST_IS_REGULAR);g_free(ready);
      if(!ready_ok)return 3;
      generation=i+1;
      if(i==1)puts("C545D_RECONNECT_SECOND_BEGIN,generation=2");
      printf("C545D_RECONNECT_EPOCH_BEGIN,generation=%llu\n",(unsigned long long)generation);fflush(stdout);
    }
  }
  if(g_strcmp0(g_getenv("C545D_CI_RTSP_MP4"),"1"))return run(NULL,FALSE,generation,FALSE)?0:3;
  gboolean split_mode=!g_strcmp0(g_getenv("C545D_CI_RTSP_SPLIT"),"1");
  GError *err=NULL;gchar *dir=g_dir_make_tmp("c545d-rtsp-mp4-XXXXXX",&err);
  if(!dir){if(err)g_error_free(err);return 3;}
  gchar *path=split_mode?g_strdup(dir):g_build_filename(dir,"recording.mp4",NULL);
  gboolean ok=run(path,split_mode,generation,FALSE);
  if(split_mode){
    for(guint i=0;i<C545D_SPLIT_MAX;i++){
      gchar *name=g_strdup_printf("segment-%03u.mp4",i),*file=g_build_filename(dir,name,NULL);
      if(g_file_test(file,G_FILE_TEST_EXISTS)&&g_remove(file)!=0)ok=FALSE;
      g_free(file);g_free(name);
    }
  }else if(g_file_test(path,G_FILE_TEST_EXISTS)&&g_remove(path)!=0)ok=FALSE;
  if(g_rmdir(dir)!=0)ok=FALSE;
  g_free(path);g_free(dir);return ok?0:3;
}
