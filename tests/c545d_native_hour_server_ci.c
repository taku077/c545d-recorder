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

#if defined(C545D_CI_RTSP_SYNC) && defined(G_OS_WIN32)
/* Hosted-only fault: preserve SDP, preroll and RTP-Info. Replace only the
 * wide PCMA TCP transport's callbacks after SETUP, before PLAY. This
 * suppresses RTP AND RTCP at the client send boundary, not at the payloader.
 * The first dropped item is logged once; no media bytes or channel IDs. */
static gboolean startup_silence;
static gint startup_rtp_dropped,startup_rtcp_dropped;
static void startup_silence_count(gpointer data,guint n){
  gint *counter=data;
  if(n&&g_atomic_int_add(counter,(gint)n)==0){
    g_print("C545D_STARTUP_SOURCE_DROP,kind=%s,positive=1,publication=0\n",
      counter==&startup_rtp_dropped?"rtp":"rtcp");fflush(stdout);
  }
}
static gboolean startup_drop_one(GstBuffer *buffer,guint8 channel,gpointer data){
  (void)channel;if(!buffer)return FALSE;startup_silence_count(data,1);return TRUE;
}
static gboolean startup_drop_list(GstBufferList *list,guint8 channel,gpointer data){
  (void)channel;if(!list)return FALSE;startup_silence_count(data,gst_buffer_list_length(list));return TRUE;
}
/* The public callback API shares user_data between RTP and RTCP. Use
 * separate wrappers rather than inferring kind from an interleaved number. */
static gboolean startup_drop_rtp(GstBuffer *b,guint8 c,gpointer unused){
  (void)unused;return startup_drop_one(b,c,&startup_rtp_dropped);
}
static gboolean startup_drop_rtcp(GstBuffer *b,guint8 c,gpointer unused){
  (void)unused;return startup_drop_one(b,c,&startup_rtcp_dropped);
}
static gboolean startup_drop_rtp_list(GstBufferList *b,guint8 c,gpointer unused){
  (void)unused;return startup_drop_list(b,c,&startup_rtp_dropped);
}
static gboolean startup_drop_rtcp_list(GstBufferList *b,guint8 c,gpointer unused){
  (void)unused;return startup_drop_list(b,c,&startup_rtcp_dropped);
}
static void startup_silence_setup(GstRTSPClient *client,GstRTSPContext *ctx,gpointer unused){
  (void)client;(void)unused;
  if(!ctx||!ctx->media||!ctx->stream||!ctx->trans||
     !g_object_get_data(G_OBJECT(ctx->media),"c545d-ci-wide")||
     gst_rtsp_stream_get_index(ctx->stream)!=1)return;
  const GstRTSPTransport *transport=gst_rtsp_stream_transport_get_transport(ctx->trans);
  if(!transport||transport->lower_transport!=GST_RTSP_LOWER_TRANS_TCP){
    g_print("C545D_STARTUP_SOURCE_ATTACH_FAIL\n");fflush(stdout);return;
  }
  gst_rtsp_stream_transport_set_callbacks(ctx->trans,startup_drop_rtp,startup_drop_rtcp,NULL,NULL);
  gst_rtsp_stream_transport_set_list_callbacks(ctx->trans,startup_drop_rtp_list,startup_drop_rtcp_list,NULL,NULL);
  g_print("C545D_STARTUP_SOURCE_ATTACHED,wide_audio=1,tcp=1,rtp=1,rtcp=1,publication=0\n");fflush(stdout);
}
static void startup_silence_client(GstRTSPServer *server,GstRTSPClient *client,gpointer unused){
  (void)server;(void)unused;
  g_signal_connect(client,"setup-request",G_CALLBACK(startup_silence_setup),NULL);
}
#endif

#if defined(C545D_CI_RTSP_SYNC) && defined(C545D_CI_PERSISTENT_UDP_CONTROL)
#include <gio/gio.h>
/* Phase30 only: retain a single fixture-owned loopback socket across
 * RTSP media instances. Never allow two active udpsrc readers. */
