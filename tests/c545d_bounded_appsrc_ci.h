/* CI-only bounded single-producer appsrc feeder. No blocking on queue
 * fullness, no leaky mode. Caller serializes pushes and configuration,
 * holds a valid src and buffer reference, and owns stop/EOS sequencing.
 * Queue bytes are payload sizes, not all backing allocations or RSS.
 * This bounds queue-capacity waiting, not arbitrary GStreamer locks. */
#ifndef C545D_BOUNDED_APPSRC_CI_H
#define C545D_BOUNDED_APPSRC_CI_H
#include <gst/app/gstappsrc.h>
typedef enum { FEED_OK,FEED_TIMEOUT,FEED_CANCELLED,FEED_CONFIG,FEED_FLOW } FeedResult;
/* Single producer per source; read only after its EOS. Payload accounting
 * is not allocator usage. pre+size is a conservative admission bound;
 * sampled queue levels can miss peaks between observations. */
typedef struct {guint64 admitted,bytes,peak_sample,peak_bound,cap;} FeedCensus;
static FeedResult bounded_feed_census(GstAppSrc *src,GstBuffer *b,gint64 deadline,const gint *cancel,FeedCensus *s){
  gboolean block=TRUE;
  g_object_get(src,"block",&block,NULL);
  guint64 cap=gst_app_src_get_max_bytes(src);
  guint64 n=gst_buffer_get_size(b);
  if(block||!cap||!n||n>cap||gst_app_src_get_leaky_type(src)!=GST_APP_LEAKY_TYPE_NONE)
    return FEED_CONFIG;
  for(;;){
    if(cancel&&g_atomic_int_get(cancel))return FEED_CANCELLED;
    gint64 now=g_get_monotonic_time();
    if(now>=deadline)return FEED_TIMEOUT;
    guint64 queued=gst_app_src_get_current_level_bytes(src);
    if(s){
      if(s->cap&&s->cap!=cap)return FEED_CONFIG;
      s->cap=cap;s->peak_sample=MAX(s->peak_sample,queued);
    }
    if(queued<=cap-n){
      if(cancel&&g_atomic_int_get(cancel))return FEED_CANCELLED;
      if(g_get_monotonic_time()>=deadline)return FEED_TIMEOUT;
      if(s&&(s->admitted==G_MAXUINT64||s->bytes>G_MAXUINT64-n))return FEED_CONFIG;
      GstFlowReturn flow=gst_app_src_push_buffer(src,gst_buffer_ref(b));
      if(flow!=GST_FLOW_OK)return FEED_FLOW;
      if(s){
        s->admitted++;s->bytes+=n;s->peak_bound=MAX(s->peak_bound,queued+n);
        s->peak_sample=MAX(s->peak_sample,gst_app_src_get_current_level_bytes(src));
      }
      return FEED_OK;
    }
    g_usleep((gulong)MIN(deadline-now,1000));
  }
}
static FeedResult bounded_feed(GstAppSrc *src,GstBuffer *b,gint64 deadline,const gint *cancel){
  return bounded_feed_census(src,b,deadline,cancel,NULL);
}
static gboolean feed_census_done(GstAppSrc *src,const FeedCensus *s,guint expected,guint stage,guint track){
  guint64 bytes=gst_app_src_get_current_level_bytes(src),buffers=gst_app_src_get_current_level_buffers(src);
  gboolean ok=s->admitted==expected&&s->bytes>0&&s->cap>0&&
    s->cap==gst_app_src_get_max_bytes(src)&&s->peak_bound>0&&s->peak_bound<=s->cap&&
    s->peak_sample<=s->cap&&!bytes&&!buffers;
  g_print("C545D_QUEUE_CENSUS,stage=%u,track=%u,admitted=%llu,payload_bytes=%llu,peak_sample_bytes=%llu,peak_admission_bound=%llu,cap_bytes=%llu,final_bytes=%llu,final_buffers=%llu,pass=%u,publication=0\n",
    stage,track,(unsigned long long)s->admitted,(unsigned long long)s->bytes,
    (unsigned long long)s->peak_sample,(unsigned long long)s->peak_bound,(unsigned long long)s->cap,
    (unsigned long long)bytes,(unsigned long long)buffers,ok?1u:0u);
  return ok;
}
#endif
