/* Hosted Windows CI only. Replay identical synthetic RTP payloads with
 * supplied diagnostic PTS. No jitterbuffer, camera, mux or publication.
 * Appsrc backpressure and EOS; visible video-plane hash and PCM digest. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <stdio.h>
#include <string.h>
#define MAX_PAYLOAD (2u*1024u*1024u)
#define MAX_ROWS 4096u
typedef struct {guint track,n;guint64 samples,last;gboolean bad;GChecksum *sum;} Result;
static GstFlowReturn sample(GstAppSink *sink,gpointer data){
  Result *r=data;GstSample *s=gst_app_sink_pull_sample(sink);
  if(!s){r->bad=TRUE;return GST_FLOW_ERROR;}
  GstBuffer *b=gst_sample_get_buffer(s);
  guint64 pts=b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE;
  if(!b||!GST_CLOCK_TIME_IS_VALID(pts)||(r->n&&pts<=r->last)||r->n>=MAX_ROWS)goto fail;
  if(r->track<2){
    GstVideoInfo info;GstVideoFrame v;
    if(!gst_video_info_from_caps(&info,gst_sample_get_caps(s))||
       GST_VIDEO_INFO_FORMAT(&info)!=GST_VIDEO_FORMAT_I420||
       GST_VIDEO_INFO_WIDTH(&info)!=1280||GST_VIDEO_INFO_HEIGHT(&info)!=720||
       !gst_video_frame_map(&v,&info,b,GST_MAP_READ))goto fail;
    for(guint c=0;c<3;c++){
      guint w=GST_VIDEO_FRAME_COMP_WIDTH(&v,c),h=GST_VIDEO_FRAME_COMP_HEIGHT(&v,c);
      gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&v,c);
      const guint8 *p=GST_VIDEO_FRAME_COMP_DATA(&v,c);
      if(stride<(gint)w){gst_video_frame_unmap(&v);goto fail;}
      for(guint y=0;y<h;y++)g_checksum_update(r->sum,p+y*stride,w);
    }
    gst_video_frame_unmap(&v);r->samples++;
  }else{
    GstMapInfo m=GST_MAP_INFO_INIT;
    if(!gst_buffer_map(b,&m,GST_MAP_READ))goto fail;
    if(!m.size||m.size%2){gst_buffer_unmap(b,&m);goto fail;}
    g_checksum_update(r->sum,m.data,m.size);r->samples+=m.size/2;gst_buffer_unmap(b,&m);
  }
  g_print("C545D_NATIVE_PACKET_ROW,track=%u,row=%u,pts_ns=%" G_GUINT64_FORMAT "\n",r->track,r->n,pts);
  r->n++;r->last=pts;gst_sample_unref(s);return GST_FLOW_OK;
fail:r->bad=TRUE;gst_sample_unref(s);return GST_FLOW_ERROR;
}
int main(int argc,char **argv){
  if(argc!=3||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  if(strcmp(argv[1],"0")&&strcmp(argv[1],"1")&&strcmp(argv[1],"2"))return 3;
  gst_init(NULL,NULL);Result r={0};r.track=(guint)(argv[1][0]-'0');
  r.sum=g_checksum_new(G_CHECKSUM_SHA256);
  GChecksum *input=g_checksum_new(G_CHECKSUM_SHA256);
  FILE *f=NULL;GError *err=NULL;GstElement *p=NULL,*src=NULL,*sink=NULL;
  GstBus *bus=NULL;GstMessage *m=NULL;gboolean ok=FALSE;
  guint count=0,total=0;guint64 last=0;guint8 h[12],bytes[65536];
  if(fopen_s(&f,argv[2],"rb")||!f)goto done;
  if(fread(h,1,8,f)!=8||memcmp(h,"C54DEC01",8))goto done;
  const gchar *desc=r.track<2?
    "appsrc name=in format=time block=true max-bytes=2097152 max-buffers=64 is-live=false "
    "caps=\"application/x-rtp,media=video,encoding-name=H264,clock-rate=90000,payload=96\" "
    "! rtph264depay ! h264parse ! avdec_h264 ! videoconvert ! video/x-raw,format=I420 "
    "! appsink name=out sync=false emit-signals=true max-buffers=4 drop=false":
    "appsrc name=in format=time block=true max-bytes=2097152 max-buffers=64 is-live=false "
    "caps=\"application/x-rtp,media=audio,encoding-name=PCMA,clock-rate=8000,payload=8\" "
    "! rtppcmadepay ! alawdec ! audioconvert ! audio/x-raw,format=S16LE,rate=8000,channels=1 "
    "! appsink name=out sync=false emit-signals=true max-buffers=4 drop=false";
  p=gst_parse_launch(desc,&err);if(err||!p)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"in");sink=gst_bin_get_by_name(GST_BIN(p),"out");
  if(!src||!sink)goto done;
  g_signal_connect(sink,"new-sample",G_CALLBACK(sample),&r);bus=gst_element_get_bus(p);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(;;){
    size_t got=fread(h,1,sizeof h,f);
    if(!got){if(ferror(f))goto done;break;}
    if(got!=sizeof h||count>=MAX_ROWS)goto done;
    guint64 pts=GST_READ_UINT64_LE(h);guint32 n=GST_READ_UINT32_LE(h+8);
    if(n<12||n>sizeof bytes||n>MAX_PAYLOAD-total||pts>60*GST_SECOND||(count&&pts<last)||
       fread(bytes,1,n,f)!=n)goto done;
    g_checksum_update(input,h+8,4);g_checksum_update(input,bytes,n);
    GstBuffer *b=gst_buffer_new_allocate(NULL,n,NULL);if(!b)goto done;
    if(gst_buffer_fill(b,0,bytes,n)!=n){gst_buffer_unref(b);goto done;}
    GST_BUFFER_PTS(b)=pts;GST_BUFFER_DTS(b)=GST_CLOCK_TIME_NONE;
    if(gst_app_src_push_buffer(GST_APP_SRC(src),b)!=GST_FLOW_OK)goto done;
    total+=n;count++;last=pts;
  }
  if(!count||gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  m=gst_bus_timed_pop_filtered(bus,30*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
  if(!m||GST_MESSAGE_TYPE(m)!=GST_MESSAGE_EOS||r.bad||!r.n)goto done;
  ok=TRUE;
done:
  if(p){gst_element_set_state(p,GST_STATE_NULL);
    if(gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;}
  g_print("C545D_NATIVE_PACKET_DECODE,track=%u,ok=%u,packets=%u,bytes=%u,rows=%u,samples=%" G_GUINT64_FORMAT ",input_sha256=%s,content_sha256=%s,eos=%u,publication=0\n",
    r.track,ok,count,total,r.n,r.samples,g_checksum_get_string(input),g_checksum_get_string(r.sum),ok);
  if(m)gst_message_unref(m);if(bus)gst_object_unref(bus);if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);
  if(p)gst_object_unref(p);if(err)g_error_free(err);if(f)fclose(f);
  g_checksum_free(input);g_checksum_free(r.sum);return ok?0:1;
}