static GSocket *control_socket;
static GstElement *control_previous;
static GMutex control_lock;
static guint control_attached;
static gboolean control_enabled(void){
  return !g_strcmp0(g_getenv("C545D_CI_PERSISTENT_UDP"),"1");
}
static gboolean control_socket_attach(GstRTSPMedia *media){
  GstElement *bin=gst_rtsp_media_get_element(media);
  GstElement *src=bin?gst_bin_get_by_name_recurse_up(GST_BIN(bin),"continuous_rx"):NULL;
  if(bin)gst_object_unref(bin);
  gboolean ok=FALSE;GError *error=NULL;
  g_mutex_lock(&control_lock);
  if(!src||control_attached>=2)goto done;
  if(control_previous){
    GstState state=GST_STATE_VOID_PENDING,pending=GST_STATE_VOID_PENDING;
    if(gst_element_get_state(control_previous,&state,&pending,0)!=GST_STATE_CHANGE_SUCCESS||
       state>GST_STATE_READY||pending!=GST_STATE_VOID_PENDING)goto done;
  }
  if(!control_socket){
    GInetAddress *ip=g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    GSocketAddress *addr=g_inet_socket_address_new(ip,15554);
    g_object_unref(ip);
    control_socket=g_socket_new(G_SOCKET_FAMILY_IPV4,G_SOCKET_TYPE_DATAGRAM,G_SOCKET_PROTOCOL_UDP,&error);
    gboolean bound=control_socket&&g_socket_bind(control_socket,addr,FALSE,&error);
    g_object_unref(addr);
    if(!bound)goto done;
  }
  if(g_socket_is_closed(control_socket))goto done;
  g_object_set(src,"socket",control_socket,"close-socket",FALSE,NULL);
  GSocket *readback=NULL;gboolean close=TRUE;
  g_object_get(src,"socket",&readback,"close-socket",&close,NULL);
  ok=readback==control_socket&&!close;
  if(readback)g_object_unref(readback);
  if(ok){
    if(control_previous)gst_object_unref(control_previous);
    control_previous=gst_object_ref(src);
    control_attached++;
    g_print("C545D_CONTINUOUS_SOCKET_ATTACH,generation=%u,previous_inactive=1,retained=1,publication=0\n",control_attached);
  }
done:
  if(error)g_error_free(error);
  if(!ok)g_print("C545D_CONTINUOUS_SOURCE_ERROR,reason=socket_control\n");
  fflush(stdout);
  g_mutex_unlock(&control_lock);
  if(src)gst_object_unref(src);
  return ok;
}
#endif

static void
on_media_configure(GstRTSPMediaFactory *factory, GstRTSPMedia *media, gpointer user_data)
{
  const char *mount=(const char*)user_data;
  (void) factory;
  (void) media;
#ifdef C545D_CI_RTSP_SYNC
#ifdef G_OS_WIN32
  if(startup_silence&&!strcmp(mount,"stream1"))
    g_object_set_data(G_OBJECT(media),"c545d-ci-wide",GINT_TO_POINTER(1));
#endif
#ifdef C545D_CI_PERSISTENT_UDP_CONTROL
  if(control_enabled()&&!strcmp(mount,"stream1")&&
     (!continuous_audio||!control_socket_attach(media)))return;
#endif
  if(continuous_audio&&!strcmp(mount,"stream1")&&!continuous_start()){
    g_print("C545D_CONTINUOUS_SOURCE_ERROR,reason=start\n");fflush(stdout);
  }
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
  const gchar *wide_audio="audiotestsrc is-live=true num-buffers=" C545D_AUDIO_BUFFERS " samplesperbuffer=320 wave=sine freq=" C545D_WIDE_FREQ " ";
#ifdef C545D_CI_RTSP_SYNC
  continuous_audio=!g_strcmp0(g_getenv("C545D_CI_CONTINUOUS_AUDIO"),"1");
  if(continuous_audio){
    if(g_strcmp0(wide_format,",format=S16LE"))return 3;
    wide_audio="udpsrc name=continuous_rx address=127.0.0.1 port=15554 reuse=false "
      "caps=\"application/x-rtp,media=audio,clock-rate=8000,encoding-name=L16,channels=1,payload=96\" "
      "! rtpjitterbuffer name=continuous_jitter latency=50 mode=none ! rtpL16depay ! audioconvert ";
  }
#endif
  gchar *wide_launch = g_strdup_printf(
    "( videotestsrc is-live=true num-buffers=" C545D_VIDEO_BUFFERS " pattern=" C545D_WIDE_PATTERN " "
    "! video/x-raw,format=I420,width=1280,height=720,framerate=15/1" SYNC_VIDEO
    "! x264enc speed-preset=ultrafast tune=zerolatency key-int-max=30 "
    "! h264parse ! rtph264pay config-interval=1 pt=96 name=pay0 "
    "%s"
    "! audio/x-raw,rate=8000,channels=1%s" SYNC_AUDIO
    "! audioconvert ! alawenc ! rtppcmapay pt=8 name=pay1 )",wide_audio,wide_format);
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
  startup_silence=!g_strcmp0(g_getenv("C545D_CI_STARTUP_SILENCE"),"1");
  if(startup_silence){
    if(upstream_target<3)return 3;
    g_signal_connect(server,"client-connected",G_CALLBACK(startup_silence_client),NULL);
  }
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
#ifdef C545D_CI_RTSP_SYNC
  if(continuous_pipeline){gst_element_set_state(continuous_pipeline,GST_STATE_NULL);gst_object_unref(continuous_pipeline);}
#endif
  g_source_remove(id);
  g_object_unref(server);
#if defined(C545D_CI_RTSP_SYNC) && defined(C545D_CI_PERSISTENT_UDP_CONTROL)
  if(control_previous)gst_object_unref(control_previous);
  if(control_socket){g_socket_close(control_socket,NULL);g_object_unref(control_socket);}
#endif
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
