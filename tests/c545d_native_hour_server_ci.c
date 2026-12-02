/*
 * CI ONLY: finite, private, dual RTSP media source for exercising an
 * unmodified production-equivalent Record.ps1 source mirror.
 * Only 127.0.0.1:554 /stream1 /stream6; synthetic H264 + PCMA.
 * Never uploads media, authenticates cameras, changes host settings,
 * or runs outside a Windows GitHub Actions job.
 *
 * Unlike the separately proven endless RTSP fixture, BOTH media streams
 * terminate naturally after 4000 seconds. The only purpose is to
 * observe whether an unmodified recorder can finalize with end-of-stream
 * from a synthetic RTSP source; do not conflate this with GUI Ctrl+C EOS.
 */
#include <gst/gst.h>
#include <gst/rtsp-server/rtsp-server.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Normal CI contract remains 330 H264 frames / 550 PCMA buffers (~22s).
 * Dedicated GUI resource-observation build extends BOTH tracks to ~60s,
 * so Ctrl+C occurs while media is still live, never from source EOF. */
#ifdef C545D_CI_RTSP_STEADY
#define C545D_VIDEO_BUFFERS "900"
#define C545D_AUDIO_BUFFERS "1500"
#else
#define C545D_VIDEO_BUFFERS "60000"
#define C545D_AUDIO_BUFFERS "100000"
#endif

/* Opt-in source identity build only. Preserve original moving patterns
 * for existing GUI and resource tests. Distinct tones survive PCMA. */
#ifdef C545D_CI_RTSP_IDENTITY
#define C545D_WIDE_PATTERN "red"
#define C545D_TELE_PATTERN "blue"
#define C545D_WIDE_FREQ "440"
#define C545D_TELE_FREQ "880"
#else
#define C545D_WIDE_PATTERN "smpte"
#define C545D_TELE_PATTERN "ball"
#define C545D_WIDE_FREQ "440"
#define C545D_TELE_FREQ "440"
#endif

#ifdef C545D_CI_RTSP_SYNC
#include "c545d_native_hour_source_ci.h"
#define SYNC_VIDEO " ! identity name=syncv "
#define SYNC_AUDIO " ! identity name=synca "
#else
#define SYNC_VIDEO " "
#define SYNC_AUDIO " "
#endif

static void
on_media_configure(GstRTSPMediaFactory *factory, GstRTSPMedia *media, gpointer user_data)
{
  const char *mount=(const char*)user_data;
  (void) factory;
  (void) media;
#ifdef C545D_CI_RTSP_SYNC
  sync_media(media,strcmp(mount,"stream1")==0);
#endif
  /* Fixed-safe CI-only evidence of actual RTSP session construction. */
  g_print("C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream=%s,real_camera=0\n", mount);
  fflush(stdout);
}

static int run_server(void)
{
  GstRTSPServer *server;
  GstRTSPMountPoints *mounts;
  GstRTSPMediaFactory *wide, *tele;
  GMainLoop *loop;
  guint id;
  const gchar *wide_format=!g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1")?",format=S16LE":"";
  gchar *wide_launch = g_strdup_printf(
    "( videotestsrc is-live=true num-buffers=" C545D_VIDEO_BUFFERS " pattern=" C545D_WIDE_PATTERN " "
    "! video/x-raw,format=I420,width=1280,height=720,framerate=15/1" SYNC_VIDEO
    "! x264enc speed-preset=ultrafast tune=zerolatency key-int-max=30 "
    "! h264parse ! rtph264pay config-interval=1 pt=96 name=pay0 "
    "audiotestsrc is-live=true num-buffers=" C545D_AUDIO_BUFFERS " samplesperbuffer=320 wave=sine freq=" C545D_WIDE_FREQ " "
    "! audio/x-raw,rate=8000,channels=1%s" SYNC_AUDIO
    "! audioconvert ! alawenc ! rtppcmapay pt=8 name=pay1 )",wide_format);
  const char *tele_launch =
    "( videotestsrc is-live=true num-buffers=" C545D_VIDEO_BUFFERS " pattern=" C545D_TELE_PATTERN " "
    "! video/x-raw,format=I420,width=1280,height=720,framerate=15/1" SYNC_VIDEO
    "! x264enc speed-preset=ultrafast tune=zerolatency key-int-max=30 "
    "! h264parse ! rtph264pay config-interval=1 pt=96 name=pay0 "
    "audiotestsrc is-live=true num-buffers=" C545D_AUDIO_BUFFERS " samplesperbuffer=320 wave=sine freq=" C545D_TELE_FREQ " "
    "! audio/x-raw,rate=8000,channels=1" SYNC_AUDIO
    "! audioconvert ! alawenc ! rtppcmapay pt=8 name=pay1 )";
  server = gst_rtsp_server_new();
  gst_rtsp_server_set_address(server, "127.0.0.1");
  gst_rtsp_server_set_service(server, "554");
  mounts = gst_rtsp_server_get_mount_points(server);
  wide = gst_rtsp_media_factory_new();
  tele = gst_rtsp_media_factory_new();
#ifdef C545D_CI_RTSP_SYNC
#ifdef G_OS_WIN32
  if(!upstream_configure())return 3;
#endif
  sync_clock=gst_system_clock_obtain();
  truth_origin=gst_clock_get_time(sync_clock);
  gst_rtsp_media_factory_set_clock(wide,sync_clock);
  gst_rtsp_media_factory_set_clock(tele,sync_clock);
#endif
  gst_rtsp_media_factory_set_launch(wide, wide_launch);
  g_free(wide_launch);
  gst_rtsp_media_factory_set_launch(tele, tele_launch);
  g_signal_connect(wide, "media-configure", G_CALLBACK(on_media_configure), "stream1");
  g_signal_connect(tele, "media-configure", G_CALLBACK(on_media_configure), "stream6");
  gst_rtsp_mount_points_add_factory(mounts, "/stream1", wide);
  gst_rtsp_mount_points_add_factory(mounts, "/stream6", tele);
  g_object_unref(mounts);
  id = gst_rtsp_server_attach(server, NULL);
  if (id == 0) {
    g_print("C545D_FINITE_RTSP_SERVER,ready=0,reason=BIND_FAILED,real_camera=0\n");
    fflush(stdout);
    g_object_unref(server);
    return 3;
  }
  g_print("C545D_FINITE_RTSP_SERVER,ready=1,loopback_only=1,port=554,streams=2,video_frames_per_stream=%s,pcma_buffers_per_stream=%s,real_camera=0\n", C545D_VIDEO_BUFFERS, C545D_AUDIO_BUFFERS);
  fflush(stdout);
  loop = g_main_loop_new(NULL,FALSE);
#ifdef C545D_CI_RTSP_SYNC
  g_timeout_add(100,truth_poll,NULL);
#ifdef G_OS_WIN32
  if(upstream_target<3)g_timeout_add(200,upstream_poll,NULL);
#endif
#endif
  g_main_loop_run(loop);
  g_main_loop_unref(loop);
  g_source_remove(id);
  g_object_unref(server);
  return 0;
}

int main(int argc, char **argv)
{
  const char *ci=getenv("GITHUB_ACTIONS");
  const char *os=getenv("RUNNER_OS");
  if (!ci || !os || strcmp(ci,"true") != 0 ||
      strcmp(os,"Windows") != 0) return 3;
#ifdef C545D_CI_RTSP_SYNC
  if(g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
#endif
  if (argc != 2 || strcmp(argv[1],"server") != 0) return 3;
  gst_init(&argc,&argv);
  return run_server();
}
