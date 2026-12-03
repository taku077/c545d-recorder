/* CI-only candidate: single producer admission; downstream can only drain.
 * On FULL/INVALID the caller retains ownership. On PUSHED/FLOW_ERROR
 * gst_app_src_push_buffer consumes the buffer. No silent drop or blocking. */
#ifndef C545D_NATIVE_ADMISSION_CI_H
#define C545D_NATIVE_ADMISSION_CI_H
#include <gst/app/gstappsrc.h>
typedef enum { C545D_PUSHED, C545D_FULL, C545D_INVALID, C545D_FLOW_ERROR } C545dAdmission;
/* Optional bounded-fixture admission identity. One serialized producer,
 * counters are read only after the graph is NULL. No additional refs,
 * no buffer copies; inability to tag is diagnostic, never a media drop. */
#define C545D_ADMISSION_META "C545dCiAdmissionProvenance"
#define C545D_ADMISSION_QDATA "c545d-ci-admission-provenance"
typedef struct {
  guint track;
  guint64 generation,accepted,tagged,invalid;
} C545dAdmissionIdentity;
static gboolean c545d_admission_tag(GstBuffer *buf,const C545dAdmissionIdentity *id){
  if(!gst_buffer_is_writable(buf)||gst_buffer_get_custom_meta(buf,C545D_ADMISSION_META)||
     !GST_BUFFER_PTS_IS_VALID(buf)||!GST_BUFFER_DURATION_IS_VALID(buf)||
     !GST_BUFFER_DURATION(buf)||GST_BUFFER_DURATION(buf)>=GST_CLOCK_TIME_NONE-GST_BUFFER_PTS(buf))return FALSE;
  GstCustomMeta *meta=gst_buffer_add_custom_meta(buf,C545D_ADMISSION_META);
  GstStructure *st=meta?gst_custom_meta_get_structure(meta):NULL;
  if(!st)return FALSE;
  gst_structure_set(st,"generation",G_TYPE_UINT64,id->generation,"track",G_TYPE_UINT,id->track,
      "serial",G_TYPE_UINT64,id->accepted,"input-pts",G_TYPE_UINT64,GST_BUFFER_PTS(buf),
      "input-duration",G_TYPE_UINT64,GST_BUFFER_DURATION(buf),NULL);
  return TRUE;
}
static C545dAdmission c545d_admit(GstAppSrc *src,GstBuffer *buf,
    guint64 max_buffers,guint64 max_bytes,GstFlowReturn *flow) {
  guint64 n,bytes,size;
  if(!src||!buf||!flow||!max_buffers||!max_bytes)return C545D_INVALID;
  size=gst_buffer_get_size(buf);
  if(!size||size>max_bytes)return C545D_INVALID;
  n=gst_app_src_get_current_level_buffers(src);
  bytes=gst_app_src_get_current_level_bytes(src);
  if(n>=max_buffers||bytes>max_bytes-size)return C545D_FULL;
  C545dAdmissionIdentity *id=g_object_get_data(G_OBJECT(src),C545D_ADMISSION_QDATA);
  gboolean tagged=id&&c545d_admission_tag(buf,id);
  *flow=gst_app_src_push_buffer(src,buf);
  if(id&&*flow==GST_FLOW_OK){
    id->accepted++;
    if(tagged)id->tagged++;else id->invalid++;
  }
  return *flow==GST_FLOW_OK?C545D_PUSHED:C545D_FLOW_ERROR;
}
#endif
