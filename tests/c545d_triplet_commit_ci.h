/* CI-only first admission on three fresh, exclusive appsrcs. Empty control
 * buffers reserve one position on each streaming task. No media enters an
 * appsrc queue in this transaction. The three occupied pad slots are the
 * real admission queue. Never use this barrier on an already active graph. */
#ifndef C545D_TRIPLET_COMMIT_CI_H
#define C545D_TRIPLET_COMMIT_CI_H
#include "../native/recorder/c545d_session.h"
typedef enum { TRIPLET_PENDING, TRIPLET_COMMITTED, TRIPLET_SR,
  TRIPLET_STOP, TRIPLET_TIMEOUT, TRIPLET_FLOW, TRIPLET_INVALID } TripletStatus;
typedef struct TripletGate TripletGate;
typedef struct {
  TripletGate *gate;
  guint track;
  guint64 pts,duration;
  GstBuffer *media;
} TripletSlot;
struct TripletGate {
  gint refs;
  GMutex lock;
  GCond wake;
  TripletStatus status;
  guint parked;
  guint64 deadline;
  TripletSlot slot[3];
};

static void triplet_unref(TripletGate *g){
  if(g_atomic_int_dec_and_test(&g->refs)){
    for(guint k=0;k<3;k++)g_assert(!g->slot[k].media);
    g_cond_clear(&g->wake);g_mutex_clear(&g->lock);g_free(g);
  }
}
static void triplet_detach(gpointer data){
  TripletSlot *s=data;
  triplet_unref(s->gate);
}
/* Both waiter and owner can expire the reservation. Use remaining time,
 * not a common epoch assumption between GLib and GStreamer clocks. */
static void triplet_wait(TripletGate *g){
  guint64 now=gst_util_get_timestamp();
  if(now>=g->deadline){
    g->status=TRIPLET_TIMEOUT;
    g_cond_broadcast(&g->wake);
  }else{
    gint64 until=g_get_monotonic_time()+(gint64)((g->deadline-now+999)/1000);
    g_cond_wait_until(&g->wake,&g->lock,until);
  }
}
static GstPadProbeReturn triplet_park(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;
  TripletSlot *s=data;
  TripletGate *g=s->gate;
  GstBuffer *ticket=GST_PAD_PROBE_INFO_BUFFER(info);
  gboolean valid=ticket&&gst_buffer_get_size(ticket)==0&&
    GST_BUFFER_PTS(ticket)==s->pts&&GST_BUFFER_DURATION(ticket)==s->duration;
  g_mutex_lock(&g->lock);
  if(g->status==TRIPLET_PENDING){
    if(!valid||(g->parked&(1u<<s->track)))g->status=TRIPLET_INVALID;
    else g->parked|=1u<<s->track;
    g_cond_broadcast(&g->wake);
    while(g->status==TRIPLET_PENDING)triplet_wait(g);
  }
  GstBuffer *media=s->media;s->media=NULL;
  g_mutex_unlock(&g->lock);
  if(!media)return GST_PAD_PROBE_DROP; /* terminal graph, control only */
  if(GST_BUFFER_FLAG_IS_SET(ticket,GST_BUFFER_FLAG_DISCONT))
    GST_BUFFER_FLAG_SET(media,GST_BUFFER_FLAG_DISCONT);
  GST_PAD_PROBE_INFO_DATA(info)=media;
  gst_buffer_unref(ticket);
  return GST_PAD_PROBE_REMOVE;
}

/* No graph operation or user callback while session/SR locks are held.
 * This check and the transfer of all three pointers are one publication.
 * A later stop or revision cannot revoke a committed prefix. */
static TripletStatus triplet_publish(TripletGate *g,C545dSession *session,
    const ReservationSr *proof,RtClock *clock,const RtClock *trial,
    GstBuffer *mapped[3],guint64 *stamp){
  g_mutex_lock(&session->lock);
  g_mutex_lock(&proof->sr[0]->lock);
  g_mutex_lock(&proof->sr[1]->lock);
  g_mutex_lock(&g->lock);
  C545dEpochGate next=session->epoch;
  gboolean eligible=session->state==C545D_SESSION_GRAPH_OWNED;
  for(guint k=0;k<3;k++)
    if(next.accepted[k]||!c545d_epoch_accept(&next,trial->generation,k))eligible=FALSE;
  if(g->status==TRIPLET_PENDING){
    if(session->stopped||next.stop_latched)g->status=TRIPLET_STOP;
    else if(!eligible||g->parked!=7)g->status=TRIPLET_INVALID;
    else if(!reservation_sr_current(proof))g->status=TRIPLET_SR;
    else if((*stamp=gst_util_get_timestamp())>=g->deadline)g->status=TRIPLET_TIMEOUT;
    else{
      for(guint k=0;k<3;k++){g->slot[k].media=mapped[k];mapped[k]=NULL;}
      *clock=*trial;
      session->epoch=next;
      g->status=TRIPLET_COMMITTED;
    }
  }
  TripletStatus result=g->status;
  g_mutex_unlock(&proof->sr[1]->lock);
  g_mutex_unlock(&proof->sr[0]->lock);
  g_mutex_unlock(&session->lock);
  g_cond_broadcast(&g->wake);
  g_mutex_unlock(&g->lock);
  return result;
}

