/* Local unit test of the independent reader. Input is a one-second synthetic
 * 2560x720 I420 15fps H.264 / mono 48kHz AAC MP4, never camera media. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>
enum { NORMAL, BETWEEN_POLLS, NO_EOS, ERROR_FIRST, ERROR_LAST };
static int scenario;
static gboolean scheduled;
static gboolean scheduled_eos(GstAppSink *sink){
  gboolean done=gst_app_sink_is_eos(sink);
  if(!done||scheduled||scenario==NORMAL||g_strcmp0(GST_OBJECT_NAME(sink),"a"))return done;
  /* run() checks video first. Both queues are now drained. Model a poll
   * just before the last sink receives EOS, then let the real bus catch up. */
  GstElement *pipeline=GST_ELEMENT(gst_object_get_parent(GST_OBJECT(sink)));
  GstBus *bus=gst_element_get_bus(pipeline);
  GstMessage *eos=gst_bus_timed_pop_filtered(bus,GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  g_assert_nonnull(eos);
  g_assert_cmpint(GST_MESSAGE_TYPE(eos),==,GST_MESSAGE_EOS);
  GError *error=g_error_new_literal(GST_STREAM_ERROR,GST_STREAM_ERROR_FAILED,"test error");
  if(scenario==ERROR_FIRST)gst_bus_post(bus,gst_message_new_error(GST_OBJECT(pipeline),error,NULL));
  if(scenario==NO_EOS)gst_message_unref(eos);
  else gst_bus_post(bus,eos);
  if(scenario==ERROR_LAST)gst_bus_post(bus,gst_message_new_error(GST_OBJECT(pipeline),error,NULL));
  g_error_free(error);
  gst_object_unref(bus);
  gst_object_unref(pipeline);
  scheduled=TRUE;
  return FALSE;
}
#define gst_app_sink_is_eos scheduled_eos
#define main hosted_reader_main
#include "c545d_native_short_content_ci.c"
#undef main
#undef gst_app_sink_is_eos
int main(int argc,char **argv){
  if(argc!=2)return 2;
  gst_init(NULL,NULL);
  ids_only=report_all_ids=TRUE;
  Timing control[2]={{0}};
  int failed=0;
  for(scenario=NORMAL;scenario<=ERROR_LAST;scenario++){
    Mark marks[3]={{0}};
    Timing timing[2]={{0}};
    scheduled=FALSE;
    gboolean ok=run(argv[1],marks,timing);
    if(!scenario){
      control[0]=timing[0];control[1]=timing[1];
      g_assert_cmpuint(control[0].units,==,15);
      g_assert_cmpuint(control[1].units,>,0);
    }
    fprintf(stderr,"scenario=%d scheduled=%d ok=%d video=%u audio=%u samples=%llu\n",
      scenario,scheduled,ok,timing[0].buffers,timing[1].buffers,(unsigned long long)timing[1].units);
    if((scenario&&!scheduled)||ok!=(scenario<=BETWEEN_POLLS))failed++;
    for(int k=0;k<2;k++)
      if(timing[k].buffers!=control[k].buffers||timing[k].units!=control[k].units)failed++;
  }
  gst_deinit();
  return failed?1:0;
}
