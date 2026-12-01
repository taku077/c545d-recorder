/* CI-only bounded single-producer appsrc feeder. No blocking on queue
 * fullness, no leaky mode. Caller serializes pushes and configuration,
 * holds a valid src and buffer reference, and owns stop/EOS sequencing.
 * Queue bytes are payload sizes, not all backing allocations or RSS.
 * This bounds queue-capacity waiting, not arbitrary GStreamer locks. */
#ifndef C545D_BOUNDED_APPSRC_CI_H
#define C545D_BOUNDED_APPSRC_CI_H
#include <gst/app/gstappsrc.h>
typedef enum { FEED_OK,FEED_TIMEOUT,FEED_CANCELLED,FEED_CONFIG,FEED_FLOW } FeedResult;
static FeedResult bounded_feed(GstAppSrc *src,GstBuffer *b,gint64 deadline,const gint *cancel){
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
    if(queued<=cap-n){
      if(cancel&&g_atomic_int_get(cancel))return FEED_CANCELLED;
      if(g_get_monotonic_time()>=deadline)return FEED_TIMEOUT;
      return gst_app_src_push_buffer(src,gst_buffer_ref(b))==GST_FLOW_OK?FEED_OK:FEED_FLOW;
    }
    g_usleep((gulong)MIN(deadline-now,1000));
  }
}
#endif
