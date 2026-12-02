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
#include "c545d_native_source_clock_latency_ci.h"
#define SYNC_VIDEO " ! identity name=syncv "
#define SYNC_AUDIO " ! identity name=synca "
#else
#define SYNC_VIDEO " "
#define SYNC_AUDIO " "
#endif

/* Optional independent identity fixture for normal rolling recorder.
 * 16-bit nonwrapping source ordinal, same-process monotonic probe time.
 * Probe entry is NOT a physical exposure timestamp. No media is logged. */
#ifdef C545D_CI_ROLLING_ID
#include <gst/video/video.h>
#define ROLLING_MARK " ! identity name=rollingmark "
typedef struct {guint track,rows;} RollingSourceId;
static GstPadProbeReturn rolling_source_id(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  RollingSourceId *id=data;guint64 now=gst_util_get_timestamp();
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstCaps *caps=gst_pad_get_current_caps(pad);
  GstVideoInfo vi;GstVideoFrame vf={0};
  gboolean ok=b&&caps&&gst_video_info_from_caps(&vi,caps)&&GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&
    GST_VIDEO_INFO_WIDTH(&vi)==1280&&GST_VIDEO_INFO_HEIGHT(&vi)==720&&id->rows<65536&&GST_BUFFER_PTS_IS_VALID(b);
  if(caps)gst_caps_unref(caps);
  if(!ok)goto fail;
  b=gst_buffer_make_writable(b);GST_PAD_PROBE_INFO_DATA(info)=b;
  if(!b||!gst_video_frame_map(&vf,&vi,b,GST_MAP_WRITE))goto fail;
  guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  if(stride<1280){gst_video_frame_unmap(&vf);goto fail;}
  for(guint bit=0;bit<19;bit++){
    guint val=bit==0?1:bit==18?0:bit==17?id->track:(id->rows>>(bit-1))&1u;
    guint x=64+bit*60;
    for(guint yy=48;yy<88;yy++)memset(y+yy*stride+x-20,val?235:16,40);
  }
  gst_video_frame_unmap(&vf);
  g_print("C545D_ROLLING_SOURCE_ID,track=%u,id=%u,probe_ns=%" G_GUINT64_FORMAT ",pts_ns=%" G_GUINT64_FORMAT "\n",id->track,id->rows,now,GST_BUFFER_PTS(b));
  id->rows++;return GST_PAD_PROBE_OK;
fail:
  g_print("C545D_ROLLING_SOURCE_ID_FAIL,track=%u,row=%u\n",id->track,id->rows);return GST_PAD_PROBE_DROP;
}
static void rolling_source_attach(GstRTSPMedia *media,guint track){
  GstElement *bin=gst_rtsp_media_get_element(media);
  GstElement *marker=bin?gst_bin_get_by_name(GST_BIN(bin),"rollingmark"):NULL;
  GstPad *pad=marker?gst_element_get_static_pad(marker,"src"):NULL;
  RollingSourceId *id=g_new0(RollingSourceId,1);id->track=track;
  if(!pad||!gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,rolling_source_id,id,g_free)){
    g_free(id);g_print("C545D_ROLLING_SOURCE_ID_FAIL,track=%u,row=0\n",track);
  }
  if(pad)gst_object_unref(pad);if(marker)gst_object_unref(marker);if(bin)gst_object_unref(bin);
}
#else
#define ROLLING_MARK " "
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
  #ifdef C545D_CI_ROLLING_ID
  rolling_source_attach(media,strcmp(mount,"stream1")!=0);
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
  const char *wide_launch =
    "( videotestsrc is-live=true num-buffers=" C545D_VIDEO_BUFFERS " pattern=" C545D_WIDE_PATTERN " "
    "! video/x-raw,format=I420,width=1280,height=720,framerate=15/1" SYNC_VIDEO ROLLING_MARK
    "! x264enc speed-preset=ultrafast tune=zerolatency key-int-max=30 "
    "! h264parse ! rtph264pay config-interval=1 pt=96 name=pay0 "
    "audiotestsrc is-live=true num-buffers=" C545D_AUDIO_BUFFERS " samplesperbuffer=320 wave=sine freq=" C545D_WIDE_FREQ " "
    "! audio/x-raw,rate=8000,channels=1" SYNC_AUDIO
    "! audioconvert ! alawenc ! rtppcmapay pt=8 name=pay1 )";
  const char *tele_launch =
    "( videotestsrc is-live=true num-buffers=" C545D_VIDEO_BUFFERS " pattern=" C545D_TELE_PATTERN " "
    "! video/x-raw,format=I420,width=1280,height=720,framerate=15/1" SYNC_VIDEO ROLLING_MARK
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
  sync_clock=gst_system_clock_obtain();
  truth_origin=gst_clock_get_time(sync_clock);
  gst_rtsp_media_factory_set_clock(wide,sync_clock);
  gst_rtsp_media_factory_set_clock(tele,sync_clock);
#endif
  gst_rtsp_media_factory_set_launch(wide, wide_launch);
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
#if defined(C545D_CI_RTSP_SYNC) || defined(C545D_CI_ROLLING_ID)
  if(g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
#endif
#if defined(C545D_CI_NATURAL_LATE_CLOCK) && defined(C545D_CI_NATURAL_LATE_ADMIT)
  if(argc==2&&!strcmp(argv[1],"late-selftest")){
    gst_init(NULL,NULL);gboolean ok=late_native_selftest();gst_deinit();return ok?0:1;
  }
#endif
  if (argc != 2 || strcmp(argv[1],"server") != 0) return 3;
  gst_init(&argc,&argv);
  return run_server();
}
