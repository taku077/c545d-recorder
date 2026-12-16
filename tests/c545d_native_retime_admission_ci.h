/* CI-only composition of already qualified raw normalization, reference
 * clock and single-producer admission. Caller establishes trusted domain,
 * common origin and epoch; one serialized producer, no compressed buffers.
 * Input is always borrowed; clock commits only on successful enqueue.
 * FLOW_ERROR is terminal for the epoch, not permission to retry blindly. */
#ifndef C545D_NATIVE_RETIME_ADMISSION_CI_H
#define C545D_NATIVE_RETIME_ADMISSION_CI_H
#include "c545d_reference_normalize_ci.h"
#include "c545d_native_admission_ci.h"
#include "c545d_lead_policy_ci.h"
typedef enum { C545D_RT_PUSHED, C545D_RT_FULL, C545D_RT_REJECT, C545D_RT_FLOW_ERROR,
    C545D_RT_DEFER, C545D_RT_WAIT_EXPIRED } C545dRtAdmission;
/* Optional, CI-only. Endpoints are seeded from fully drained startup;
 * caller retains one pending sample and manages wait lifetime. */
typedef struct {
  uint64_t committed_end[3];
  unsigned valid_mask;
  uint64_t lead_limit,wait_limit;
} C545dLeadGuard;
/* Prepare on a private clock. The caller publishes that copy only when
 * ownership has transferred successfully. */
static RtResult c545d_retime_prepare(RtClock *next,guint track,guint64 generation,
    const GstSegment *segment,GstBuffer *input,guint64 origin,GstBuffer **out){
  GstBuffer *normalized=NULL,*mapped=NULL;
  GstSegment zero;
  if(GST_BUFFER_FLAG_IS_SET(input,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(input,GST_BUFFER_FLAG_CORRUPTED))
    return RT_DISCONT;
  RtResult reason=normalize_raw(segment,input,&normalized);
  if(reason!=RT_OK)return reason;
  gst_segment_init(&zero,GST_FORMAT_TIME);
  reason=rt_buffer(next,track,generation,&zero,normalized,&mapped);
  gst_buffer_unref(normalized);
  if(reason!=RT_OK)return reason;
  if(GST_BUFFER_PTS(mapped)<origin){gst_buffer_unref(mapped);return RT_RANGE;}
  GST_BUFFER_PTS(mapped)-=origin;
  if(GST_BUFFER_DTS_IS_VALID(mapped))GST_BUFFER_DTS(mapped)=GST_BUFFER_PTS(mapped);
  *out=mapped;
  return RT_OK;
}
static C545dRtAdmission c545d_retime_admit_guarded(RtClock *clock,guint track,guint64 generation,
    const GstSegment *segment,GstBuffer *input,guint64 origin,GstAppSrc *src,
    guint64 max_buffers,guint64 max_bytes,RtResult *reason,GstFlowReturn *flow,
    C545dLeadGuard *guard,gboolean waiting,guint64 wait_since,guint64 now){
  GstBuffer *mapped=NULL;
  C545dAdmission a;guint64 accepted_end=0;
  if(!reason||!flow)return C545D_RT_REJECT;
  *reason=RT_BUFFER;
  if(!clock||!input||!src||!GST_CLOCK_TIME_IS_VALID(origin)||!max_buffers||!max_bytes)return C545D_RT_REJECT;
  RtClock next=*clock;
  *reason=c545d_retime_prepare(&next,track,generation,segment,input,origin,&mapped);
  if(*reason!=RT_OK)return C545D_RT_REJECT;
  if(guard){
    C545dLeadDecision decision=c545d_lead_decide(guard->committed_end,guard->valid_mask,track,
        GST_BUFFER_PTS(mapped),GST_BUFFER_DURATION(mapped),guard->lead_limit,
        waiting!=FALSE,wait_since,now,guard->wait_limit);
    if(decision!=C545D_LEAD_ALLOW){
      gst_buffer_unref(mapped);
      if(decision==C545D_LEAD_DEFER)return C545D_RT_DEFER;
      if(decision==C545D_LEAD_WAIT_EXPIRED)return C545D_RT_WAIT_EXPIRED;
      *reason=RT_RANGE;return C545D_RT_REJECT;
    }
    accepted_end=GST_BUFFER_PTS(mapped)+GST_BUFFER_DURATION(mapped);
  }
  a=c545d_admit(src,mapped,max_buffers,max_bytes,flow);
  if(a==C545D_FULL||a==C545D_INVALID)gst_buffer_unref(mapped);
  if(a==C545D_FULL)return C545D_RT_FULL;
  if(a==C545D_INVALID){*reason=RT_BUFFER;return C545D_RT_REJECT;}
  if(a==C545D_FLOW_ERROR)return C545D_RT_FLOW_ERROR;
  *clock=next;
  if(guard)guard->committed_end[track]=accepted_end;
  return C545D_RT_PUSHED;
}
/* Existing callers retain precisely the unguarded path. */
static C545dRtAdmission c545d_retime_admit(RtClock *clock,guint track,guint64 generation,
    const GstSegment *segment,GstBuffer *input,guint64 origin,GstAppSrc *src,
    guint64 max_buffers,guint64 max_bytes,RtResult *reason,GstFlowReturn *flow){
  return c545d_retime_admit_guarded(clock,track,generation,segment,input,origin,src,
      max_buffers,max_bytes,reason,flow,NULL,FALSE,0,0);
}
#endif
