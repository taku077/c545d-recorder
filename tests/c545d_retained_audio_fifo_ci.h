/* CI-only audio ownership primitive, not a handoff authorization.
 * Preserve the exact GstSample (caps, segment, metadata and payload).
 * Single serialized owner; bounded to eight 40ms PCMA-decoded fixture
 * rows (5120 payload bytes). Not a general raw video or memory cap.
 * Never dequeue a head on FULL/REJECT/FLOW_ERROR. */
#ifndef C545D_RETAINED_AUDIO_FIFO_CI_H
#define C545D_RETAINED_AUDIO_FIFO_CI_H
#include "c545d_native_retime_admission_ci.h"
enum { RETAIN_AUDIO_SLOTS=8, RETAIN_AUDIO_BYTES=5120 };
typedef struct {
  GstSample *slot[RETAIN_AUDIO_SLOTS];
  guint head,n,received,retired,discarded;
  guint64 bytes;
} RetainedAudioFifo;
/* Transfer ownership only on success; caller's pointer is cleared. */
static gboolean retained_audio_append(RetainedAudioFifo *q,GstSample **sample){
  if(!q||!sample||!*sample||q->n>=RETAIN_AUDIO_SLOTS||
     q->head>=RETAIN_AUDIO_SLOTS||q->received==G_MAXUINT)return FALSE;
  GstBuffer *b=gst_sample_get_buffer(*sample);
  guint64 size=b?gst_buffer_get_size(b):0;
  if(size!=640||GST_BUFFER_DURATION(b)!=40*GST_MSECOND||
     !gst_sample_get_caps(*sample)||!gst_sample_get_segment(*sample)||
     q->bytes>RETAIN_AUDIO_BYTES||size>RETAIN_AUDIO_BYTES-q->bytes)return FALSE;
  guint pos=(q->head+q->n)%RETAIN_AUDIO_SLOTS;
  if(q->slot[pos])return FALSE;
  q->slot[pos]=*sample;*sample=NULL;q->n++;q->received++;q->bytes+=size;
  return TRUE;
}
static GstSample *retained_audio_head(RetainedAudioFifo *q){
  return q&&q->n&&q->head<RETAIN_AUDIO_SLOTS?q->slot[q->head]:NULL;
}
/* Called only after the caller's successful real enqueue and epoch
 * accounting. Exact pointer prevents out-of-order retirement. */
static gboolean retained_audio_retire(RetainedAudioFifo *q,GstSample *expected,C545dRtAdmission result){
  if(result!=C545D_RT_PUSHED||!expected||retained_audio_head(q)!=expected||
     q->bytes<640||q->retired==G_MAXUINT)return FALSE;
  q->slot[q->head]=NULL;q->head=(q->head+1)%RETAIN_AUDIO_SLOTS;
  q->n--;q->retired++;q->bytes-=640;gst_sample_unref(expected);
  return TRUE;
}
static void retained_audio_clear(RetainedAudioFifo *q){
  for(guint i=0;i<RETAIN_AUDIO_SLOTS;i++)if(q->slot[i]){
    gst_sample_unref(q->slot[i]);q->slot[i]=NULL;q->discarded++;
  }
  q->head=0;q->n=0;q->bytes=0;
}
#endif
