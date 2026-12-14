#include <stdio.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
static GThread *owner;
#if !GST_CHECK_VERSION(1,28,0)
/* 1.26 only: no consumer until all tracks parked, one callback per buffer. */
static guint64 gst_app_sink_get_current_level_buffers(GstAppSink *sink){
  guint n=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(sink),"n"))+(g_thread_self()!=owner);
  g_object_set_data(G_OBJECT(sink),"n",GUINT_TO_POINTER(n));
  return n;
}
#endif
#include "c545d_entry_barrier_ci.h"
int main(void){
 owner=g_thread_self();gst_init(NULL,NULL);
 for(int mode=0;mode<3;mode++){
 GstElement *p=gst_pipeline_new(NULL),*s[3],*a[3];
 for(int k=0;k<3;k++){
   a[k]=g_object_new(GST_TYPE_APP_SRC,"is-live",TRUE,NULL);
   s[k]=g_object_new(GST_TYPE_APP_SINK,"sync",FALSE,"async",FALSE,"max-buffers",8u,NULL);
   gst_bin_add_many(GST_BIN(p),a[k],s[k],NULL);
   g_assert(gst_element_link(a[k],s[k]));
 }
 gst_element_set_state(p,GST_STATE_PLAYING);
 EntryBarrier *b=entry_barrier_arm(s);
 for(int j=0;j<3;j++){
   for(int k=2;k>=0;k--){
     if(mode&&k==0&&j>0)continue;
     GstBuffer *buf=gst_buffer_new_allocate(NULL,1,NULL);GST_BUFFER_OFFSET(buf)=10*k+j;
     g_assert(gst_app_src_push_buffer(GST_APP_SRC(a[k]),buf)==GST_FLOW_OK);
   }
   if(j==0){guint64 levels[3];g_assert(entry_barrier_prime(b,levels));}
 }
 g_assert(entry_barrier_wait(b,g_get_monotonic_time()+(mode==2?260000:30000))==!mode);
 for(int j=0;j<3;j++){
   if(j==2)g_assert(entry_barrier_release(&b)==!mode);
   for(int k=0;k<3;k++){
     if(mode&&k==0&&j>0)continue;
     GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(s[k]),j==2?GST_SECOND:0);
     g_assert(sample&&GST_BUFFER_OFFSET(gst_sample_get_buffer(sample))==(guint)(10*k+j));
     gst_sample_unref(sample);
   }
 }
 gst_element_set_state(p,GST_STATE_NULL);gst_object_unref(p);
 }
}
