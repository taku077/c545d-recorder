/* CI-only extraction of existing numeric attribution, from series worker.
 * No selection or metadata mutation. */
#include <stdio.h>
#include <gst/rtp/gstrtpbuffer.h>
#include "c545d_reference_normalize_ci.h"
#include "c545d_native_sr_observe_ci.h"
#define ATTR_CAP 128u
typedef struct {guint64 pts,ref,dur;guint32 ssrc,tick;guint16 seq;gboolean marker,valid;} AttrRow;
typedef struct {guint64 pts,lo,hi;guint32 ssrc,tick;guint16 seq;} MixedProof;
/* First two RTP marker groups even before an SR arrives. We can prove
 * continuity BETWEEN observed markers, not completeness before first
 * observed packet. This never certifies physical clock or first AU. */
typedef struct {guint64 pts;guint32 ssrc,tick;guint16 seq;} StartMarker;
typedef struct {StartMarker marker[2];guint n;gboolean bad,seen,in_group;guint32 ssrc,tick;guint16 seq;guint64 pts;} StartEdge;
static void start_edge_packet(StartEdge *e,gboolean valid,guint32 ssrc,guint32 tick,guint16 seq,guint64 pts,gboolean marker){
  if(e->n==2||e->bad)return;
  if(!valid||!GST_CLOCK_TIME_IS_VALID(pts)||(e->seen&&(ssrc!=e->ssrc||(guint16)(seq-e->seq)!=1))||
     (e->in_group&&(tick!=e->tick||pts!=e->pts))){e->bad=TRUE;return;}
  if(e->seen&&!e->in_group&&((guint32)(tick-e->tick)!=6000u||pts<=e->pts)){e->bad=TRUE;return;}
  e->seen=TRUE;e->ssrc=ssrc;e->tick=tick;e->seq=seq;e->pts=pts;e->in_group=!marker;
  if(marker)e->marker[e->n++]=(StartMarker){pts,ssrc,tick,seq};
}
static gboolean start_edge_ok(const StartEdge *e,guint64 first,guint64 second){
  return !e->bad&&e->n==2&&first<second&&e->marker[0].pts==first&&e->marker[1].pts==second&&
    e->marker[0].ssrc==e->marker[1].ssrc&&(guint32)(e->marker[1].tick-e->marker[0].tick)==6000u;
}
static gboolean start_edge_selftest(void){
  /* Saved PTS pairs; synthetic RTP identities test gate only. */
  const guint64 first[]={62218500,60899500},second[]={204519655,196813744};
  for(guint k=0;k<2;k++)for(guint fault=0;fault<5;fault++){
    StartEdge e={0};
    start_edge_packet(&e,TRUE,1,100,65535,first[k],TRUE);
    start_edge_packet(&e,TRUE,fault==2?2:1,fault==3?12100:6100,fault==1?1:0,second[k],FALSE);
    start_edge_packet(&e,TRUE,1,6100,1,second[k],TRUE);
    if(start_edge_ok(&e,first[k],second[k]+(fault==4?1:0))!=(fault==0))return FALSE;
  }
  g_print("C545D_START_EDGE_SELFTEST_PASS,cases=10,accepted=2,rejected=8,wire_live=0\n");
  return TRUE;
}
typedef struct {StartEdge startup;StartMarker all_markers[256];guint all_count;gboolean all_bad;MixedProof proof[128];guint proof_count;gboolean proof_overflow;AttrRow rows[ATTR_CAP];guint64 total;GMutex lock;SrState *sr;guint clock_rows;AttrRow markers[256];guint marker_count;gboolean marker_overflow;} Attr;
static void attr_record(Attr *a,GstBuffer *b,guint track){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;AttrRow row={0};
  row.pts=GST_BUFFER_PTS(b);
  NtpAudit n;RtResult rc=audit_ntp(b,&n);
  gboolean mapped=gst_rtp_buffer_map(b,GST_MAP_READ,&r);
  if(mapped){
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
  g_mutex_lock(&a->lock);
  start_edge_packet(&a->startup,mapped&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)&&
    !GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)&&(!a->startup.seen||!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)),
    row.ssrc,row.tick,row.seq,row.pts,row.marker);
  if(mapped&&row.marker&&GST_CLOCK_TIME_IS_VALID(row.pts)){
    if(a->all_count<G_N_ELEMENTS(a->all_markers))
      a->all_markers[a->all_count++]=(StartMarker){row.pts,row.ssrc,row.tick,row.seq};
    else a->all_bad=TRUE;
  }else if(!mapped)a->all_bad=TRUE;
  a->rows[a->total%ATTR_CAP]=row;a->total++;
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
