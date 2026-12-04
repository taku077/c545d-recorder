/* Hosted-only actual native qtmux candidate; no recorder/camera input. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/audio/gstaudiometa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static guint64 ns(guint64 samples) {
  return gst_util_uint64_scale_round(samples, GST_SECOND, 48000);
}

int main(int argc, char **argv) {
  GstElement *pipeline = NULL, *source = NULL, *mux = NULL;
  GstPlugin *plugin = NULL;
  const gchar *tags[] = { NULL };
  const gchar *expected = g_getenv("C545D_QTMUX_EXPECT");
  GstBus *bus = NULL;
  GstMessage *msg = NULL;
  GError *err = NULL;
  GstCaps *caps = NULL;
  gchar *description = NULL;
  int rc = 1;
  guint i, count, first, audio_offset, video_offset;
  gboolean preroll;
  guint offset, scale;
  if (argc != 5 || !expected || g_strcmp0(g_getenv("GITHUB_ACTIONS"), "true") ||
      g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"), "github-hosted") ||
      g_strcmp0(g_getenv("RUNNER_OS"), "Windows")) return 2;
  gst_init(&argc, &argv);
  if (strcmp(argv[1], "plain") == 0) preroll = FALSE;
  else if (strcmp(argv[1], "marked") == 0) preroll = TRUE;
  else return 2;
  offset = (guint) strtoul(argv[3], NULL, 10);
  scale = (guint) strtoul(argv[4], NULL, 10);
  if ((offset != 0 && offset != 512 && offset != 1024) ||
      (scale != 3000 && scale != 48000) ||
      strchr(argv[2], '/') || strchr(argv[2], '\\') ||
      !g_str_has_suffix(argv[2], ".mp4")) return 2;
  if (preroll && !gst_meta_register_custom("C545dAACPrerollMeta", tags, NULL, NULL, NULL))
    return 2;
  if (g_file_test(argv[2], G_FILE_TEST_EXISTS)) return 2;
  count = preroll ? 188 : 187;
  first = preroll ? 9 : 10;
  audio_offset = preroll ? 0 : offset;
  video_offset = preroll ? 1024-offset : 0;
  description = g_strdup_printf(
      "mp4mux name=m movie-timescale=%u start-gap-threshold=0 ! filesink location=%s "
      "appsrc name=a format=time is-live=false block=false ! queue "
      "max-size-time=0 max-size-bytes=0 max-size-buffers=0 ! m.audio_0 "
      "videotestsrc num-buffers=60 timestamp-offset=%" G_GUINT64_FORMAT " "
      "! video/x-raw,format=I420,width=160,height=90,framerate=15/1 "
      "! x264enc tune=zerolatency speed-preset=medium key-int-max=60 "
      "! h264parse ! queue ! m.video_0", scale, argv[2], ns(video_offset));
  pipeline = gst_parse_launch(description, &err);
  if (!pipeline || err) goto done;
  mux = gst_bin_get_by_name(GST_BIN(pipeline), "m");
  if (!mux) goto done;
  plugin = gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(gst_element_get_factory(mux)));
  if (!plugin || !gst_plugin_get_filename(plugin) ||
      g_ascii_strcasecmp(gst_plugin_get_filename(plugin), expected)) {
    fprintf(stderr, "Unexpected mux plugin path\n");
    goto done;
  }
  source = gst_bin_get_by_name(GST_BIN(pipeline), "a");
  if (!source) goto done;
  caps = gst_caps_from_string("audio/mpeg,mpegversion=(int)4,stream-format=(string)raw,"
                            "framed=(boolean)true,rate=(int)48000,channels=(int)1,"
                            "codec_data=(buffer)1188");
  if (!caps) goto done;
  gst_app_src_set_caps(GST_APP_SRC(source), caps);
  gst_app_src_set_stream_type(GST_APP_SRC(source), GST_APP_STREAM_TYPE_STREAM);
  if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) goto done;
  for (i=0; i<count; i++) {
    gchar *path = g_strdup_printf("packet-%03u.bin", first+i);
    gchar *bytes = NULL;
    gsize size = 0;
    GstBuffer *b;
    guint64 t = audio_offset + (guint64)i*1024;
    gboolean loaded = g_file_get_contents(path, &bytes, &size, &err);
    g_free(path);
    if (!loaded || size == 0 || size > 8192) { g_free(bytes); goto done; }
    b = gst_buffer_new_allocate(NULL, size, NULL);
    if (!b) { g_free(bytes); goto done; }
    if (gst_buffer_fill(b, 0, bytes, size) != size) {
      g_free(bytes); gst_buffer_unref(b); goto done;
    }
    g_free(bytes);
    GST_BUFFER_PTS(b) = ns(t);
    GST_BUFFER_DTS(b) = ns(t);
    GST_BUFFER_DURATION(b) = ns(t+1024)-ns(t);
    if (preroll && i == 0 &&
        (!gst_buffer_add_audio_clipping_meta(b, GST_FORMAT_DEFAULT, 1024, 0) ||
         !gst_buffer_add_custom_meta(b, "C545dAACPrerollMeta"))) {
      gst_buffer_unref(b); goto done;
    }
    if (gst_app_src_push_buffer(GST_APP_SRC(source), b) != GST_FLOW_OK) goto done;
  }
  if (gst_app_src_end_of_stream(GST_APP_SRC(source)) != GST_FLOW_OK) goto done;
  bus = gst_element_get_bus(pipeline);
  msg = gst_bus_timed_pop_filtered(bus, 30*GST_SECOND,
                                   GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  if (!msg || GST_MESSAGE_TYPE(msg) != GST_MESSAGE_EOS) {
    if (msg) {
      gchar *debug = NULL;
      gst_message_parse_error(msg, &err, &debug);
      g_free(debug);
    }
    goto done;
  }
  printf("C545D_AAC_MUX_FIXTURE_EOS,mode=%s,packets=%u,publication=0\n", argv[1], count);
  rc = 0;
done:
  if (pipeline) gst_element_set_state(pipeline, GST_STATE_NULL);
  if (err) { fprintf(stderr, "%s\n", err->message); g_error_free(err); }
  if (msg) gst_message_unref(msg);
  if (bus) gst_object_unref(bus);
  if (caps) gst_caps_unref(caps);
  if (plugin) gst_object_unref(plugin);
  if (mux) gst_object_unref(mux);
  if (source) gst_object_unref(source);
  if (pipeline) gst_object_unref(pipeline);
  g_free(description);
  return rc;
}
