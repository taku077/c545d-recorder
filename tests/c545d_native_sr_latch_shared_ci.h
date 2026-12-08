#ifndef C545D_NATIVE_SR_LATCH_SHARED_CI_H
#define C545D_NATIVE_SR_LATCH_SHARED_CI_H
#include <stdio.h>
#include <gst/rtp/gstrtpbuffer.h>
#include "c545d_reference_normalize_ci.h"
/* Independent numeric stage census; no media retained. Parser-header repair is fixture-only.
 * Only first 8 conflicts per pad logged, with totals retained. */
/* Bounded numeric attribution of depay output refs to input packets.
 * Exact PTS, SSRC/RTP timestamp group, seq continuity and marker required.
 * No payload/caps retained; numeric match only, not clock truth. */
#include "c545d_native_sr_observe_ci.h"
#define ATTR_CAP 128u
/* Only the owned shared-clock, 15fps, non-interleaved loopback fixture.
 * Match each observed packet to an exact received SR projection at capture,
 * not merely the newest SR. The generation is a bounded observation identity,
 * not direct evidence of the internal jitterbuffer assignment. */
typedef struct {guint64 pts,ref,dur,version;guint32 ssrc,tick;guint16 seq;guint session;gboolean marker,valid;GstCaps *caps;} AttrRow;
typedef struct {AttrRow rows[ATTR_CAP];guint64 total;GMutex lock;SrState *sr;AttrRow prev;gboolean have_prev;guint attempted,fixed,rejected;} Attr;
static void sr_identity(SrState *s,AttrRow *row){
  guint matches=0,session=0;gboolean have=FALSE,ambiguous=FALSE;
  guint64 now=gst_util_get_timestamp(),version=0;
  g_mutex_lock(&s->lock);
  guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
  for(guint64 i=begin;i<s->total;i++){
    SrRow *r=&s->rows[i%SR_CAP];guint64 projected;
    if(r->ssrc!=row->ssrc)continue;
    if(!have){session=r->session;have=TRUE;}else if(session!=r->session)ambiguous=TRUE;
    if(r->arrival<=now&&now-r->arrival<=10*GST_SECOND&&sr_project(r,row->tick,&projected)&&projected==row->ref){matches++;version=i+1;}
  }
  g_mutex_unlock(&s->lock);
  if(matches==1&&!ambiguous){row->version=version;row->session=session;}
}
static void attr_prev_clear(Attr *a){
  if(a->prev.caps)gst_caps_unref(a->prev.caps);
  memset(&a->prev,0,sizeof a->prev);a->have_prev=FALSE;
}
static void attr_clear(Attr *a){
  attr_prev_clear(a);
  for(guint i=0;i<ATTR_CAP;i++)if(a->rows[i].caps)gst_caps_unref(a->rows[i].caps);
  g_mutex_clear(&a->lock);
}
static void attr_record(Attr *a,GstBuffer *b){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;AttrRow row={0};
  row.pts=GST_BUFFER_PTS(b);
  NtpAudit n;RtResult rc=audit_ntp(b,&n);
  if(gst_rtp_buffer_map(b,GST_MAP_READ,&r)){
    row.ssrc=gst_rtp_buffer_get_ssrc(&r);row.tick=gst_rtp_buffer_get_timestamp(&r);
    row.seq=gst_rtp_buffer_get_seq(&r);row.marker=gst_rtp_buffer_get_marker(&r);
    gst_rtp_buffer_unmap(&r);
    gpointer it=NULL;GstMeta *m;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
      if(is_ntp_meta(v)){row.ref=v->timestamp;row.dur=v->duration;row.caps=gst_caps_ref(v->reference);break;}
    }
    row.valid=rc==RT_OK&&n.count==1&&GST_CLOCK_TIME_IS_VALID(row.pts)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT);
    if(row.valid)sr_identity(a->sr,&row);
  }
  g_mutex_lock(&a->lock);AttrRow *old=&a->rows[a->total%ATTR_CAP];if(old->caps)gst_caps_unref(old->caps);*old=row;a->total++;g_mutex_unlock(&a->lock);
}
static void attr_report(Attr *a,GstBuffer *b,guint track){
  guint64 pts=GST_BUFFER_PTS(b),lo=GST_CLOCK_TIME_NONE,hi=0;
  guint rows=0,valid=0,markers=0,breaks=0,other=0,matched=0,refs=0;
  guint32 ssrc=0,tick=0;guint16 last=0;guint64 first=0,finish=0;
  g_mutex_lock(&a->lock);
  guint64 begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;
  for(guint64 i=begin;i<a->total;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP];
    if(r->pts!=pts)continue;
    if(!rows){ssrc=r->ssrc;tick=r->tick;first=i;}
    else if(i!=finish+1||(guint16)(r->seq-last)!=1)breaks++;
    if(r->ssrc!=ssrc||r->tick!=tick)other++;
    rows++;finish=i;last=r->seq;markers+=r->marker?1u:0u;
    if(r->valid){valid++;lo=MIN(lo,r->ref);hi=MAX(hi,r->ref);}
  }
  gpointer it=NULL;GstMeta *m;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
    if(!is_ntp_meta(v))continue;refs++;
    for(guint64 i=begin;i<a->total;i++){
      AttrRow *r=&a->rows[i%ATTR_CAP];
      if(r->pts==pts&&r->valid&&r->ref==v->timestamp&&r->dur==v->duration){matched++;break;}
    }
  }
  /* Reject proof if the ring starts inside the group or if last row lacks marker.
   * This is a finite observation, not a general proof of access-unit identity. */
  gboolean boundary=rows&&first>begin&&a->rows[(first-1)%ATTR_CAP].marker&&a->rows[finish%ATTR_CAP].marker;
  gboolean same=boundary&&rows==valid&&markers==1&&!breaks&&!other&&refs>1&&matched==refs;
  fprintf(stderr,"C545D_NATIVE_PACKET_ATTR,track=%u,pts_ns=%llu,rows=%u,valid=%u,markers=%u,breaks=%u,other_group=%u,boundary=%u,refs=%u,matched=%u,input_span_ns=%llu,attributed=%u\n",
    track,(unsigned long long)pts,rows,valid,markers,breaks,other,boundary?1u:0u,refs,matched,
    (unsigned long long)(valid?hi-lo:0),same?1u:0u);fflush(stderr);
  sr_compare(a->sr,b,track,ssrc,tick,same);
  g_mutex_unlock(&a->lock);
}

