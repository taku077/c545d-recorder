/* CI-only, same-RTP recording graph. No RTSP transport replay or live
 * timing-policy admission. Feed three bounded appsrcs concurrently.
 * Output stays in the owned runner temporary directory. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
#include <string.h>
#define LIMIT (2u*1024u*1024u)
#define MAX_ROWS 4096u
typedef struct {GstAppSrc *src;const char *path;guint count,bytes;gboolean ok;GChecksum *hash;} Feed;
static gpointer feed(gpointer data){
  Feed *x=data;FILE *f=NULL;guint8 h[12],b[65536];guint64 last=0;
  if(fopen_s(&f,x->path,"rb")||!f)goto done;
  if(fread(h,1,8,f)!=8||memcmp(h,"C54DEC01",8))goto done;
  for(;;){
    size_t got=fread(h,1,sizeof h,f);
    if(!got){if(ferror(f))goto done;break;}
    if(got!=sizeof h||x->count>=MAX_ROWS)goto done;
    guint64 pts=GST_READ_UINT64_LE(h);guint32 n=GST_READ_UINT32_LE(h+8);
    if(n<12||n>sizeof b||n>LIMIT-x->bytes||pts>60*GST_SECOND||(x->count&&pts<last)||fread(b,1,n,f)!=n)goto done;
    GstBuffer *buf=gst_buffer_new_allocate(NULL,n,NULL);if(!buf)goto done;
    if(gst_buffer_fill(buf,0,b,n)!=n){gst_buffer_unref(buf);goto done;}
    GST_BUFFER_PTS(buf)=pts;GST_BUFFER_DTS(buf)=GST_CLOCK_TIME_NONE;
    g_checksum_update(x->hash,h+8,4);g_checksum_update(x->hash,b,n);
    if(gst_app_src_push_buffer(x->src,buf)!=GST_FLOW_OK)goto done;
    last=pts;x->count++;x->bytes+=n;
  }
  x->ok=x->count&&gst_app_src_end_of_stream(x->src)==GST_FLOW_OK;
done:
  if(f)fclose(f);
  /* Wake bus on feed failure; main sets pipeline NULL before joining. */
  if(!x->ok)gst_element_post_message(GST_ELEMENT(x->src),gst_message_new_application(GST_OBJECT(x->src),gst_structure_new_empty("c545d-feed-failed")));
  return NULL;
}
int main(int argc,char **argv){
  if(argc!=5||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  gst_init(NULL,NULL);
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "compositor name=m background=black sink_0::xpos=0 sink_1::xpos=1280 ! "
    "video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! "
    "queue max-size-buffers=12 max-size-bytes=0 max-size-time=0 ! "
    "x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! "
    "video/x-h264,profile=high ! h264parse ! queue max-size-buffers=64 max-size-bytes=0 max-size-time=0 ! mux.video_0 "
    "mp4mux name=mux ! filesink name=out "
    "appsrc name=l format=time block=true max-bytes=2097152 max-buffers=64 is-live=false "
    "caps=\"application/x-rtp,media=video,encoding-name=H264,clock-rate=90000,payload=96\" ! "
    "rtph264depay ! h264parse ! avdec_h264 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "videorate max-duplication-time=300000000 skip-to-first=true ! queue max-size-buffers=8 max-size-bytes=0 max-size-time=0 ! m.sink_0 "
    "appsrc name=r format=time block=true max-bytes=2097152 max-buffers=64 is-live=false "
    "caps=\"application/x-rtp,media=video,encoding-name=H264,clock-rate=90000,payload=96\" ! "
    "rtph264depay ! h264parse ! avdec_h264 ! videoconvert ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "videorate max-duplication-time=300000000 skip-to-first=true ! queue max-size-buffers=8 max-size-bytes=0 max-size-time=0 ! m.sink_1 "
    "appsrc name=a format=time block=true max-bytes=2097152 max-buffers=64 is-live=false "
    "caps=\"application/x-rtp,media=audio,encoding-name=PCMA,clock-rate=8000,payload=8\" ! rtppcmadepay ! alawdec ! "
    "audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! audioconvert ! "
    "avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! queue max-size-buffers=256 max-size-bytes=0 max-size-time=0 ! mux.audio_0",&err);
  const char *names[]={"l","r","a"};Feed f[3]={{0}};GThread *threads[3]={0};
  GstElement *out=NULL;GstBus *bus=NULL;GstMessage *msg=NULL;gboolean ok=FALSE;
  if(!p||err)goto done;
  out=gst_bin_get_by_name(GST_BIN(p),"out");if(!out)goto done;
  g_object_set(out,"location",argv[4],NULL);
  for(guint k=0;k<3;k++){
    f[k].src=GST_APP_SRC(gst_bin_get_by_name(GST_BIN(p),names[k]));
    f[k].path=argv[k+1];f[k].hash=g_checksum_new(G_CHECKSUM_SHA256);
    if(!f[k].src)goto done;
  }
  bus=gst_element_get_bus(p);if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint k=0;k<3;k++)threads[k]=g_thread_new(names[k],feed,&f[k]);
  gint64 deadline=g_get_monotonic_time()+120*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<deadline){
    msg=gst_bus_timed_pop_filtered(bus,100*GST_MSECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR|GST_MESSAGE_APPLICATION);
    if(!msg)continue;
    if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS)ok=TRUE;
    if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR){
      GError *e=NULL;gchar *debug=NULL;gst_message_parse_error(msg,&e,&debug);
      g_print("C545D_NATIVE_MUX_ERROR,domain=%u,code=%d\n",e?e->domain:0,e?e->code:0);if(e)g_error_free(e);g_free(debug);
    }
    if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_APPLICATION&&!gst_message_has_name(msg,"c545d-feed-failed")){
      gst_message_unref(msg);msg=NULL;continue;
    }
    break;
  }
done:
  if(p){
    gst_element_set_state(p,GST_STATE_NULL);
    if(gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;
  }
  for(guint k=0;k<3;k++)if(threads[k])g_thread_join(threads[k]);
  for(guint k=0;k<3;k++){
    ok=ok&&f[k].ok;
    g_print("C545D_NATIVE_MUX_INPUT,track=%u,ok=%u,packets=%u,bytes=%u,sha256=%s\n",k,f[k].ok,f[k].count,f[k].bytes,f[k].hash?g_checksum_get_string(f[k].hash):"none");
    if(f[k].src)gst_object_unref(f[k].src);if(f[k].hash)g_checksum_free(f[k].hash);
  }
  g_print("C545D_NATIVE_MUX,ok=%u,eos=%u,publication=0\n",ok,ok);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(out)gst_object_unref(out);if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok?0:1;
}
