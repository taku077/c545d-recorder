/* CI-only same-object EOS/reset/restart and discontinuity refusal. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
#include <string.h>
#include <glib/gstdio.h>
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
  guint i,epoch=0,opened=0,closed=0;
  const gchar *stage="init";
  GstElement *single_sink=NULL;
  gboolean refused=FALSE;
  gchar *sealed[3][2]={{NULL}};
  guint e,j;
  int rc=1;
  if (argc!=1 || g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true") ||
      g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted") ||
      g_strcmp0(g_getenv("RUNNER_OS"),"Windows")) return 2;
  setvbuf(stdout,NULL,_IONBF,0);
  setvbuf(stderr,NULL,_IONBF,0);
  gst_init(&argc,&argv);
  if (!gst_meta_register_custom("C545dAACPrerollMeta",tags,NULL,NULL,NULL))
    return 2;
  for (epoch=0;epoch<3;++epoch) {
    for (i=0;i<2;++i) {
      gchar *name=g_strdup_printf("epoch-%u-part-%02u.mp4",epoch,i);
      gboolean exists=g_file_test(name,G_FILE_TEST_EXISTS);
      g_free(name);
      if (exists) return 2;
    }
    gchar *name=g_strdup_printf("epoch-%u-single.mp4",epoch);
    gboolean exists=g_file_test(name,G_FILE_TEST_EXISTS);
    g_free(name);
    if (exists) return 2;
  }
  stage="parse";
  pipe=gst_parse_launch(
      "mp4mux name=one movie-timescale=48000 start-gap-threshold=0 ! filesink name=reference location=unused-single.mp4 "
      "splitmuxsink name=s location=unused-part-%02d.mp4 max-size-time=4000000000 max-size-bytes=0 "
      "async-finalize=false reset-muxer=true start-index=0 max-files=0 send-keyframe-requests=true "
      "appsrc name=a format=time is-live=false block=false ! tee name=at "
      "at. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! one.audio_0 "
      "at. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! s.audio_0 "
      "videotestsrc num-buffers=120 pattern=ball ! video/x-raw,format=I420,width=160,height=90,framerate=15/1 "
      "! x264enc tune=zerolatency speed-preset=medium key-int-max=60 "
      "! h264parse ! tee name=vt "
      "vt. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! one.video_0 "
      "vt. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! s.video",&err);
  if (!pipe || err) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  split=gst_bin_get_by_name(GST_BIN(pipe),"s");
  a=gst_bin_get_by_name(GST_BIN(pipe),"a");
  single_sink=gst_bin_get_by_name(GST_BIN(pipe),"reference");
  /* Request-pad linking already created the actual synchronous muxer. */
  mux=split ? gst_bin_get_by_name(GST_BIN(split),"muxer") : NULL;
  if (!a || !split || !mux || !single_sink ||
      !selected(split,g_getenv("C545D_SPLIT_EXPECT")) ||
      !selected(mux,g_getenv("C545D_QTMUX_EXPECT"))) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  g_object_set(mux,"movie-timescale",48000u,"start-gap-threshold",(guint64)0,NULL);
  g_object_set_data(G_OBJECT(split),"c545d-ci-rollover-enable",GINT_TO_POINTER(1));
  caps=gst_caps_from_string("audio/mpeg,mpegversion=(int)4,stream-format=(string)raw,"
      "framed=(boolean)true,rate=(int)48000,channels=(int)1,codec_data=(buffer)1188");
  if (!caps) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  gst_app_src_set_caps(GST_APP_SRC(a),caps);
  for (epoch=0;epoch<3;++epoch) {
  stage="epoch-setup";
  gchar *location=g_strdup_printf("epoch-%u-part-%%02d.mp4",epoch);
  gchar *single=g_strdup_printf("epoch-%u-single.mp4",epoch);
  GstElement *actual=gst_bin_get_by_name(GST_BIN(split),"muxer");
  if (actual!=mux) {
    if(actual) gst_object_unref(actual);
    fprintf(stderr,"Muxer object not reused\n");do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  }
  gst_object_unref(actual);
  g_object_set(split,"location",location,NULL);
  g_object_set(single_sink,"location",single,NULL);
  g_free(location);g_free(single);
  opened=closed=0;refused=FALSE;
  gst_app_src_set_caps(GST_APP_SRC(a),caps);
  stage="playing";
  if (gst_element_set_state(pipe,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  stage="push";
  for (i=0;i<375;++i) {
    gchar *name=g_strdup_printf("au-%u-%03u.bin",epoch,i),*data=NULL;
    gsize size=0;
    GstBuffer *b;
    gboolean loaded=g_file_get_contents(name,&data,&size,&err);
    g_free(name);
    if (!loaded || !size || size>8192) {g_free(data);do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);}
    b=gst_buffer_new_allocate(NULL,size,NULL);
    if (!b || gst_buffer_fill(b,0,data,size)!=size) {
      if(b) gst_buffer_unref(b);
      g_free(data);do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
    }
    g_free(data);
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=ns((guint64)i*1024);
    GST_BUFFER_DURATION(b)=ns((guint64)(i+1)*1024)-ns((guint64)i*1024);
    if (epoch==2 && i==188) GST_BUFFER_FLAG_SET(b,GST_BUFFER_FLAG_DISCONT);
    if (gst_app_src_push_buffer(GST_APP_SRC(a),b)!=GST_FLOW_OK) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  }
  if (gst_app_src_end_of_stream(GST_APP_SRC(a))!=GST_FLOW_OK) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  stage="wait-eos";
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
        gboolean expected_refusal=epoch==2 && GST_MESSAGE_SRC(msg)==GST_OBJECT(mux) &&
            err && err->domain==GST_STREAM_ERROR && err->code==GST_STREAM_ERROR_MUX &&
            debug && strstr(debug,"Unqualified synchronous AAC rollover") &&
            closed==1;
        g_free(debug);
        if(expected_refusal) {
          refused=TRUE;
          g_clear_error(&err);
          break;
        }
        do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
      }
      if (GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS) {
        if (epoch==2 || opened!=2 || closed!=2) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
        refused=FALSE;
        break;
      }
      s=gst_message_get_structure(msg);
      if (GST_MESSAGE_SRC(msg)==GST_OBJECT(split) && s) {
        gboolean opening=gst_structure_has_name(s,"splitmuxsink-fragment-opened");
        gboolean closing=gst_structure_has_name(s,"splitmuxsink-fragment-closed");
        if(opening || closing) {
          const gchar *actual=gst_structure_get_string(s,"location");
          gchar *expected=g_strdup_printf("epoch-%u-part-%02u.mp4",epoch,opening?opened:closed);
          gboolean correct=actual && !g_strcmp0(actual,expected);
          fprintf(stderr,"C545D_LIFECYCLE_LOCATION,epoch=%u,opened=%u,closed=%u,name=%s,match=%u\n",
              epoch,opened,closed,actual?actual:"none",(guint)correct);
          g_free(expected);
          if(!correct) goto done;
          if(opening) ++opened; else ++closed;
        }
      }
      gst_message_unref(msg);msg=NULL;
    }
  }
  if (!msg || (epoch<2 && GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS) ||
      (epoch==2 && !refused)) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  gst_message_unref(msg);msg=NULL;
  gst_object_unref(bus);bus=NULL;
  stage="reset";
  if (gst_element_set_state(pipe,GST_STATE_NULL)!=GST_STATE_CHANGE_SUCCESS ||
      gst_element_get_state(pipe,NULL,NULL,5*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)
    do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  stage="carry-check";
  if (g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-enabled") ||
      g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-armed") ||
      g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-sealed") ||
      g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-last") ||
      g_object_get_data(G_OBJECT(mux),"c545d-ci-rollover-caps")) do { fprintf(stderr,"C545D_LIFECYCLE_CHECK_FAIL,line=%d,stage=%s,epoch=%u,opened=%u,closed=%u,refused=%u\n",__LINE__,stage,epoch,opened,closed,(guint)refused); goto done; } while(0);
  /* After NULL, verify earlier closed files survived later epochs unchanged.
   * Bounded, synthetic test files only; never rewrite them. */
  for(e=0;e<=epoch;++e) {
    for(j=0;j<(e==2?1u:2u);++j) {
      gchar *name=g_strdup_printf("epoch-%u-part-%02u.mp4",e,j);
      GStatBuf statbuf;
      gchar *data=NULL,*digest=NULL;
      gsize length=0;
      gboolean good=g_stat(name,&statbuf)==0 && statbuf.st_size>1000 &&
          statbuf.st_size<32000000 && g_file_get_contents(name,&data,&length,NULL) &&
          length==(gsize)statbuf.st_size;
      if(good) digest=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(const guchar *)data,length);
      fprintf(stderr,"C545D_LIFECYCLE_FILE,after_epoch=%u,file=%s,bytes=%" G_GSIZE_FORMAT ",sha256=%s\n",
          epoch,name,length,digest?digest:"invalid");
      g_free(data);g_free(name);
      if(!good || !digest || (e<epoch && (!sealed[e][j] || g_strcmp0(sealed[e][j],digest)))) {
        g_free(digest);goto done;
      }
      if(e==epoch) sealed[e][j]=digest; else g_free(digest);
    }
  }
  printf("C545D_SPLIT_LIFECYCLE,epoch=%u,opened=%u,closed=%u,refused=%u,carry_cleared=1,publication=0\n",
      epoch,opened,closed,(guint)refused);
  }
  rc=0;
done:
  for(e=0;e<3;++e) for(j=0;j<2;++j) g_free(sealed[e][j]);
  if(pipe) gst_element_set_state(pipe,GST_STATE_NULL);
  if(err){fprintf(stderr,"%s\n",err->message);g_error_free(err);}
  if(msg) gst_message_unref(msg);
  if(bus) gst_object_unref(bus);
  if(caps) gst_caps_unref(caps);
  if(single_sink) gst_object_unref(single_sink);
  if(mux) gst_object_unref(mux);
  if(a) gst_object_unref(a);
  if(split) gst_object_unref(split);
  if(pipe) gst_object_unref(pipe);
  return rc;
}