/* Parser produces one AU per fixed byte-stream buffer. Check VCL presence;
 * this is not a full H264 slice-header identity proof. Only exact PTS joins
 * and complete contiguous packet groups can support a repair. */
static gboolean latch_vcl(GstPad *pad,GstBuffer *b){
  GstCaps *caps=gst_pad_get_current_caps(pad);gboolean ok=FALSE;
  if(caps&&gst_caps_is_fixed(caps)&&gst_caps_get_size(caps)==1){
    const GstStructure *s=gst_caps_get_structure(caps,0);
    ok=gst_structure_has_name(s,"video/x-h264")&&!g_strcmp0(gst_structure_get_string(s,"alignment"),"au")&&!g_strcmp0(gst_structure_get_string(s,"stream-format"),"byte-stream");
  }
  if(caps)gst_caps_unref(caps);
  if(!ok||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT))return FALSE;
  GstMapInfo m;if(!gst_buffer_map(b,&m,GST_MAP_READ))return FALSE;
  ok=FALSE;
  for(gsize i=0;i+3<m.size;i++)if(m.data[i]==0&&m.data[i+1]==0&&m.data[i+2]==1){
    guint t=m.data[i+3]&31u;if(t>=1&&t<=5){ok=TRUE;break;}
  }
  gst_buffer_unmap(b,&m);return ok;
}
static gboolean latch_meta_equal(GstReferenceTimestampMeta *m,const AttrRow *r){
  return m->timestamp==r->ref&&m->duration==r->dur&&r->caps&&gst_caps_is_equal(m->reference,r->caps);
}
static GstBuffer *latch_copy(GstBuffer *in,const AttrRow *r){
  GstBuffer *b=gst_buffer_copy(in);if(!b)return NULL;
  if(!gst_buffer_is_writable(b)){gst_buffer_unref(b);return NULL;}
  for(;;){
    gpointer it=NULL;GstMeta *m,*remove=NULL;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE)))
      if(is_ntp_meta((GstReferenceTimestampMeta*)m)){remove=m;break;}
    if(!remove)break;
    if(!gst_buffer_remove_meta(b,remove)){gst_buffer_unref(b);return NULL;}
  }
  if(!gst_buffer_add_reference_timestamp_meta(b,r->caps,r->ref,r->dur)||
    GST_BUFFER_PTS(in)!=GST_BUFFER_PTS(b)||GST_BUFFER_DTS(in)!=GST_BUFFER_DTS(b)||
    GST_BUFFER_DURATION(in)!=GST_BUFFER_DURATION(b)||GST_BUFFER_OFFSET(in)!=GST_BUFFER_OFFSET(b)||
    GST_BUFFER_OFFSET_END(in)!=GST_BUFFER_OFFSET_END(b)||gst_buffer_get_size(in)!=gst_buffer_get_size(b)||
    ((GST_BUFFER_FLAGS(in)^GST_BUFFER_FLAGS(b))&~(guint)GST_BUFFER_FLAG_TAG_MEMORY)){
    gst_buffer_unref(b);return NULL;
  }
  return b;
}
/* Return a new header only on a qualified conflict; NULL means retain input.
 * Do not change RTP buffers or add buffering. The original strict downstream
 * RT_DOMAIN admission remains the fail-closed path on any unproven conflict. */
