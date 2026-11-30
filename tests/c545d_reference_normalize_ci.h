/* CI bridge: convert validated incoming raw PTS to the new appsrc's
 * zero-based TIME segment. Source segment is still validated by caller.
 * No independent per-track shift; no mutation of incoming buffers. */
#ifndef C545D_REFERENCE_NORMALIZE_CI_H
#define C545D_REFERENCE_NORMALIZE_CI_H
#include "c545d_reference_startup_ci.h"
static RtResult normalize_raw(const GstSegment *s,GstBuffer *in,GstBuffer **out){
  if(!s||!in||!out||*out)return RT_BUFFER;
  if(s->format!=GST_FORMAT_TIME||s->rate!=1.0||s->applied_rate!=1.0)return RT_SEGMENT;
  if(GST_BUFFER_DTS_IS_VALID(in)&&GST_BUFFER_DTS(in)!=GST_BUFFER_PTS(in))return RT_BUFFER;
  guint64 run=gst_segment_to_running_time(s,GST_FORMAT_TIME,GST_BUFFER_PTS(in));
  if(!GST_CLOCK_TIME_IS_VALID(run))return RT_SEGMENT;
  GstBuffer *b=gst_buffer_copy(in);
  if(!b)return RT_BUFFER;
  GST_BUFFER_PTS(b)=run;
  if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=run;
  *out=b;return RT_OK;
}
#endif
