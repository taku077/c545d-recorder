/* CI-only finalization gate shared by the actual series worker and
 * its deterministic startup-drain fixture. Serialized producer only.
 * Caller must freeze live admission and clear unadmitted pending samples.
 * EOS is sent only after every qualified startup row is transferred.
 * Partial EOS failure is terminal; no retry or publication authorization. */
#ifndef C545D_NATIVE_DRAIN_EOS_CI_H
#define C545D_NATIVE_DRAIN_EOS_CI_H
#include "c545d_native_start_drain_ci.h"
static C545dDrainResult c545d_drain_finish_eos(C545dDrain *d,const StartBatch *batch,
    GstAppSrc *src[RT_TRACKS],GstSample *pending[RT_TRACKS],gboolean eos[RT_TRACKS]){
  if(!d||!batch||!src||!pending||!eos||!d->initialized||d->failed)return C545D_DRAIN_ERROR;
  guint64 remaining=0;
  for(guint k=0;k<RT_TRACKS;k++){
    if(!src[k]||pending[k]||!batch->n[k]||batch->n[k]>START_ROWS||d->cursor[k]>batch->n[k])return C545D_DRAIN_ERROR;
    for(guint i=0;i<batch->n[k];i++){
      GstBuffer *b=batch->buf[k][i];
      if(i<d->cursor[k]){if(b)return C545D_DRAIN_ERROR;}
      else{
        if(!b||eos[k])return C545D_DRAIN_ERROR;
        guint64 n=gst_buffer_get_size(b);
        if(!n||n>START_BYTES-remaining)return C545D_DRAIN_ERROR;
        remaining+=n;
      }
    }
  }
  if(remaining!=d->bytes)return C545D_DRAIN_ERROR;
  if(remaining)return C545D_DRAIN_WAIT;
  for(guint k=0;k<RT_TRACKS;k++){
    if(!eos[k]){
      if(gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK){d->failed=TRUE;return C545D_DRAIN_ERROR;}
      eos[k]=TRUE;
    }
  }
  return C545D_DRAIN_DONE;
}
#endif