static GstBuffer *latch_parser(Attr *a,GstPad *pad,GstBuffer *b,guint track){
  NtpAudit audit;RtResult rc=audit_ntp(b,&audit);
  gboolean conflict=rc!=RT_OK,good=FALSE,transition=FALSE;
  guint64 pts=GST_BUFFER_PTS(b),first=0,last=0,begin;
  guint rows=0,refs=0;GstBuffer *copy=NULL;
  const gchar *reason="initial";guint64 bad_row=0,bad_span=0;
  gboolean vcl=latch_vcl(pad,b);
  g_mutex_lock(&a->lock);
  if(conflict)a->attempted++;
  begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;
  reason="parser_shape";
  if(!vcl||!GST_CLOCK_TIME_IS_VALID(pts)||!audit.count||audit.invalid||audit.caps_diff||audit.duration_diff)goto done;
  reason="noncontiguous_group";
  for(guint64 i=begin;i<a->total;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP];
    if(r->pts!=pts)continue;
    if(!rows)first=i;else if(i!=last+1)goto done;
    rows++;last=i;
  }
  reason="group_boundary";
  if(!rows||first<=begin)goto done;
  AttrRow *f=&a->rows[first%ATTR_CAP],*z=&a->rows[last%ATTR_CAP],*before=&a->rows[(first-1)%ATTR_CAP];
  reason="previous_packet_boundary";
  if(!before->marker||before->ssrc!=f->ssrc||(guint16)(f->seq-before->seq)!=1||
     (guint32)(f->tick-before->tick)!=6000u||!z->marker||!f->valid||!f->version||!f->caps)goto done;
  for(guint64 i=first;i<=last;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP],*p=&a->rows[(i?i-1:0)%ATTR_CAP];
    bad_row=i-first;reason="packet_identity";
    if(!r->valid||!r->version||!r->caps||r->ssrc!=f->ssrc||r->tick!=f->tick||
       r->session!=f->session||r->dur!=f->dur||!gst_caps_is_equal(r->caps,f->caps)||
       r->marker!=(i==last))goto done;
    reason="packet_reference_span";bad_span=rt_distance(r->ref,f->ref);
    if(bad_span>500000u)goto done;
    reason="packet_sequence_or_version";
    if(i>first&&((guint16)(r->seq-p->seq)!=1||r->version<p->version))goto done;
    if(r->version!=f->version)transition=TRUE;
    gpointer it=NULL;GstMeta *m;gboolean seen=FALSE;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE)))
      if(is_ntp_meta((GstReferenceTimestampMeta*)m)&&latch_meta_equal((GstReferenceTimestampMeta*)m,r)){seen=TRUE;break;}
    reason="packet_ref_not_in_au";if(!seen)goto done;
  }
  {gpointer it=NULL;GstMeta *m;
   while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
     GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
     if(!is_ntp_meta(r))continue;
     refs++;gboolean seen=FALSE;
     for(guint64 i=first;i<=last;i++)if(latch_meta_equal(r,&a->rows[i%ATTR_CAP])){seen=TRUE;break;}
     reason="au_ref_not_in_group";if(!seen)goto done;
   }}
  if(conflict){
    /* Require previous parsed AU with exact packet provenance. */
    reason="previous_au_proof";
    if(!transition||refs<2||!a->have_prev||a->prev.pts>=pts||
       a->prev.pts!=before->pts||a->prev.ssrc!=f->ssrc||
       a->prev.session!=f->session||a->prev.seq!=before->seq||
       a->prev.tick!=before->tick||f->version<a->prev.version||
       !gst_caps_is_equal(f->caps,a->prev.caps)||f->ref<=a->prev.ref||
       rt_distance(f->ref-a->prev.ref,gst_util_uint64_scale(6000,GST_SECOND,90000))>500000u)goto done;
    reason="header_copy";copy=latch_copy(b,f);if(!copy)goto done;
    reason="post_copy_audit";NtpAudit result;if(audit_ntp(copy,&result)!=RT_OK||result.count!=1){gst_buffer_unref(copy);copy=NULL;goto done;}
  }
  good=TRUE;reason="accepted";
  attr_prev_clear(a);a->prev=*z;a->prev.ref=f->ref;a->prev.caps=gst_caps_ref(z->caps);a->have_prev=TRUE;
