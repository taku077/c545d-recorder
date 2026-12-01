#include <gst/gst.h>
#include "c545d_bounded_appsrc_ci.h"
static gint created,finalized,received;
static void dead(gpointer unused,GstMiniObject *obj){
  (void)unused;(void)obj;g_atomic_int_inc(&finalized);
}
static void handoff(GstElement *sink,GstBuffer *b,GstPad *pad,gpointer unused){
  (void)sink;(void)b;(void)pad;(void)unused;g_atomic_int_inc(&received);
}
static GstPadProbeReturn block_probe(GstPad *pad,GstPadProbeInfo *info,gpointer unused){
  (void)pad;(void)info;(void)unused;return GST_PAD_PROBE_OK;
}
static GstBuffer *make(gsize n,guint64 pts){
  GstBuffer *b=gst_buffer_new_allocate(NULL,n,NULL);
  if(b){
    g_atomic_int_inc(&created);
    gst_mini_object_weak_ref(GST_MINI_OBJECT_CAST(b),dead,NULL);
    GST_BUFFER_PTS(b)=pts;GST_BUFFER_DURATION(b)=GST_MSECOND;
  }
  return b;
}
#define CHECK(x) do{if(!(x)){g_printerr("FAIL line=%d\n",__LINE__);goto done;}}while(0)
int main(int argc,char **argv){
  gst_init(&argc,&argv);
  GError *err=NULL;
  GstElement *p=gst_parse_launch("appsrc name=a is-live=true format=time block=false max-bytes=2048 leaky-type=none ! fakesink name=s sync=false async=false signal-handoffs=true",&err);
  GstElement *a=NULL,*sink=NULL;GstPad *pad=NULL;GstBus *bus=NULL;GstMessage *m=NULL;
  GstBuffer *b[4]={0};gulong token=0;gint cancel=0;
  gint64 elapsed=0;guint64 peak=0;gboolean ok=FALSE;
  CHECK(p&&!err);
  a=gst_bin_get_by_name(GST_BIN(p),"a");sink=gst_bin_get_by_name(GST_BIN(p),"s");
  CHECK(a&&sink);
  pad=gst_element_get_static_pad(a,"src");CHECK(pad);
  token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM,block_probe,NULL,NULL);CHECK(token);
  g_signal_connect(sink,"handoff",G_CALLBACK(handoff),NULL);
  CHECK(gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  GstAppSrc *src=GST_APP_SRC(a);
  /* Downstream blocked before stream-start: appsrc cannot drain its queue.
   * Allow at most three pushes to fill two queued buffers if one is in flight. */
  guint accepted=0;FeedCensus census={0};
  for(guint i=0;i<3&&gst_app_src_get_current_level_bytes(src)<2048;i++){
    b[i]=make(1024,i*GST_MSECOND);CHECK(b[i]);
    CHECK(bounded_feed_census(src,b[i],g_get_monotonic_time()+G_TIME_SPAN_SECOND,&cancel,&census)==FEED_OK);
    accepted++;
  }
  peak=gst_app_src_get_current_level_bytes(src);CHECK(peak==2048);
  b[3]=make(1024,3*GST_MSECOND);CHECK(b[3]);
  gint64 start=g_get_monotonic_time();
  CHECK(bounded_feed_census(src,b[3],start+100000,&cancel,&census)==FEED_TIMEOUT);
  elapsed=g_get_monotonic_time()-start;
  CHECK(elapsed>=100000&&elapsed<1000000);
  CHECK(gst_app_src_get_current_level_bytes(src)==peak);
  g_atomic_int_set(&cancel,1);
  CHECK(bounded_feed_census(src,b[3],g_get_monotonic_time()+G_TIME_SPAN_SECOND,&cancel,&census)==FEED_CANCELLED);
  CHECK(gst_app_src_get_current_level_bytes(src)==peak);
  g_atomic_int_set(&cancel,0);
  g_object_set(a,"block",TRUE,NULL);
  CHECK(bounded_feed(src,b[3],g_get_monotonic_time()+G_TIME_SPAN_SECOND,&cancel)==FEED_CONFIG);
  g_object_set(a,"block",FALSE,NULL);
  gst_pad_remove_probe(pad,token);token=0;
  CHECK(bounded_feed_census(src,b[3],g_get_monotonic_time()+2*G_TIME_SPAN_SECOND,&cancel,&census)==FEED_OK);
  accepted++;
  CHECK(gst_app_src_end_of_stream(src)==GST_FLOW_OK);
  bus=gst_element_get_bus(p);
  m=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  CHECK(m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS&&g_atomic_int_get(&received)==(gint)accepted);
  CHECK(census.admitted==accepted&&census.bytes==(guint64)accepted*1024&&
        census.cap==2048&&census.peak_sample==2048&&census.peak_bound==2048);
  CHECK(feed_census_done(src,&census,accepted,2,0));
  ok=TRUE;
done:
  if(token)gst_pad_remove_probe(pad,token);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  for(guint i=0;i<4;i++)if(b[i])gst_buffer_unref(b[i]);
  if(m)gst_message_unref(m);
  if(bus)gst_object_unref(bus);
  if(pad)gst_object_unref(pad);
  if(a)gst_object_unref(a);
  if(sink)gst_object_unref(sink);
  if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  gst_deinit();
  if(g_atomic_int_get(&created)!=g_atomic_int_get(&finalized))ok=FALSE;
  if(ok)g_print("C545D_BOUNDED_FEED_PASS,peak_queue=%" G_GUINT64_FORMAT ",timeout_us=%" G_GINT64_FORMAT ",received=%d,created=%d,finalized=%d,live_rtsp=0\n",peak,elapsed,received,created,finalized);
  return ok?0:1;
}
