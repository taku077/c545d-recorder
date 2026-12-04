/* CI-only finite admitted media: reject invalid prefix, preserve original AU. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
#include <string.h>
static guint64 ns(guint64 samples) {
  return gst_util_uint64_scale_round(samples, GST_SECOND, 48000);
}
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
int main(int argc,char **argv) {
  GstElement *pipe=NULL,*a=NULL,*split=NULL,*mux=NULL;
  GstBus *bus=NULL;
  GstMessage *msg=NULL;
  GstCaps *caps=NULL;
  GError *err=NULL;
  const gchar *tags[]={NULL};
  guint i,opened=0,closed=0,refused=0;
  const guint64 generation=G_GUINT64_CONSTANT(4294967303);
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
      "appsrc name=a format=time is-live=false block=false ! tee name=at "
      "at. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! one.audio_0 "
      "at. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! s.audio_0 "
      "videotestsrc num-buffers=120 pattern=ball ! video/x-raw,format=I420,width=160,height=90,framerate=15/1 "
      "! x264enc tune=zerolatency speed-preset=medium key-int-max=60 "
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
  g_object_set_data_full(G_OBJECT(split),"c545d-ci-recording-generation",
      g_memdup2(&generation,sizeof(generation)),g_free);
  g_object_set_data(G_OBJECT(split),"c545d-ci-rollover-enable",GINT_TO_POINTER(1));
  g_object_set_data(G_OBJECT(mux),"c545d-ci-preserve-discont",GINT_TO_POINTER(1));
  caps=gst_caps_from_string("audio/mpeg,mpegversion=(int)4,stream-format=(string)raw,"
      "framed=(boolean)true,rate=(int)48000,channels=(int)1,codec_data=(buffer)1188");
  if (!caps) goto done;
  gst_app_src_set_caps(GST_APP_SRC(a),caps);
  if (gst_element_set_state(pipe,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE) goto done;
  for (i=0;i<375;++i) {
    gchar *name=g_strdup_printf("au-%03u.bin",i),*data=NULL;
    gsize size=0;
    GstBuffer *b;
    gboolean loaded=g_file_get_contents(name,&data,&size,&err);
    g_free(name);
    if (!loaded || !size || size>8192) {g_free(data);goto done;}
    b=gst_buffer_new_allocate(NULL,size,NULL);
    if (!b || gst_buffer_fill(b,0,data,size)!=size) {
      if(b) gst_buffer_unref(b);
      g_free(data);goto done;
    }
    g_free(data);
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=ns((guint64)i*1024);
    GST_BUFFER_DURATION(b)=ns((guint64)(i+1)*1024)-ns((guint64)i*1024);
    if(i==188) GST_BUFFER_FLAG_SET(b,GST_BUFFER_FLAG_DISCONT);
    if (gst_app_src_push_buffer(GST_APP_SRC(a),b)!=GST_FLOW_OK) goto done;
  }
  if (gst_app_src_end_of_stream(GST_APP_SRC(a))!=GST_FLOW_OK) goto done;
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
        if (opened!=2 || closed!=2 || refused!=1 ||
            g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-sealed") ||
            g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-last")) goto done;
        if(gst_element_set_state(pipe,GST_STATE_NULL)!=GST_STATE_CHANGE_SUCCESS ||
           gst_element_get_state(pipe,NULL,NULL,5*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS ||
           g_object_get_data(G_OBJECT(mux),"c545d-ci-fragment-identity")) goto done;
        printf("C545D_PREFIX_PRESERVE_EOS,opened=%u,closed=%u,refused=%u,publication=0\n",opened,closed,refused);
        rc=0;goto done;
      }
      s=gst_message_get_structure(msg);
      if (s && gst_structure_has_name(s,"c545d-ci-prefix-refused-original-queued")) {
        guint64 pts=0,notice_generation=0;
        guint id=0;
        if(GST_MESSAGE_SRC(msg)!=GST_OBJECT(mux) || refused ||
           !gst_structure_get_uint64(s,"generation",&notice_generation) || notice_generation!=generation ||
           !gst_structure_get_uint(s,"fragment-id",&id) || id!=1 ||
           !gst_structure_get_uint64(s,"pts",&pts) || pts!=ns(188*1024) ||
           closed!=1) goto done;
        ++refused;
        printf("C545D_PREFIX_REFUSED_ORIGINAL_QUEUED,pts=%" G_GUINT64_FORMAT ",generation=%" G_GUINT64_FORMAT ",fragment_id=%u,publication=0\n",pts,notice_generation,id);
      }
      if (GST_MESSAGE_SRC(msg)==GST_OBJECT(split) && s) {
        if (gst_structure_has_name(s,"splitmuxsink-fragment-opened")) {
          guint id=0;if(!gst_structure_get_uint(s,"fragment-id",&id)||id!=opened)goto done;
          ++opened;
        }
        if (gst_structure_has_name(s,"splitmuxsink-fragment-closed")) {
          guint id=0;if(!gst_structure_get_uint(s,"fragment-id",&id)||id!=closed)goto done;
          ++closed;
        }
      }
      gst_message_unref(msg);msg=NULL;
    }
  }
done:
  if(pipe) gst_element_set_state(pipe,GST_STATE_NULL);
  if(err){fprintf(stderr,"%s\n",err->message);g_error_free(err);}
  if(msg) gst_message_unref(msg);
  if(bus) gst_object_unref(bus);
  if(caps) gst_caps_unref(caps);
  if(mux) gst_object_unref(mux);
  if(a) gst_object_unref(a);
  if(split) gst_object_unref(split);
  if(pipe) gst_object_unref(pipe);
  return rc;
}
