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

/* Provisional PTS schedule only for the owned no-B-frame CI fixture.
 * Require exact complete packet group between adjacent marker endpoints;
 * never use raw PTS order as a proxy for RTP sequence order. */
/* First-failure snapshot under the same lock as the admission predicate.
 * No buffer refs, no new history, no second observation after rejection. */
typedef enum {EDGE_OK=0,EDGE_INVALID_PTS,EDGE_HISTORY_BAD,EDGE_MARKER_COUNT,EDGE_NOT_ADJACENT,
  EDGE_RTP_STEP,EDGE_RING_ENDPOINT,EDGE_PACKET_INVALID,EDGE_PACKET_SSRC,EDGE_PACKET_TICK,
  EDGE_PACKET_PTS,EDGE_PACKET_SEQ,EDGE_PACKET_MARKER,EDGE_ARGUMENT,EDGE_OVERFLOW,EDGE_CORRECTION} EdgeReason;
typedef struct {
  EdgeReason reason;guint np,nc,pi,ci,all_count,hits1,hits2;
  guint64 total,begin,first,last,packet_index;
  StartMarker prior,current;AttrRow packet;guint16 expected_seq;
} EdgeEvidence;
static gboolean recovery_edge(Attr *a,guint64 prior,guint64 current,EdgeEvidence *e){
  *e=(EdgeEvidence){0};
  if(prior==current||!GST_CLOCK_TIME_IS_VALID(prior)||!GST_CLOCK_TIME_IS_VALID(current)){e->reason=EDGE_INVALID_PTS;return FALSE;}
  g_mutex_lock(&a->lock);
  e->all_count=a->all_count;e->total=a->total;e->begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;
  if(a->all_bad){e->reason=EDGE_HISTORY_BAD;goto done;}
  for(guint i=0;i<a->all_count;i++){
    if(a->all_markers[i].pts==prior){e->pi=i;e->np++;}
    if(a->all_markers[i].pts==current){e->ci=i;e->nc++;}
  }
  if(e->np==1)e->prior=a->all_markers[e->pi];
  if(e->nc==1)e->current=a->all_markers[e->ci];
  if(e->np!=1||e->nc!=1){e->reason=EDGE_MARKER_COUNT;goto done;}
  if(e->ci!=e->pi+1){e->reason=EDGE_NOT_ADJACENT;goto done;}
  const StartMarker *p=&e->prior,*c=&e->current;
  if(p->ssrc!=c->ssrc||(guint32)(c->tick-p->tick)!=6000u){e->reason=EDGE_RTP_STEP;goto done;}
  for(guint64 i=e->begin;i<a->total;i++){
    AttrRow *v=&a->rows[i%ATTR_CAP];
    if(v->marker&&v->pts==p->pts&&v->ssrc==p->ssrc&&v->tick==p->tick&&v->seq==p->seq){e->first=i;e->hits1++;}
    if(v->marker&&v->pts==c->pts&&v->ssrc==c->ssrc&&v->tick==c->tick&&v->seq==c->seq){e->last=i;e->hits2++;}
  }
  if(e->hits1!=1||e->hits2!=1||e->last<=e->first||e->last-e->first>128){e->reason=EDGE_RING_ENDPOINT;goto done;}
  guint16 seq=p->seq;
  for(guint64 i=e->first+1;i<=e->last;i++){
    AttrRow *v=&a->rows[i%ATTR_CAP];
    EdgeReason reason=!v->valid?EDGE_PACKET_INVALID:v->ssrc!=c->ssrc?EDGE_PACKET_SSRC:
      v->tick!=c->tick?EDGE_PACKET_TICK:v->pts!=current?EDGE_PACKET_PTS:
      (guint16)(v->seq-seq)!=1?EDGE_PACKET_SEQ:v->marker!=(i==e->last)?EDGE_PACKET_MARKER:EDGE_OK;
    if(reason!=EDGE_OK){e->reason=reason;e->packet=*v;e->packet_index=i;e->expected_seq=(guint16)(seq+1);goto done;}
    seq=v->seq;
  }
done:g_mutex_unlock(&a->lock);return e->reason==EDGE_OK;
}
static gboolean recovery_pts(Attr *a,guint64 prior,guint64 current,guint64 raw_run,
                             guint64 anchor,guint steps,guint64 *mapped,EdgeEvidence *e){
  *e=(EdgeEvidence){0};
  if(!steps||steps>75||!GST_CLOCK_TIME_IS_VALID(raw_run)||!GST_CLOCK_TIME_IS_VALID(anchor)){
    e->reason=EDGE_ARGUMENT;return FALSE;}
  if(!recovery_edge(a,prior,current,e))return FALSE;
  guint64 delta=gst_util_uint64_scale(steps,GST_SECOND,15);
  if(delta>=GST_CLOCK_TIME_NONE-anchor){e->reason=EDGE_OVERFLOW;return FALSE;}
  guint64 candidate=anchor+delta;
  /* Separate bound for receiver PTS correction in private replay.
   * Sender reference accuracy remains independently gated at 500us. */
  if(rt_distance(candidate,raw_run)>500*GST_MSECOND){e->reason=EDGE_CORRECTION;return FALSE;}
  *mapped=candidate;return TRUE;
}
static gboolean recovery_pts_selftest(void){
  /* Saved failed row68/69 identities, synthetic complete packet group.
   * No claim that missing historical packet-level evidence was observed. */
  for(guint fault=0;fault<7;fault++){
    Attr *a=g_new0(Attr,1);g_mutex_init(&a->lock);
    const guint64 prior=4879644033ULL,current=4860298167ULL;
    a->all_count=2;a->total=6;
    a->all_markers[0]=(StartMarker){prior,2107644274u,3440230697u,31609};
    a->all_markers[1]=(StartMarker){current,2107644274u,3440236697u,31614};
    a->rows[0]=(AttrRow){.pts=prior,.ssrc=2107644274u,.tick=3440230697u,.seq=31609,.marker=TRUE,.valid=TRUE};
    for(guint j=1;j<=5;j++)
      a->rows[j]=(AttrRow){.pts=current,.ssrc=2107644274u,.tick=3440236697u,.seq=(guint16)(31609+j),.marker=j==5,.valid=TRUE};
    if(fault==1)a->rows[2].seq++;
    if(fault==2)a->rows[2].ssrc++;
    if(fault==3)a->rows[2].tick++;
    if(fault==4)a->rows[2].marker=TRUE;
    if(fault==5)a->all_bad=TRUE;
    guint64 out=GST_CLOCK_TIME_NONE;
    EdgeEvidence evidence;
    gboolean ok=recovery_pts(a,prior,current,current+(fault==6?GST_SECOND:0),4609084500ULL,2,&out,&evidence);
    const EdgeReason expected[]={EDGE_OK,EDGE_PACKET_SEQ,EDGE_PACKET_SSRC,EDGE_PACKET_TICK,EDGE_PACKET_MARKER,EDGE_HISTORY_BAD,EDGE_CORRECTION};
    gboolean reason_ok=evidence.reason==expected[fault]&&
      (!(fault>=1&&fault<=4)||(evidence.packet_index==2&&evidence.expected_seq==31611));
    g_mutex_clear(&a->lock);g_free(a);
    if(!reason_ok||ok!=(fault==0)||(!fault&&out!=4742417833ULL))return FALSE;
  }
  /* Saved Auto row47 rejection: exact endpoint identities and first
   * offending packet from job142692071065. Remaining packets synthetic.
   * Negative regression only; do not infer absent historical packet data. */
  {
    Attr *a=g_new0(Attr,1);g_mutex_init(&a->lock);
    const guint64 prior=3224618199ULL,current=3431164000ULL;
    a->all_count=2;a->total=6;
    a->all_markers[0]=(StartMarker){prior,1936278472u,3264543814u,32632};
    a->all_markers[1]=(StartMarker){current,1936278472u,3264549814u,32637};
    a->rows[0]=(AttrRow){.pts=prior,.ssrc=1936278472u,.tick=3264543814u,.seq=32632,.marker=TRUE,.valid=TRUE};
    for(guint j=1;j<=5;j++)a->rows[j]=(AttrRow){.pts=current,.ssrc=1936278472u,.tick=3264549814u,.seq=(guint16)(32632+j),.marker=j==5,.valid=TRUE};
    a->rows[1].pts=3506277333ULL;
    EdgeEvidence e;
    gboolean accepted=recovery_edge(a,prior,current,&e);
    gboolean pass=!accepted&&e.reason==EDGE_PACKET_PTS&&e.packet_index==1&&e.packet.seq==32633&&e.packet.pts==3506277333ULL;
    g_mutex_clear(&a->lock);g_free(a);
    if(!pass)return FALSE;
    g_print("C545D_SAVED_MIXED_PACKET_PTS_REJECT_PASS,cases=1,wire_live=0,publication=0\n");
  }
  g_print("C545D_RECOVERY_PTS_REASON_SELFTEST_PASS,cases=7,publication=0\n");
  g_print("C545D_RECOVERY_PTS_SELFTEST_PASS,cases=7,accepted=1,rejected=6,wire_live=0\n");
  return TRUE;
}
