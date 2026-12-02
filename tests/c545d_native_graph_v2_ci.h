/* CI-only next native graph candidate derived from qualified NULL graph.
 * Native decoded audio rate until common-reference mapping; set fixed appsrc
 * caps from validated sample before output PLAYING. No production approval. */
#ifndef C545D_NATIVE_GRAPH_V2_CI_H
#define C545D_NATIVE_GRAPH_V2_CI_H
#include <gst/gst.h>
static GstElement *build_input(void) {
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "rtspsrc name=w protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! queue name=ingress0 max-size-buffers=300 max-size-bytes=8388608 max-size-time=2000000000 ! "
    "rtph264depay name=vd0 request-keyframe=true wait-for-keyframe=true ! video/x-h264,alignment=au ! h264parse name=vp0 config-interval=0 ! "
    "video/x-h264,stream-format=byte-stream,alignment=au ! avdec_h264 name=vc0 ! videoconvert ! videoscale ! "
    "video/x-raw,format=I420,width=1280,height=720 ! appsink name=v0 sync=false async=false max-buffers=8 drop=false "
    "w. ! application/x-rtp,media=audio ! queue name=ingress2 max-size-buffers=400 max-size-bytes=4194304 max-size-time=3000000000 ! "
    "decodebin ! audioconvert ! audio/x-raw,format=S16LE,layout=interleaved,channels=1 ! "
    "appsink name=a sync=false async=false max-buffers=8 drop=false "
    "rtspsrc name=t protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! queue name=ingress1 max-size-buffers=300 max-size-bytes=8388608 max-size-time=2000000000 ! "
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
    "appsrc name=o2 format=time block=false max-buffers=8 max-bytes=0 max-time=0 ! "
    "audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! audioconvert ! avenc_aac name=aac bitrate=192000 aac-coder=twoloop ! aacparse ! mux.audio_0",&err);
  if(err){g_error_free(err);if(p)gst_object_unref(p);return NULL;}
  return p;
}

#endif
