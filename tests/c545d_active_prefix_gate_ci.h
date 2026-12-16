/* CI-only second-prefix transaction: one candidate per already-started
 * exclusive appsrc. Owner never waits for candidate arrival; the streaming
 * task holds only that candidate until the actual enqueue has been qualified.
 * Scope is rows 4..6, NOT the extra FIFO or ordinary live phase. */
#ifndef C545D_ACTIVE_PREFIX_GATE_CI_H
#define C545D_ACTIVE_PREFIX_GATE_CI_H
#include "c545d_prefix_decision_ci.h"
typedef struct {
  gint refs;
  GMutex lock;
  GCond wake;
  C545dPrefixState state;
  guint64 deadline;
  gboolean enqueued;
} C545dPrefixProbe;

static void active_prefix_unref(gpointer data){
  C545dPrefixProbe *g=data;
  if(g_atomic_int_dec_and_test(&g->refs)){
    g_cond_clear(&g->wake);g_mutex_clear(&g->lock);g_free(g);
  }
}
static C545dPrefixKey active_prefix_key(GstBuffer *b){
  return (C545dPrefixKey){GST_BUFFER_PTS(b),GST_BUFFER_DURATION(b),gst_buffer_get_size(b)};
}
static GstPadProbeReturn active_prefix_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;
  C545dPrefixProbe *g=data;
  GstBuffer *b=(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)?
    GST_PAD_PROBE_INFO_BUFFER(info):NULL;
  C545dPrefixKey key=b?active_prefix_key(b):(C545dPrefixKey){0};
  g_mutex_lock(&g->lock);
  C545dPrefixVisit visit=prefix_state_visit(&g->state,key);
  if(visit==PREFIX_PRIOR){
    g_mutex_unlock(&g->lock);
    return GST_PAD_PROBE_PASS; /* even after rejection, retain the initial row */
  }
  if(visit==PREFIX_UNKNOWN){
    g_cond_broadcast(&g->wake);g_mutex_unlock(&g->lock);
    return GST_PAD_PROBE_DROP; /* closure audit must fail, not claim preservation */
  }
  while(g->state.decision==PREFIX_PENDING){
    guint64 now=gst_util_get_timestamp();
    if(now>=g->deadline){prefix_state_reject(&g->state);break;}
    gint64 until=g_get_monotonic_time()+(gint64)((g->deadline-now+999)/1000);
    g_cond_wait_until(&g->wake,&g->lock,until);
  }
  gboolean deliver=prefix_state_release(&g->state);
  g_cond_broadcast(&g->wake);g_mutex_unlock(&g->lock);
  /* The candidate is the only remaining guarded row. After a successful
   * decision, FIFO ordering permits subsequent ordinary rows; after denial
   * keep the probe until graph destruction to catch unexpected media. */
  return deliver?GST_PAD_PROBE_REMOVE:GST_PAD_PROBE_DROP;
}
static gboolean active_prefix_drained(C545dPrefixProbe *g){
  if(!g)return TRUE;
  g_mutex_lock(&g->lock);
  gboolean ok=prefix_state_drained(&g->state,g->enqueued!=FALSE);
  g_mutex_unlock(&g->lock);return ok;
}
/* Revalidate the exact reserved set outside the publication locks. */
static gboolean active_prefix_proof(const PartialSrWitness *keys,const ReservationSr *prior,
    Attr attr[2],RejectRtpTrace *trace,const RejectSource ids[3],ReservationSr *proof){
  *proof=*prior;
  if(reservation_sr_snapshot_current(proof))return TRUE;
  PartialSrAudit check={0};
  partial_sr_rejoin(&check,keys,prior,attr,trace,ids);
  if(check.result!=1||check.checked!=keys->n[0]+keys->n[1]+keys->n[2]||
     !reservation_sr_snapshot_current(&check.snapshot))return FALSE;
  *proof=check.snapshot;return TRUE;
}
static C545dRtAdmission active_prefix_admit(C545dPrefixProbe **owned,
    C545dSession *session,RtClock *clock,guint track,const GstSegment *seg,GstSample *sample,
    guint64 origin,GstAppSrc *src,guint64 max_buffers,guint64 max_bytes,
    C545dPrefixKey first,guint64 deadline,const PartialSrWitness *keys,
    const ReservationSr *prior,Attr attr[2],RejectRtpTrace *trace,const RejectSource ids[3],
    TripletHealth healthy,gpointer health_data,RtResult *why,GstFlowReturn *flow,
    gboolean *sr_refused){
  *why=RT_BUFFER;*flow=GST_FLOW_ERROR;*sr_refused=FALSE;
  if(*owned||track>=3||!src||!sample||!prior->sr[0]||!prior->sr[1]||
     prior->sr[0]==prior->sr[1]||!GST_CLOCK_TIME_IS_VALID(origin)||
     !max_buffers||!max_bytes)return C545D_RT_REJECT;
  gboolean block=TRUE;
  g_object_get(src,"block",&block,NULL);
  if(block||gst_app_src_get_leaky_type(src)!=GST_APP_LEAKY_TYPE_NONE||
     gst_app_src_get_stream_type(src)!=GST_APP_STREAM_TYPE_STREAM||
     gst_app_src_get_max_time(src)!=0||
     gst_app_src_get_max_buffers(src)!=max_buffers||
     gst_app_src_get_max_bytes(src)!=max_bytes)return C545D_RT_REJECT;
  PartialSrRow raw;
  if(keys->n[track]<3||!partial_sr_sample(&raw,sample)||
     raw.pts!=keys->row[track][2].pts||raw.ref!=keys->row[track][2].ref){
    *why=RT_DOMAIN;*sr_refused=TRUE;return C545D_RT_REJECT;
  }
  if(gst_util_get_timestamp()>=deadline)return C545D_RT_WAIT_EXPIRED;
  GstBuffer *mapped=NULL;
  RtClock trial=*clock;
  *why=c545d_retime_prepare(&trial,track,clock->generation,seg,gst_sample_get_buffer(sample),origin,&mapped);
  if(*why!=RT_OK)return C545D_RT_REJECT;
  C545dPrefixKey key=active_prefix_key(mapped);
  if(!key.bytes||key.bytes>max_bytes||!GST_CLOCK_TIME_IS_VALID(key.duration)){
    gst_buffer_unref(mapped);*why=RT_BUFFER;return C545D_RT_REJECT;
  }
  if(gst_app_src_get_current_level_buffers(src)>=max_buffers||
     gst_app_src_get_current_level_bytes(src)>max_bytes-key.bytes){
    gst_buffer_unref(mapped);return C545D_RT_FULL;
  }
  C545dPrefixProbe *g=g_new0(C545dPrefixProbe,1);
  g->refs=1;g->deadline=deadline;g_mutex_init(&g->lock);g_cond_init(&g->wake);
  if(!prefix_state_init(&g->state,first,key)){
    active_prefix_unref(g);gst_buffer_unref(mapped);*why=RT_ORDER;return C545D_RT_REJECT;
  }
  GstPad *pad=gst_element_get_static_pad(GST_ELEMENT(src),"src");
  if(!pad){active_prefix_unref(g);gst_buffer_unref(mapped);return C545D_RT_REJECT;}
  g_atomic_int_inc(&g->refs);
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BLOCK|GST_PAD_PROBE_TYPE_BUFFER|
      GST_PAD_PROBE_TYPE_BUFFER_LIST,active_prefix_probe,g,active_prefix_unref);
  gst_object_unref(pad);
  if(!token){active_prefix_unref(g);active_prefix_unref(g);gst_buffer_unref(mapped);return C545D_RT_REJECT;}
  *owned=g; /* owner ref survives EOS/NULL; probe ref independent of owner */
  C545dAdmissionIdentity *identity=g_object_get_data(G_OBJECT(src),C545D_ADMISSION_QDATA);
  gboolean tagged=identity&&c545d_admission_tag(mapped,identity);
  *flow=gst_app_src_push_buffer(src,mapped); /* always consumes mapped */
  ReservationSr proof=*prior;
  gboolean current=*flow==GST_FLOW_OK&&active_prefix_proof(keys,prior,attr,trace,ids,&proof);
  gboolean health_ok=current&&healthy(health_data);
  /* Same order as initial triplet. No appsrc, pad, logging, rejoin or
   * health callback while session/SR/gate locks are held. */
  g_mutex_lock(&session->lock);
  g_mutex_lock(&proof.sr[0]->lock);g_mutex_lock(&proof.sr[1]->lock);
  g_mutex_lock(&g->lock);
  g->enqueued=*flow==GST_FLOW_OK;
  C545dEpochGate next=session->epoch;
  gboolean proof_ok=current&&reservation_sr_current(&proof);
  gboolean expired=gst_util_get_timestamp()>=deadline;
  gboolean stopped=session->stopped||next.stop_latched;
  gboolean committed=g->enqueued&&proof_ok&&health_ok&&!expired&&!stopped&&
    session->state==C545D_SESSION_GRAPH_OWNED&&next.accepted[track]==1&&
    c545d_epoch_accept(&next,trial.generation,track)&&prefix_state_commit(&g->state);
  if(committed){*clock=trial;session->epoch=next;}
  else{
    prefix_state_reject(&g->state);
    *sr_refused=g->enqueued&&!proof_ok&&!expired&&!stopped;
  }
  g_mutex_unlock(&proof.sr[1]->lock);g_mutex_unlock(&proof.sr[0]->lock);
  g_mutex_unlock(&session->lock);
  g_cond_broadcast(&g->wake);g_mutex_unlock(&g->lock);
  if(committed){
    if(identity){identity->accepted++;if(tagged)identity->tagged++;else identity->invalid++;}
    return C545D_RT_PUSHED;
  }
  if(*flow!=GST_FLOW_OK)return C545D_RT_FLOW_ERROR;
  if(expired)return C545D_RT_WAIT_EXPIRED;
  *why=*sr_refused?RT_DOMAIN:RT_DISCONT;
  return C545D_RT_REJECT;
}
#endif
