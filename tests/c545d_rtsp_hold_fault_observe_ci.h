/* CI-only extraction of existing numeric attribution, from series worker.
 * No selection or metadata mutation. */
#include <stdio.h>
#include <gst/rtp/gstrtpbuffer.h>
#include "c545d_reference_normalize_ci.h"
#include "c545d_native_sr_observe_ci.h"
#define ATTR_CAP 128u
typedef struct {guint64 pts,ref,dur;guint32 ssrc,tick;guint16 seq;gboolean marker,valid;} AttrRow;
typedef struct {guint64 pts,lo,hi;guint32 ssrc,tick;guint16 seq;} MixedProof;
typedef struct {MixedProof proof[128];guint proof_count;gboolean proof_overflow;AttrRow rows[ATTR_CAP];guint64 total;GMutex lock;SrState *sr;guint clock_rows;AttrRow markers[256];guint marker_count;gboolean marker_overflow;} Attr;
static void attr_record(Attr *a,GstBuffer *b,guint track){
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
      if(is_ntp_meta(v)){row.ref=v->timestamp;row.dur=v->duration;break;}
    }
    row.valid=rc==RT_OK&&n.count==1&&GST_CLOCK_TIME_IS_VALID(row.pts);
  }
  g_mutex_lock(&a->lock);a->rows[a->total%ATTR_CAP]=row;a->total++;
  if(row.valid&&row.marker){
    if(a->marker_count<G_N_ELEMENTS(a->markers))a->markers[a->marker_count++]=row;
    else a->marker_overflow=TRUE;
  }
  if(row.valid&&row.marker&&a->clock_rows<1800){
    a->clock_rows++;
    fprintf(stderr,"C545D_RECEIVER_CLOCK_MARKER,track=%u,ssrc=%u,tick=%u,seq=%u,ref_ns=%llu,pts_ns=%llu\n",
      track,row.ssrc,row.tick,row.seq,(unsigned long long)row.ref,(unsigned long long)row.pts);
  }
  g_mutex_unlock(&a->lock);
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
  if(same){
    if(a->proof_count<G_N_ELEMENTS(a->proof))a->proof[a->proof_count++]=(MixedProof){pts,lo,hi,ssrc,tick,last};
    else a->proof_overflow=TRUE;
  }
  if(same)fprintf(stderr,"C545D_HOLD_ATTRIBUTED,track=%u,pts_ns=%llu,ssrc=%u,tick=%u,seq=%u,low_ref_ns=%llu,high_ref_ns=%llu\n",track,(unsigned long long)pts,ssrc,tick,last,(unsigned long long)lo,(unsigned long long)hi);
  if(same)fprintf(stderr,"C545D_RECEIVER_CLOCK_CONFLICT,track=%u,ssrc=%u,tick=%u,seq=%u,low_ref_ns=%llu,high_ref_ns=%llu\n",
    track,ssrc,tick,last,(unsigned long long)lo,(unsigned long long)hi);
  sr_compare(a->sr,b,track,ssrc,tick,same);
  g_mutex_unlock(&a->lock);
}


typedef struct {Attr *attr;guint track;gboolean input;} HoldTap;
static void hold_sample(HoldTap *t,GstBuffer *b){
  if(!b)return;
  if(t->input)attr_record(t->attr,b,t->track);
  else{
    NtpAudit n;
    if(audit_ntp(b,&n)!=RT_OK&&n.span>0)attr_report(t->attr,b,t->track);
  }
}
static GstPadProbeReturn hold_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;HoldTap *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)hold_sample(t,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)hold_sample(t,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
