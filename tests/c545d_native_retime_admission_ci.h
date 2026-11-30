/* CI-only composition of already qualified raw normalization, reference
 * clock and single-producer admission. Caller establishes trusted domain,
 * common origin and epoch; one serialized producer, no compressed buffers.
 * Input is always borrowed; clock commits only on successful enqueue.
 * FLOW_ERROR is terminal for the epoch, not permission to retry blindly. */
#ifndef C545D_NATIVE_RETIME_ADMISSION_CI_H
#define C545D_NATIVE_RETIME_ADMISSION_CI_H
#include "c545d_reference_normalize_ci.h"
#include "c545d_native_admission_ci.h"
typedef enum { C545D_RT_PUSHED, C545D_RT_FULL, C545D_RT_REJECT, C545D_RT_FLOW_ERROR } C545dRtAdmission;
static C545dRtAdmission c545d_retime_admit(RtClock *clock,guint track,guint64 generation,
    const GstSegment *segment,GstBuffer *input,guint64 origin,GstAppSrc *src,
    guint64 max_buffers,guint64 max_bytes,RtResult *reason,GstFlowReturn *flow){
  GstBuffer *normalized=NULL,*mapped=NULL;
  GstSegment zero;
  RtClock next;
  C545dAdmission a;
  if(!reason||!flow)return C545D_RT_REJECT;
  *reason=RT_BUFFER;
  if(!clock||!input||!src||!GST_CLOCK_TIME_IS_VALID(origin)||!max_buffers||!max_bytes)return C545D_RT_REJECT;
  if(GST_BUFFER_FLAG_IS_SET(input,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(input,GST_BUFFER_FLAG_CORRUPTED)){
    *reason=RT_DISCONT;return C545D_RT_REJECT;
  }
  next=*clock;
  *reason=normalize_raw(segment,input,&normalized);
  if(*reason!=RT_OK)return C545D_RT_REJECT;
  gst_segment_init(&zero,GST_FORMAT_TIME);
  *reason=rt_buffer(&next,track,generation,&zero,normalized,&mapped);
  gst_buffer_unref(normalized);
  if(*reason!=RT_OK)return C545D_RT_REJECT;
  if(GST_BUFFER_PTS(mapped)<origin){
    gst_buffer_unref(mapped);*reason=RT_RANGE;return C545D_RT_REJECT;
  }
  GST_BUFFER_PTS(mapped)-=origin;
  if(GST_BUFFER_DTS_IS_VALID(mapped))GST_BUFFER_DTS(mapped)=GST_BUFFER_PTS(mapped);
  a=c545d_admit(src,mapped,max_buffers,max_bytes,flow);
  if(a==C545D_FULL||a==C545D_INVALID)gst_buffer_unref(mapped);
  if(a==C545D_FULL)return C545D_RT_FULL;
  if(a==C545D_INVALID){*reason=RT_BUFFER;return C545D_RT_REJECT;}
  if(a==C545D_FLOW_ERROR)return C545D_RT_FLOW_ERROR;
  *clock=next;
  return C545D_RT_PUSHED;
}
#endif
