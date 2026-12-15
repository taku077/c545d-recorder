/* CI-only numeric RTCP SR observation for owned loopback source.
 * Independent reconstruction of received SR, NOT independent clock truth.
 * No metadata modification, no caps/payload/addresses logged. */
#ifndef C545D_NATIVE_SR_OBSERVE_CI_H
#define C545D_NATIVE_SR_OBSERVE_CI_H
#include <gst/rtp/gstrtcpbuffer.h>
#define SR_CAP 32u
#define SR_PADS 8u
typedef struct {guint32 ssrc,tick;guint64 ntp,arrival;guint session;} SrRow;
typedef struct SrState SrState;
typedef struct {SrState *owner;GstPad *pad;gulong token;guint session;} SrTap;
struct SrState {
  GMutex lock;SrRow rows[SR_CAP];guint64 total;
  SrTap taps[SR_PADS];guint n,failed,invalid;GstElement *manager;
  gulong pad_added,new_manager;
  /* Optional borrowed waiter, installed/removed under lock by the
   * explicit finite partial-wire fixture only. Never owns a reference. */
  GCond *revision_waiter;
};
static void sr_receive(SrTap *tap,GstBuffer *b){
  SrState *s=tap->owner;GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;
  GstRTCPPacket p;
  if(!gst_rtcp_buffer_validate(b)||!gst_rtcp_buffer_map(b,GST_MAP_READ,&r)){
    g_mutex_lock(&s->lock);s->invalid++;
    if(s->revision_waiter)g_cond_signal(s->revision_waiter);
    g_mutex_unlock(&s->lock);return;
  }
  if(gst_rtcp_buffer_get_first_packet(&r,&p))do{
    if(gst_rtcp_packet_get_type(&p)==GST_RTCP_TYPE_SR){
      guint32 ssrc,tick,packets,octets;guint64 ntp;
      gst_rtcp_packet_sr_get_sender_info(&p,&ssrc,&ntp,&tick,&packets,&octets);
      g_mutex_lock(&s->lock);
      if(ntp){SrRow row={ssrc,tick,ntp,gst_util_get_timestamp(),tap->session};
        s->rows[s->total%SR_CAP]=row;s->total++;}
      else s->invalid++;
      if(s->revision_waiter)g_cond_signal(s->revision_waiter);
      g_mutex_unlock(&s->lock);
    }
  }while(gst_rtcp_packet_move_to_next(&p));
  gst_rtcp_buffer_unmap(&r);
}
static GstPadProbeReturn sr_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;SrTap *tap=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);if(b)sr_receive(tap,b);
  }else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)sr_receive(tap,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static void sr_attach_pad(SrState *s,GstPad *pad){
  const gchar *name=GST_PAD_NAME(pad);const gchar *prefix="recv_rtcp_sink_";
  if(!g_str_has_prefix(name,prefix))return;
  const gchar *suffix=name+strlen(prefix);gchar *end=NULL;
  guint64 session=g_ascii_strtoull(suffix,&end,10);
  g_mutex_lock(&s->lock);
  if(!*suffix||!end||*end||session>G_MAXUINT){s->failed++;goto done;}
  for(guint i=0;i<s->n;i++)if(s->taps[i].pad==pad)goto done;
  if(s->n==SR_PADS){s->failed++;goto done;}
  SrTap *t=&s->taps[s->n++];t->owner=s;t->session=(guint)session;t->pad=gst_object_ref(pad);
  t->token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,sr_probe,t,NULL);
  if(!t->token)s->failed++;
done:g_mutex_unlock(&s->lock);
}
static void sr_pad_added(GstElement *m,GstPad *pad,gpointer data){(void)m;sr_attach_pad(data,pad);}
static gboolean sr_existing(GstElement *m,GstPad *pad,gpointer data){(void)m;sr_attach_pad(data,pad);return TRUE;}
static void sr_manager(GstElement *src,GstElement *m,gpointer data){
  (void)src;SrState *s=data;
  g_mutex_lock(&s->lock);
  if(s->manager){s->failed++;g_mutex_unlock(&s->lock);return;}
  s->manager=gst_object_ref(m);
  s->pad_added=g_signal_connect(m,"pad-added",G_CALLBACK(sr_pad_added),s);
  g_mutex_unlock(&s->lock);
  gst_element_foreach_sink_pad(m,sr_existing,s);
}
/* 90kHz H264 only. SR ntp is 32.32 NTP, same epoch as reference metadata
 * in 1.28.8 jitterbuffer. Reject >10s RTP displacement, no era unfolding.
 * Diagnostic nominal projection, not a certified uncertainty interval. */
