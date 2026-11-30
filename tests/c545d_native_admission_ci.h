/* CI-only candidate: single producer admission; downstream can only drain.
 * On FULL/INVALID the caller retains ownership. On PUSHED/FLOW_ERROR
 * gst_app_src_push_buffer consumes the buffer. No silent drop or blocking. */
#ifndef C545D_NATIVE_ADMISSION_CI_H
#define C545D_NATIVE_ADMISSION_CI_H
#include <gst/app/gstappsrc.h>
typedef enum { C545D_PUSHED, C545D_FULL, C545D_INVALID, C545D_FLOW_ERROR } C545dAdmission;
static C545dAdmission c545d_admit(GstAppSrc *src,GstBuffer *buf,
    guint64 max_buffers,guint64 max_bytes,GstFlowReturn *flow) {
  guint64 n,bytes,size;
  if(!src||!buf||!flow||!max_buffers||!max_bytes)return C545D_INVALID;
  size=gst_buffer_get_size(buf);
  if(!size||size>max_bytes)return C545D_INVALID;
  n=gst_app_src_get_current_level_buffers(src);
  bytes=gst_app_src_get_current_level_bytes(src);
  if(n>=max_buffers||bytes>max_bytes-size)return C545D_FULL;
  *flow=gst_app_src_push_buffer(src,buf);
  return *flow==GST_FLOW_OK?C545D_PUSHED:C545D_FLOW_ERROR;
}
#endif
