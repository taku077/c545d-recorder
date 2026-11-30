/* CI-only native worker graph construction candidate.
 * No camera connection, no recording, no external input or credentials.
 * Keep the validated reference bridge unchanged until this contract passes.
 * A graph in NULL is not proof of dynamic RTSP negotiation or clock trust.
 */
#include <gst/gst.h>
#include <stdio.h>
#include <string.h>

static GstElement *build_input(void) {
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "rtspsrc name=w protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! queue max-size-buffers=300 max-size-bytes=8388608 max-size-time=2000000000 ! "
    "rtph264depay name=vd0 request-keyframe=true wait-for-keyframe=true ! video/x-h264,alignment=au ! h264parse name=vp0 config-interval=0 ! "
    "video/x-h264,stream-format=byte-stream,alignment=au ! avdec_h264 name=vc0 ! videoconvert ! videoscale ! "
    "video/x-raw,format=I420,width=1280,height=720 ! appsink name=v0 sync=false async=false max-buffers=8 drop=false "
    "w. ! application/x-rtp,media=audio ! queue max-size-buffers=400 max-size-bytes=4194304 max-size-time=3000000000 ! "
    "decodebin ! audioconvert ! audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! "
    "appsink name=a sync=false async=false max-buffers=8 drop=false "
    "rtspsrc name=t protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! queue max-size-buffers=300 max-size-bytes=8388608 max-size-time=2000000000 ! "
    "rtph264depay name=vd1 request-keyframe=true wait-for-keyframe=true ! video/x-h264,alignment=au ! h264parse name=vp1 config-interval=0 ! "
    "video/x-h264,stream-format=byte-stream,alignment=au ! avdec_h264 name=vc1 ! videoconvert ! videoscale ! "
    "video/x-raw,format=I420,width=1280,height=720 ! appsink name=v1 sync=false async=false max-buffers=8 drop=false "
    "t. ! application/x-rtp,media=audio ! queue max-size-buffers=8 max-size-bytes=262144 max-size-time=250000000 leaky=downstream ! "
    "fakesink sync=false async=false enable-last-sample=false",&err);
  if(err){g_error_free(err);if(p)gst_object_unref(p);return NULL;}
  return p;
}
static GstElement *build_output(void) {
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "compositor name=m background=black ignore-inactive-pads=true sink_0::xpos=0 sink_1::xpos=1280 ! "
    "video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! "
    "queue max-size-buffers=12 max-size-bytes=0 max-size-time=0 ! "
    "x264enc name=enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! "
    "video/x-h264,profile=high ! h264parse ! splitmuxsink name=mux max-size-time=3600000000000 max-size-bytes=0 async-finalize=false send-keyframe-requests=true "
    "appsrc name=o0 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! "
    "videorate max-duplication-time=300000000 skip-to-first=true ! m.sink_0 "
    "appsrc name=o1 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! "
    "videorate max-duplication-time=300000000 skip-to-first=true ! m.sink_1 "
    "appsrc name=o2 format=time block=false max-buffers=8 max-bytes=0 max-time=0 caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1\" ! "
    "audioconvert ! avenc_aac name=aac bitrate=192000 aac-coder=twoloop ! aacparse ! mux.audio_0",&err);
  if(err){g_error_free(err);if(p)gst_object_unref(p);return NULL;}
  return p;
}
static gboolean check_source(GstElement *p,const gchar *name,const gchar *uri) {
  GstElement *e=gst_bin_get_by_name(GST_BIN(p),name);
  gchar *u=NULL,*user=NULL,*pw=NULL;
  guint latency=0,protocols=0;gboolean meta=FALSE,drop=FALSE,ok=FALSE;
  if(!e)return FALSE;
  /* Fake test values set on objects, never interpolated into parse text. */
  g_object_set(e,"location",uri,"user-id","ci user !","user-pw","ci \"dummy !",NULL);
  g_object_get(e,"location",&u,"user-id",&user,"user-pw",&pw,"latency",&latency,
    "protocols",&protocols,"add-reference-timestamp-meta",&meta,"drop-on-latency",&drop,NULL);
  ok=!g_strcmp0(u,uri)&&!g_strcmp0(user,"ci user !")&&!g_strcmp0(pw,"ci \"dummy !")&&latency==750&&protocols==4&&meta&&drop;
  g_free(u);g_free(user);g_free(pw);gst_object_unref(e);return ok;
}
static gboolean check_output(GstElement *p) {
  GstElement *mux=gst_bin_get_by_name(GST_BIN(p),"mux"),*mix=gst_bin_get_by_name(GST_BIN(p),"m");
  GstElement *enc=gst_bin_get_by_name(GST_BIN(p),"enc"),*aac=gst_bin_get_by_name(GST_BIN(p),"aac");
  guint64 time=0,bytes=1;gboolean async=TRUE,key=FALSE,inactive=FALSE;
  gint bg=-1,quant=0,preset=0,bitrate=0;gboolean ok=FALSE;
  if(!mux||!mix||!enc||!aac)goto done;
  g_object_get(mux,"max-size-time",&time,"max-size-bytes",&bytes,"async-finalize",&async,"send-keyframe-requests",&key,NULL);
  g_object_get(mix,"background",&bg,"ignore-inactive-pads",&inactive,NULL);
  g_object_get(enc,"quantizer",&quant,"speed-preset",&preset,NULL);
  g_object_get(aac,"bitrate",&bitrate,NULL);
  ok=time==G_GUINT64_CONSTANT(3600000000000)&&bytes==0&&!async&&key&&bg==1&&inactive&&quant==24&&preset==6&&bitrate==192000;
done:
  if(mux)gst_object_unref(mux);if(mix)gst_object_unref(mix);
  if(enc)gst_object_unref(enc);if(aac)gst_object_unref(aac);return ok;
}
int main(void) {
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);
  GstElement *in=build_input(),*out=build_output();
  gboolean ok=in&&out&&check_source(in,"w","rtsp://127.0.0.1:554/stream1")&&
    check_source(in,"t","rtsp://127.0.0.1:554/stream6")&&check_output(out)&&
    GST_STATE(in)==GST_STATE_NULL&&GST_STATE(out)==GST_STATE_NULL;
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);
  gst_deinit();
  if(!ok){puts("C545D_NATIVE_GRAPH_CONTRACT_FAIL");return 3;}
  puts("C545D_NATIVE_GRAPH_CONTRACT_PASS,graphs=2,credentials_as_properties=1,hourly_property=1,black=1,real_camera=0,played=0,production_integrated=0");
  return 0;
}