static gboolean sr_project_rate(const SrRow *r,guint32 tick,guint rate,guint64 *out){
  guint32 diff=tick-r->tick;
  gboolean forward=diff<0x80000000u;
  guint32 mag=forward?diff:(guint32)(0u-diff);
  if(!rate||(guint64)mag>10*(guint64)rate||!r->ntp)return FALSE;
  guint64 ns=gst_util_uint64_scale(r->ntp,GST_SECOND,G_GUINT64_CONSTANT(1)<<32);
  guint64 d=gst_util_uint64_scale(mag,GST_SECOND,rate);
  if(forward){if(d>=GST_CLOCK_TIME_NONE-ns)return FALSE;*out=ns+d;}
  else{if(d>ns)return FALSE;*out=ns-d;}
  return TRUE;
}
static gboolean sr_project(const SrRow *r,guint32 tick,guint64 *out){
  return sr_project_rate(r,tick,90000,out);
}
static void sr_compare(SrState *s,GstBuffer *b,guint track,guint32 ssrc,guint32 tick,gboolean attributed){
  guint64 now=gst_util_get_timestamp();guint hits=0,ambiguous=0,session=0,emitted=0;
  g_mutex_lock(&s->lock);
  guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
  for(guint64 i=begin;i<s->total;i++){
    SrRow *r=&s->rows[i%SR_CAP];
    if(r->ssrc!=ssrc)continue;
    if(!hits)session=r->session;else if(session!=r->session)ambiguous=1;
    hits++;
  }
  /* At most latest two matching observations, do not select a reference. */
  if(attributed&&!ambiguous)for(guint64 i=s->total;i>begin&&emitted<2;){
    SrRow *r=&s->rows[(--i)%SR_CAP];guint64 projection;
    if(r->ssrc!=ssrc||r->arrival>now||now-r->arrival>10*GST_SECOND||!sr_project(r,tick,&projection))continue;
    guint count=0;guint64 lo=GST_CLOCK_TIME_NONE,hi=0;
    gint64 min_signed=G_MAXINT64,max_signed=G_MININT64;guint exact=0,wide=0;
    gpointer it=NULL;GstMeta *m;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
      if(!is_ntp_meta(v)||!GST_CLOCK_TIME_IS_VALID(v->timestamp))continue;
      guint64 d=rt_distance(v->timestamp,projection);count++;lo=MIN(lo,d);hi=MAX(hi,d);
      if(d>G_MAXINT64){wide++;continue;}
      gint64 delta=v->timestamp>=projection?(gint64)d:-(gint64)d;
      min_signed=MIN(min_signed,delta);max_signed=MAX(max_signed,delta);if(!d)exact++;
    }
    if(!count||wide)continue;
    fprintf(stderr,"C545D_NATIVE_SR_COMPARE,track=%u,rank=%u,age_ns=%llu,refs=%u,min_abs_ns=%llu,max_abs_ns=%llu,min_signed_ns=%lld,max_signed_ns=%lld,exact=%u\n",
      track,emitted,(unsigned long long)(now-r->arrival),count,(unsigned long long)lo,(unsigned long long)hi,
      (long long)min_signed,(long long)max_signed,exact);
    emitted++;
  }
  fprintf(stderr,"C545D_NATIVE_SR_MATCH,track=%u,attributed=%u,matching=%u,ambiguous_session=%u,projections=%u\n",
    track,attributed?1u:0u,hits,ambiguous,emitted);fflush(stderr);
  g_mutex_unlock(&s->lock);
}
/* Caller stops input and waits for NULL before disconnecting/removing probes. */
static void sr_close(SrState *s,GstElement *src,guint track){
  if(src&&s->new_manager)g_signal_handler_disconnect(src,s->new_manager);
  if(s->manager&&s->pad_added)g_signal_handler_disconnect(s->manager,s->pad_added);
  for(guint i=0;i<s->n;i++){
    SrTap *t=&s->taps[i];if(t->token)gst_pad_remove_probe(t->pad,t->token);
    gst_object_unref(t->pad);
  }
  if(s->manager)gst_object_unref(s->manager);
  /* Finite wire evidence from the existing ring after probes quiesce. */
  guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
  for(guint64 i=begin;i<s->total;i++){
    SrRow *row=&s->rows[i%SR_CAP];
    fprintf(stderr,"C545D_RECEIVER_SR,track=%u,ssrc=%u,tick=%u,ntp=%llu,session=%u\n",
      track,row->ssrc,row->tick,(unsigned long long)row->ntp,row->session);
  }
  fprintf(stderr,"C545D_NATIVE_SR_CENSUS,track=%u,pads=%u,sr=%llu,invalid=%u,failed=%u\n",
    track,s->n,(unsigned long long)s->total,s->invalid,s->failed);fflush(stderr);
  g_mutex_clear(&s->lock);
}
#endif
