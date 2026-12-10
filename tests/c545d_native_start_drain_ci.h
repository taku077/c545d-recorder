/* CI-only startup batch drain. One serialized producer. Already mapped
 * startup rows are never retimed again. No active input until DONE.
 * A failed enqueue is terminal for the epoch; caller owns cleanup. */
#ifndef C545D_NATIVE_START_DRAIN_CI_H
#define C545D_NATIVE_START_DRAIN_CI_H
#include "c545d_reference_normalize_ci.h"
#include "c545d_native_admission_ci.h"
typedef enum { C545D_DRAIN_WAIT,C545D_DRAIN_DONE,C545D_DRAIN_ERROR } C545dDrainResult;
typedef struct {
  guint cursor[RT_TRACKS];
  guint64 origin,bytes;
  gboolean initialized,failed;
} C545dDrain;
static gboolean c545d_drain_init(C545dDrain *d,StartBatch *batch){
  C545dDrain next={0};
  if(!d||!batch||d->initialized)return FALSE;
  next.origin=GST_CLOCK_TIME_NONE;
  for(guint k=0;k<RT_TRACKS;k++){
    if(!batch->n[k]||batch->n[k]>START_ROWS)return FALSE;
    guint64 prev=0;
    for(guint i=0;i<batch->n[k];i++){
      GstBuffer *b=batch->buf[k][i];guint64 size;
      if(!b||!GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(b))||
         (i&&GST_BUFFER_PTS(b)<=prev)||
         (GST_BUFFER_DTS_IS_VALID(b)&&GST_BUFFER_DTS(b)!=GST_BUFFER_PTS(b)))return FALSE;
      size=gst_buffer_get_size(b);
      if(!size||size>START_BYTES-next.bytes)return FALSE;
      next.bytes+=size;prev=GST_BUFFER_PTS(b);
      next.origin=MIN(next.origin,prev);
    }
  }
  next.initialized=TRUE;*d=next;return TRUE;
}
/* Nonzero reserve is only for the hosted partial-domain fault fixture.
 * Keep the actual accepted tail in the batch and its byte/cursor census.
 * Caller removes the reserve at terminal admission freeze. */
static C545dDrainResult c545d_drain_step_reserved(C545dDrain *d,StartBatch *batch,
    GstAppSrc *src[RT_TRACKS],const guint64 limits[RT_TRACKS],const guint64 bytes[RT_TRACKS],
    guint reserve_audio){
  if(!d||!batch||!src||!limits||!bytes||!d->initialized||d->failed)return C545D_DRAIN_ERROR;
  gboolean pending=FALSE;
  for(guint k=0;k<RT_TRACKS;k++){
    guint i=d->cursor[k];
    if(i==batch->n[k])continue;
    if(i>batch->n[k]||batch->n[k]>START_ROWS||!batch->buf[k][i]||!src[k])goto fail;
    if(k==2&&reserve_audio&&batch->n[k]-i<=reserve_audio){pending=TRUE;continue;}
    GstBuffer *b=batch->buf[k][i],*copy;
    guint64 size=gst_buffer_get_size(b);GstFlowReturn flow=GST_FLOW_ERROR;
    if(size>d->bytes||GST_BUFFER_PTS(b)<d->origin)goto fail;
    copy=gst_buffer_copy(b);if(!copy)goto fail;
    GST_BUFFER_PTS(copy)-=d->origin;
    if(GST_BUFFER_DTS_IS_VALID(copy))GST_BUFFER_DTS(copy)=GST_BUFFER_PTS(copy);
    C545dAdmission a=c545d_admit(src[k],copy,limits[k],bytes[k],&flow);
    if(a==C545D_FULL||a==C545D_INVALID)gst_buffer_unref(copy);
    if(a==C545D_FULL){pending=TRUE;continue;}
    if(a!=C545D_PUSHED)goto fail;
    gst_clear_buffer(&batch->buf[k][i]);d->bytes-=size;d->cursor[k]++;
    if(d->cursor[k]<batch->n[k])pending=TRUE;
  }
  if(!pending&&d->bytes)goto fail;
  return pending?C545D_DRAIN_WAIT:C545D_DRAIN_DONE;
fail:
  d->failed=TRUE;return C545D_DRAIN_ERROR;
}
static inline C545dDrainResult c545d_drain_step(C545dDrain *d,StartBatch *batch,
    GstAppSrc *src[RT_TRACKS],const guint64 limits[RT_TRACKS],const guint64 bytes[RT_TRACKS]){
  return c545d_drain_step_reserved(d,batch,src,limits,bytes,0);
}
#endif