done:
  if(!good)attr_prev_clear(a);
  if(conflict){
    if(copy)a->fixed++;else a->rejected++;
    if(a->attempted<=16)fprintf(stderr,"C545D_NATIVE_SR_LATCH_REASON,track=%u,reason=%s,row=%llu,packet_span_ns=%llu,au_span_ns=%llu,limit_ns=500000,publication=0\n",track,reason,(unsigned long long)bad_row,(unsigned long long)bad_span,(unsigned long long)audit.span);
    if(a->attempted<=16)fprintf(stderr,"C545D_NATIVE_SR_LATCH,track=%u,rows=%u,refs=%u,transition=%u,accepted=%u,span_ns=%llu\n",
      track,rows,refs,transition?1u:0u,copy?1u:0u,(unsigned long long)audit.span);
    fflush(stderr);
  }
  g_mutex_unlock(&a->lock);return copy;
}

typedef struct {guint track,stage;guint64 seen,missing,duplicate,conflict;GstPad *pad;gulong token;Attr *attr;} MetaProbe;
static void report_meta(GstBuffer *b,guint track,guint stage,guint64 seen,NtpAudit *n){
  fprintf(stderr,"C545D_NATIVE_META_CONFLICT,track=%u,stage=%u,seen=%llu,pts_ns=%llu,count=%u,invalid=%u,caps_diff=%u,duration_diff=%u,span_ns=%llu\n",
    track,stage,(unsigned long long)seen,(unsigned long long)GST_BUFFER_PTS(b),n->count,n->invalid,n->caps_diff,n->duration_diff,(unsigned long long)n->span);
  fflush(stderr);
}
static void meta_sample(MetaProbe *p,GstBuffer *b){
  if(!b)return;
  if(p->stage==0)attr_record(p->attr,b);
  NtpAudit n;RtResult rc=audit_ntp(b,&n);p->seen++;
  if(!n.count)p->missing++;
  if(n.count>1)p->duplicate++;
  if(rc!=RT_OK){p->conflict++;if(p->conflict<=8){report_meta(b,p->track,p->stage,p->seen,&n);if(p->stage==1)attr_report(p->attr,b,p->track);}}
}
static GstPadProbeReturn meta_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;MetaProbe *p=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);meta_sample(p,b);
    if(b&&p->stage==2){GstBuffer *copy=latch_parser(p->attr,pad,b,p->track);
      if(copy){gst_buffer_unref(b);GST_PAD_PROBE_INFO_DATA(info)=copy;}}
  }
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)meta_sample(p,gst_buffer_list_get(l,i));
    /* List output is deliberately not repaired in this fixture. */
    if(p->stage==2){g_mutex_lock(&p->attr->lock);attr_prev_clear(p->attr);g_mutex_unlock(&p->attr->lock);}
  }
  return GST_PAD_PROBE_OK;
}
static gboolean meta_attach(MetaProbe *p,GstElement *bin,const gchar *name,const gchar *pad,guint track,guint stage){
  p->track=track;p->stage=stage;
  GstElement *e=gst_bin_get_by_name(GST_BIN(bin),name);if(!e)return FALSE;
  p->pad=gst_element_get_static_pad(e,pad);gst_object_unref(e);if(!p->pad)return FALSE;
  p->token=gst_pad_add_probe(p->pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,meta_probe,p,NULL);
  return p->token!=0;
}

#endif
