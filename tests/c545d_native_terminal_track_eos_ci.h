/* CI only, terminal domain stop with admission frozen. */
#ifndef C545D_NATIVE_TERMINAL_TRACK_EOS_CI_H
#define C545D_NATIVE_TERMINAL_TRACK_EOS_CI_H
#include "c545d_native_drain_eos_ci.h"
static C545dDrainResult c545d_terminal_track_eos(C545dDrain *d,const StartBatch *batch,
    GstAppSrc *src[RT_TRACKS],GstSample *pending[RT_TRACKS],gboolean eos[RT_TRACKS]){
  C545dDrainResult result=c545d_drain_finish_eos(d,batch,src,pending,eos);
  if(result!=C545D_DRAIN_WAIT)return result;
  for(guint k=0;k<RT_TRACKS;k++)if(!eos[k]&&d->cursor[k]==batch->n[k]){
    if(gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK){d->failed=TRUE;return C545D_DRAIN_ERROR;}
    eos[k]=TRUE;
  }
  return result;
}
#endif
