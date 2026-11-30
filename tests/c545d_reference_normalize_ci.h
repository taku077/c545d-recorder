/* CI bridge: convert validated incoming raw PTS to the new appsrc's
 * zero-based TIME segment. Source segment is still validated by caller.
 * No independent per-track shift; no mutation of incoming buffers. */
#ifndef C545D_REFERENCE_NORMALIZE_CI_H
#define C545D_REFERENCE_NORMALIZE_CI_H
#include <string.h>
#include "c545d_reference_startup_ci.h"
/* Identical NTP copies have one semantic value. Never select a value
 * from conflicting references; count all and report only relative spans. */
typedef struct {
  guint count,invalid,caps_diff,duration_diff;
  guint64 span;
} NtpAudit;
static gboolean is_ntp_meta(GstReferenceTimestampMeta *r){
  return r->reference&&gst_caps_get_size(r->reference)==1&&
    gst_structure_has_name(gst_caps_get_structure(r->reference,0),"timestamp/x-ntp");
}
static RtResult audit_ntp(GstBuffer *b,NtpAudit *a){
  gpointer it=NULL;GstMeta *m;GstReferenceTimestampMeta *first=NULL;
  guint64 lo=GST_CLOCK_TIME_NONE,hi=0;
  memset(a,0,sizeof(*a));
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
    if(!is_ntp_meta(r))continue;
    a->count++;
    if(!GST_CLOCK_TIME_IS_VALID(r->timestamp))a->invalid++;
    else{lo=MIN(lo,r->timestamp);hi=MAX(hi,r->timestamp);}
    if(!first)first=r;
    else{
      if(!gst_caps_is_equal(first->reference,r->reference))a->caps_diff++;
      if(first->duration!=r->duration)a->duration_diff++;
    }
  }
  if(GST_CLOCK_TIME_IS_VALID(lo))a->span=hi-lo;
  return a->invalid||a->caps_diff||a->duration_diff||a->span?RT_DOMAIN:RT_OK;
}
static RtResult canonicalize_ntp_copy(GstBuffer *b){
  NtpAudit audit;
  RtResult rc=audit_ntp(b,&audit);if(rc!=RT_OK)return rc;
  /* Remove only identical copies on the privately owned header.
   * Restart iteration after removal; the original is never touched. */
  for(guint n=audit.count;n>1;n--){
    gpointer it=NULL;GstMeta *m,*remove=NULL;guint seen=0;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      if(is_ntp_meta((GstReferenceTimestampMeta*)m)&&++seen==2){remove=m;break;}
    }
    if(!remove||!gst_buffer_remove_meta(b,remove))return RT_BUFFER;
  }
  return RT_OK;
}

static RtResult normalize_raw(const GstSegment *s,GstBuffer *in,GstBuffer **out){
  if(!s||!in||!out||*out)return RT_BUFFER;
  if(s->format!=GST_FORMAT_TIME||s->rate!=1.0||s->applied_rate!=1.0)return RT_SEGMENT;
  if(GST_BUFFER_DTS_IS_VALID(in)&&GST_BUFFER_DTS(in)!=GST_BUFFER_PTS(in))return RT_BUFFER;
  guint64 run=gst_segment_to_running_time(s,GST_FORMAT_TIME,GST_BUFFER_PTS(in));
  if(!GST_CLOCK_TIME_IS_VALID(run))return RT_SEGMENT;
  NtpAudit audit;RtResult rc=audit_ntp(in,&audit);if(rc!=RT_OK)return rc;
  GstBuffer *b=gst_buffer_copy(in);
  if(!b)return RT_BUFFER;
  rc=canonicalize_ntp_copy(b);
  if(rc!=RT_OK){gst_buffer_unref(b);return rc;}
  GST_BUFFER_PTS(b)=run;
  if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=run;
  *out=b;return RT_OK;
}
#endif