typedef gboolean (*TripletHealth)(gpointer data);
static TripletStatus triplet_commit(C545dSession *session,RtClock *clock,
    const GstSegment segs[3],GstSample *held[3],guint64 origin,GstAppSrc *src[3],
    const guint64 limits[3],const guint64 bytes[3],guint64 deadline,
    const PartialSrWitness *keys,const ReservationSr *prior,Attr attr[2],
    RejectRtpTrace *trace,const RejectSource ids[3],TripletHealth healthy,
    gpointer data,guint64 *stamp){
  GstBuffer *mapped[3]={NULL};
  C545dAdmissionIdentity *identity[3]={NULL};
  gboolean tagged[3]={FALSE};
  ReservationSr proof=*prior;
  RtClock trial=*clock;
  TripletStatus result=TRIPLET_INVALID;
  TripletGate *g=g_new0(TripletGate,1);
  g_mutex_init(&g->lock);g_cond_init(&g->wake);g->refs=1;g->deadline=deadline;
  *stamp=0;
  if(!proof.sr[0]||!proof.sr[1]||proof.sr[0]==proof.sr[1]||
     !GST_CLOCK_TIME_IS_VALID(origin)||trial.seen)goto finish;
  for(guint k=0;k<3;k++){
    PartialSrRow key;
    if(!src[k]||!limits[k]||!bytes[k]||gst_app_src_get_current_level_buffers(src[k])||
       gst_app_src_get_current_level_bytes(src[k])||!partial_sr_sample(&key,held[k])||
       key.pts!=keys->row[k][1].pts||key.ref!=keys->row[k][1].ref)goto finish;
    GstBuffer *raw=gst_sample_get_buffer(held[k]);
    if(!gst_buffer_get_size(raw)||gst_buffer_get_size(raw)>bytes[k]||
       !GST_BUFFER_DURATION_IS_VALID(raw)||!GST_BUFFER_DURATION(raw)||
       c545d_retime_prepare(&trial,k,clock->generation,&segs[k],raw,origin,&mapped[k])!=RT_OK)
      goto finish;
    identity[k]=g_object_get_data(G_OBJECT(src[k]),C545D_ADMISSION_QDATA);
    tagged[k]=identity[k]&&c545d_admission_tag(mapped[k],identity[k]);
    g->slot[k]=(TripletSlot){g,k,GST_BUFFER_PTS(mapped[k]),GST_BUFFER_DURATION(mapped[k]),NULL};
  }
  for(guint i=0;i<3;i++){
    guint k=(i+2)%3;
    if(gst_util_get_timestamp()>=deadline){result=TRIPLET_TIMEOUT;goto finish;}
    GstPad *pad=gst_element_get_static_pad(GST_ELEMENT(src[k]),"src");
    if(!pad)goto finish;
    g_atomic_int_inc(&g->refs);
    gulong id=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BLOCK|GST_PAD_PROBE_TYPE_BUFFER,
      triplet_park,&g->slot[k],triplet_detach);
    gst_object_unref(pad);
    if(!id){triplet_unref(g);goto finish;}
    GstBuffer *ticket=gst_buffer_new();
    gst_buffer_copy_into(ticket,mapped[k],GST_BUFFER_COPY_TIMESTAMPS,0,-1);
    if(gst_app_src_push_buffer(src[k],ticket)!=GST_FLOW_OK){result=TRIPLET_FLOW;goto finish;}
  }
  g_mutex_lock(&g->lock);
  while(g->status==TRIPLET_PENDING&&g->parked!=7)triplet_wait(g);
  result=g->status;
  g_mutex_unlock(&g->lock);
  if(result!=TRIPLET_PENDING)goto finish;
  if(!reservation_sr_snapshot_current(&proof)){
    PartialSrAudit check={0};
    partial_sr_rejoin(&check,keys,prior,attr,trace,ids);
    if(check.result!=1||check.checked!=keys->n[0]+keys->n[1]+keys->n[2]){
      result=TRIPLET_SR;goto finish;
    }
    proof=check.snapshot;
  }
  if(!healthy(data)){result=TRIPLET_STOP;goto finish;}
  result=triplet_publish(g,session,&proof,clock,&trial,mapped,stamp);
finish:
  g_mutex_lock(&g->lock);
  if(g->status==TRIPLET_PENDING)g->status=result;
  result=g->status;
  g_cond_broadcast(&g->wake);
  g_mutex_unlock(&g->lock);
  for(guint k=0;k<3;k++){
    gst_clear_buffer(&mapped[k]);
    if(result==TRIPLET_COMMITTED&&identity[k]){
      identity[k]->accepted++;
      if(tagged[k])identity[k]->tagged++;else identity[k]->invalid++;
    }
  }
  triplet_unref(g);
  return result;
}
#endif
