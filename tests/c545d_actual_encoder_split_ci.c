/* CI-only actual audio encoder, same encoded tee to split and continuous. */
#include <gst/gst.h>
#include <stdio.h>
#include <string.h>
static gboolean selected(GstElement *e, const gchar *path) {
  GstPlugin *p;
  gboolean ok;
  if (!e || !path) return FALSE;
  p=gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(gst_element_get_factory(e)));
  ok=p && gst_plugin_get_filename(p) &&
      !g_ascii_strcasecmp(gst_plugin_get_filename(p),path);
  if (p) gst_object_unref(p);
  return ok;
}
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data) {
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  GstMapInfo map;
  (void)pad;(void)data;
  if(b && gst_buffer_map(b,&map,GST_MAP_READ)) {
    gchar *sum=g_compute_checksum_for_data(G_CHECKSUM_SHA256,map.data,map.size);
    printf("C545D_ENCODER_AU,pts=%" G_GUINT64_FORMAT ",dts=%" G_GUINT64_FORMAT ",duration=%" G_GUINT64_FORMAT ",sha256=%s\n",
        GST_BUFFER_PTS(b),GST_BUFFER_DTS(b),GST_BUFFER_DURATION(b),sum);
    g_free(sum);gst_buffer_unmap(b,&map);
  }
  return GST_PAD_PROBE_OK;
}
int main(int argc,char **argv) {
  GstElement *pipe=NULL,*a=NULL,*split=NULL,*mux=NULL;
  GstBus *bus=NULL;
  GstMessage *msg=NULL;
  GstPad *wire=NULL;
  GError *err=NULL;
  const gchar *tags[]={NULL};
  guint i,opened=0,closed=0;
  int rc=1;
  if (argc!=1 || g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true") ||
      g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted") ||
      g_strcmp0(g_getenv("RUNNER_OS"),"Windows")) return 2;
  setvbuf(stdout,NULL,_IONBF,0);
  gst_init(&argc,&argv);
  if (!gst_meta_register_custom("C545dAACPrerollMeta",tags,NULL,NULL,NULL))
    return 2;
  for (i=0;i<2;++i) {
    gchar *name=g_strdup_printf("part-%02u.mp4",i);
    gboolean exists=g_file_test(name,G_FILE_TEST_EXISTS);
    g_free(name);
    if (exists) return 2;
  }
  if (g_file_test("single.mp4",G_FILE_TEST_EXISTS)) return 2;
  pipe=gst_parse_launch(
      "mp4mux name=one movie-timescale=48000 start-gap-threshold=0 ! filesink location=single.mp4 "
      "splitmuxsink name=s location=part-%02d.mp4 max-size-time=4000000000 max-size-bytes=0 "
      "async-finalize=false reset-muxer=true start-index=0 max-files=0 send-keyframe-requests=true "
      "audiotestsrc num-buffers=199 samplesperbuffer=320 timestamp-offset=123456789 wave=white-noise "
      "! audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 "
      "! audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 "
      "! audioconvert ! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! tee name=a "
      "a. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! one.audio_0 "
      "a. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! s.audio_0 "
      "videotestsrc num-buffers=120 timestamp-offset=123456789 pattern=ball ! video/x-raw,format=I420,width=160,height=90,framerate=15/1 "
      "! x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 "
      "! h264parse ! tee name=vt "
      "vt. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! one.video_0 "
      "vt. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! s.video",&err);
  if (!pipe || err) goto done;
  split=gst_bin_get_by_name(GST_BIN(pipe),"s");
  a=gst_bin_get_by_name(GST_BIN(pipe),"a");
  /* Request-pad linking already created the actual synchronous muxer. */
  mux=split ? gst_bin_get_by_name(GST_BIN(split),"muxer") : NULL;
  if (!a || !split || !mux ||
      !selected(split,g_getenv("C545D_SPLIT_EXPECT")) ||
      !selected(mux,g_getenv("C545D_QTMUX_EXPECT"))) goto done;
  g_object_set(mux,"movie-timescale",48000u,"start-gap-threshold",(guint64)0,NULL);
  g_object_set_data(G_OBJECT(split),"c545d-ci-rollover-enable",GINT_TO_POINTER(1));
  wire=gst_element_get_static_pad(a,"sink");
  if(!wire || !gst_pad_add_probe(wire,GST_PAD_PROBE_TYPE_BUFFER,observe,NULL,NULL)) goto done;
  if (gst_element_set_state(pipe,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE) goto done;
  bus=gst_element_get_bus(pipe);
  {
    gint64 until=g_get_monotonic_time()+60*G_TIME_SPAN_SECOND;
    while (g_get_monotonic_time()<until) {
      const GstStructure *s;
      msg=gst_bus_timed_pop_filtered(bus,GST_SECOND,
          GST_MESSAGE_EOS|GST_MESSAGE_ERROR|GST_MESSAGE_ELEMENT);
      if (!msg) continue;
      if (GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR) {
        gchar *debug=NULL;
        gst_message_parse_error(msg,&err,&debug);
        if (debug) fprintf(stderr,"%s\n",debug);
        g_free(debug);goto done;
      }
      if (GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS) {
        if (opened!=2 || closed!=2) goto done;
        printf("C545D_ACTUAL_ENCODER_SPLIT_EOS,opened=%u,closed=%u,publication=0\n",opened,closed);
        rc=0;goto done;
      }
      s=gst_message_get_structure(msg);
      if (GST_MESSAGE_SRC(msg)==GST_OBJECT(split) && s) {
        if (gst_structure_has_name(s,"splitmuxsink-fragment-opened")) ++opened;
        if (gst_structure_has_name(s,"splitmuxsink-fragment-closed")) ++closed;
      }
      gst_message_unref(msg);msg=NULL;
    }
  }
done:
  if(pipe) gst_element_set_state(pipe,GST_STATE_NULL);
  if(err){fprintf(stderr,"%s\n",err->message);g_error_free(err);}
  if(msg) gst_message_unref(msg);
  if(bus) gst_object_unref(bus);
  if(wire) gst_object_unref(wire);
  if(mux) gst_object_unref(mux);
  if(a) gst_object_unref(a);
  if(split) gst_object_unref(split);
  if(pipe) gst_object_unref(pipe);
  return rc;
}
