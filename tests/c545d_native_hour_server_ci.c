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

/* Isolated late-SR fault fixture: use one monotonic clock for running
 * time and sender NTP. Anchor its epoch once before any pipeline exists;
 * never rewrite normal SR packets or adjust the clock during recording.
 * This removes the separate wall-clock read in get_current_times(),
 * not a demonstrated camera-clock fix. Keep the default clock untouched. */
typedef struct { GstRTSPMedia parent; } C545dClockMedia;
typedef struct { GstRTSPMediaClass parent_class; } C545dClockMediaClass;
G_DEFINE_TYPE(C545dClockMedia,c545d_clock_media,GST_TYPE_RTSP_MEDIA)
static gboolean c545d_clock_media_setup(GstRTSPMedia *media,GstElement *rtpbin){
  GstRTSPMediaClass *parent=GST_RTSP_MEDIA_CLASS(c545d_clock_media_parent_class);
  if(parent->setup_rtpbin&&!parent->setup_rtpbin(media,rtpbin))return FALSE;
  GParamSpec *p=g_object_class_find_property(G_OBJECT_GET_CLASS(rtpbin),"ntp-time-source");
  if(!p||!G_IS_PARAM_SPEC_ENUM(p))return FALSE;
  GEnumClass *ec=G_ENUM_CLASS(g_type_class_ref(G_PARAM_SPEC_VALUE_TYPE(p)));
  const GEnumValue *v=g_enum_get_value_by_nick(ec,"clock-time");
  gint actual=-1;
  if(v){g_object_set(rtpbin,"ntp-time-source",v->value,NULL);g_object_get(rtpbin,"ntp-time-source",&actual,NULL);}
  gboolean ok=v&&actual==v->value;
  g_type_class_unref(ec);
  g_print("C545D_SOURCE_AUDIO_SR_CLOCK_CONFIG,clock_time=%u,publication=0\n",(guint)ok);fflush(stdout);
  return ok;
}
static void c545d_clock_media_class_init(C545dClockMediaClass *klass){
  GST_RTSP_MEDIA_CLASS(klass)->setup_rtpbin=c545d_clock_media_setup;
}
static void c545d_clock_media_init(C545dClockMedia *media){(void)media;}
static void c545d_clock_media_prepared(GstRTSPMedia *media,gpointer data){
  GstClock *actual=gst_rtsp_media_get_clock(media);
  g_print("C545D_SOURCE_AUDIO_SR_CLOCK_BIND,stream=%s,same=%u,publication=0\n",
    (const gchar*)data,(guint)(actual&&actual==sync_clock));fflush(stdout);
  if(actual)gst_object_unref(actual);
}
static GstClock *c545d_fixture_ntp_clock(void){
  /* gst_system_clock_new is only available from 1.30. Use the existing
   * GObject constructor with 1.28's public clock-type property instead. */
  GstClock *c=g_object_new(GST_TYPE_SYSTEM_CLOCK,"clock-type",GST_CLOCK_TYPE_MONOTONIC,NULL);
  if(!c)return NULL;
  gst_object_ref_sink(c);
  guint64 a=gst_clock_get_internal_time(c);
  gint64 wall=g_get_real_time();
  guint64 b=gst_clock_get_internal_time(c);
  const guint64 offset=G_GUINT64_CONSTANT(2208988800)*GST_SECOND;
  if(!GST_CLOCK_TIME_IS_VALID(a)||!GST_CLOCK_TIME_IS_VALID(b)||b<a||
     b-a>GST_MSECOND||wall<=0||(guint64)wall>(GST_CLOCK_TIME_NONE-offset-1)/GST_USECOND){
    gst_object_unref(c);return NULL;
  }
  guint64 epoch=(guint64)wall*GST_USECOND+offset;
  gst_clock_set_calibration(c,a+(b-a)/2,epoch,1,1);
  guint64 now=gst_clock_get_time(c);
  if(now<epoch||now-epoch>GST_SECOND){gst_object_unref(c);return NULL;}
  g_print("C545D_SOURCE_AUDIO_SR_CLOCK_ANCHOR,monotonic=1,rate=1,bracket_ns=%llu,publication=0\n",
    (unsigned long long)(b-a));fflush(stdout);
  return c;
}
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
/* The bounded trace is enabled in both matched arms on the pinned 1.28.8
 * fixture. The chain's "Pushed packet" means inserted into the jitter queue;
 * the existing src-pad probe separately proves delivery. No payload copies. */
