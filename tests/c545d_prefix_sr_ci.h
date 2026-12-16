/* Numeric keys for the reserved prefix. Capture while every sample is still
 * owned. No refs, no change to the independent six-row wire witness. */
#ifndef C545D_PREFIX_SR_CI_H
#define C545D_PREFIX_SR_CI_H
static gboolean prefix_sr_capture(PartialSrWitness *w,const guint64 old_pts[3],
    const RtClock *old,GstSample *first[3],GstSample *second[3],
    const RetainedAudioFifo *extra){
  if(!extra->n||extra->n>RETAIN_AUDIO_SLOTS-2||extra->head||
     extra->retired||extra->discarded)return FALSE;
  for(guint t=0;t<3;t++){
    w->row[t][0]=(PartialSrRow){old_pts[t],old->last_ref[t]};
    w->n[t]=3+(t==2?extra->n:0);
    for(guint i=1;i<w->n[t];i++){
      GstSample *s=i==1?first[t]:i==2?second[t]:extra->slot[i-3];
      if(!partial_sr_sample(&w->row[t][i],s))return FALSE;
    }
  }
  return TRUE;
}

/* Only the already complete A/V prefix can take the ordinary mux drain.
 * Check the candidate's actual key as well as the previously captured set.
 * Reuse the full lookup on a changed revision, never just the next track. */
static gboolean prefix_sr_current(const PartialSrWitness *w,const ReservationSr *proof,
    Attr attr[2],RejectRtpTrace *trace,const RejectSource ids[3],
    guint k,guint64 row,GstSample *candidate){
  PartialSrRow key;
  if(k>=3||row>=2||!partial_sr_sample(&key,candidate)||
     key.pts!=w->row[k][row+1].pts||key.ref!=w->row[k][row+1].ref)return FALSE;
  if(reservation_sr_snapshot_current(proof))return TRUE;
  PartialSrAudit check={0};
  partial_sr_rejoin(&check,w,proof,attr,trace,ids);
  return check.result==1&&check.checked==w->n[0]+w->n[1]+w->n[2]&&
    reservation_sr_snapshot_current(&check.snapshot);
}
#endif