typedef struct {
  guint16 seq[BRIDGE_ROWS];
  guint inserted, overflow, flushes, late_msgs, latency_msgs;
} OldJitterTrace;
static OldJitterTrace old_trace;
static void old_jitter_log(GstDebugCategory *category,GstDebugLevel level,
    const gchar *file,const gchar *function,gint line,GObject *obj,
    GstDebugMessage *message,gpointer jitter){
  if(level<=GST_LEVEL_WARNING)
    gst_debug_log_default(category,level,file,function,line,obj,message,NULL);
  if(obj!=jitter||level!=GST_LEVEL_DEBUG)return;
  if(!strcmp(function,"gst_rtp_jitter_buffer_chain")){
    guint seq;
    if(sscanf(gst_debug_message_get(message),"Pushed packet #%u,",&seq)!=1||seq>G_MAXUINT16)return;
    g_mutex_lock(&bridge_lock);
    if(old_trace.inserted<BRIDGE_ROWS)old_trace.seq[old_trace.inserted++]=(guint16)seq;
    else old_trace.overflow++;
    g_mutex_unlock(&bridge_lock);
  }else if(!strcmp(function,"gst_rtp_jitter_buffer_flush_start")&&
           !strcmp(gst_debug_message_get(message),"Disabling pop on queue")){
    g_mutex_lock(&bridge_lock);old_trace.flushes++;g_mutex_unlock(&bridge_lock);
  }
}
static gboolean old_jitter_message(GstRTSPMedia *media,GstMessage *message,gpointer jitter){
  (void)media;
  const GstStructure *s=gst_message_get_structure(message);
  if(GST_MESSAGE_SRC(message)==jitter&&s&&gst_structure_has_name(s,"drop-msg")){
    guint seq;
    const gchar *reason=gst_structure_get_string(s,"reason");
    if(gst_structure_get_uint(s,"seqnum",&seq)){
      if(!g_strcmp0(reason,"too-late"))old_trace.late_msgs++;
      if(!g_strcmp0(reason,"drop-on-latency"))old_trace.latency_msgs++;
      g_print("C545D_JITTER_DROP,seq=%u,late=%u,latency=%u\n",seq,
        (guint)!g_strcmp0(reason,"too-late"),(guint)!g_strcmp0(reason,"drop-on-latency"));
    }
  }
  return TRUE;
}
static void old_jitter_target(GstRTSPMedia *media,GstState state,gpointer jitter){
  (void)media;(void)jitter;
  if(state!=GST_STATE_NULL)return;
  g_mutex_lock(&bridge_lock);
  guint inserts=old_trace.inserted,rx=bridge[1].n,out=bridge[2].n;
  g_mutex_unlock(&bridge_lock);
  g_print("C545D_JITTER_NULL_REQUEST,inserted=%u,rx=%u,out=%u\n",inserts,rx,out);
}
static void old_jitter_unprepared(GstRTSPMedia *media,gpointer jitter){
  (void)media;
  gst_debug_remove_log_function_by_data(jitter);
  gst_debug_unset_threshold_for_name("rtpjitterbuffer");
  GstStructure *s=NULL;
  gboolean drop_latency=TRUE;
  guint64 pushed=0,late=0,lost=0,duplicates=0;
  g_object_get(jitter,"stats",&s,"drop-on-latency",&drop_latency,NULL);
  gboolean valid=s&&gst_structure_get_uint64(s,"num-pushed",&pushed)&&
    gst_structure_get_uint64(s,"num-late",&late)&&gst_structure_get_uint64(s,"num-lost",&lost)&&
    gst_structure_get_uint64(s,"num-duplicates",&duplicates);
  if(s)gst_structure_free(s);
  /* Old media has completed NULL. Its streaming tasks are quiesced. TX
   * may still grow. Copy only the first TX identity under the probe lock. */
  g_mutex_lock(&bridge_lock);
  guint16 first=bridge[0].row[0].seq;
  valid=valid&&bridge[0].n>0&&old_trace.inserted>0&&!old_trace.overflow;
  g_mutex_unlock(&bridge_lock);
  g_print("C545D_JITTER_UNPREPARED,valid=%u,inserted=%u,pushed=%llu,late=%llu,lost=%llu,duplicates=%llu,late_msg=%u,latency_msg=%u,drop_latency=%u,flushes=%u\n",
    (guint)valid,old_trace.inserted,(unsigned long long)pushed,(unsigned long long)late,
    (unsigned long long)lost,(unsigned long long)duplicates,old_trace.late_msgs,
    old_trace.latency_msgs,(guint)drop_latency,old_trace.flushes);
  if(valid)for(guint i=0;i<old_trace.inserted;i++)
    g_print("C545D_JITTER_INSERT,ref=%u\n",(guint)(guint16)(old_trace.seq[i]-first));
  fflush(stdout);
}
static gboolean audit_old_jitter(GstRTSPMedia *media){
  GstElement *bin=gst_rtsp_media_get_element(media);
  GstElement *jitter=bin?gst_bin_get_by_name_recurse_up(GST_BIN(bin),"continuous_jitter"):NULL;
  if(bin)gst_object_unref(bin);
  if(!jitter)return FALSE;
  g_object_set(jitter,"post-drop-messages",TRUE,"drop-messages-interval",0u,NULL);
  g_object_set_data_full(G_OBJECT(media),"c545d-audited-jitter",jitter,gst_object_unref);
  g_signal_connect(media,"handle-message::element",G_CALLBACK(old_jitter_message),jitter);
  g_signal_connect(media,"target-state",G_CALLBACK(old_jitter_target),jitter);
  g_signal_connect(media,"unprepared",G_CALLBACK(old_jitter_unprepared),jitter);
  /* Isolated synthetic server; avoid writing per-packet GST_DEBUG to disk.
   * The numeric recorder and RTSP source evidence uses separate outputs. */
  gst_debug_remove_log_function(gst_debug_log_default);
  gst_debug_add_log_function(old_jitter_log,jitter,NULL);
  gst_debug_set_threshold_for_name("rtpjitterbuffer",GST_LEVEL_DEBUG);
  return TRUE;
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
  if(ok&&control_attached==0&&g_getenv("C545D_CI_AUDIO_GAP_ARM"))
    ok=audit_old_jitter(media);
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
  if(g_getenv("C545D_CI_LATE_SR_REQUEST"))
    g_signal_connect(media,"prepared",G_CALLBACK(c545d_clock_media_prepared),(gpointer)mount);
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
  gboolean single_clock=g_getenv("C545D_CI_LATE_SR_REQUEST")!=NULL;
  if(single_clock&&(!g_str_equal(g_getenv("GITHUB_ACTIONS")?g_getenv("GITHUB_ACTIONS"):"","true")||
       !g_str_equal(g_getenv("RUNNER_ENVIRONMENT")?g_getenv("RUNNER_ENVIRONMENT"):"","github-hosted")))return 3;
  sync_clock=single_clock?c545d_fixture_ntp_clock():gst_system_clock_obtain();
  if(!sync_clock)return 3;
  if(single_clock){
    gst_rtsp_media_factory_set_media_gtype(wide,c545d_clock_media_get_type());
    gst_rtsp_media_factory_set_media_gtype(tele,c545d_clock_media_get_type());
  }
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
