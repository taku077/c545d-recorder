/* CI-only compressed AU hold/replay, no RTSP or timestamp repair.
 * Two independently encoded synthetic tracks. Same decoder remains alive
 * across a mid-GOP pause; compare visible decoded planes and PTS with
 * uninterrupted feed of identical AUs. No production memory guarantee. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <string.h>
#define N 400u
#define TRACKS 3u
static guint count(guint k){return k==2?400u:120u;}
static guint prefix(guint k){return k==2?150u:45u;}
#define LIMIT (32u*1024u*1024u)
typedef struct {GstBuffer *b[N];GstCaps *caps;guint n;guint64 charge;} Input;
typedef struct {GMutex lock;GCond cond;guint n,track;gboolean bad;guint64 pts[N],duration[N];gchar digest[N][65];} Output;
static void input_clear(Input *x){
  for(guint i=0;i<x->n;i++)gst_buffer_unref(x->b[i]);
  if(x->caps)gst_caps_unref(x->caps);
}
static gboolean capture(Input *x,guint track){
  gchar *desc=g_strdup_printf("videotestsrc num-buffers=120 pattern=%s ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! x264enc tune=zerolatency speed-preset=medium bitrate=4000 key-int-max=150 bframes=0 option-string=scenecut=0 ! h264parse config-interval=-1 ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=s sync=false max-buffers=8 drop=false",track?"ball":"smpte");
  if(track==2){g_free(desc);desc=g_strdup("audiotestsrc num-buffers=400 samplesperbuffer=160 wave=sine ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! alawenc ! appsink name=s sync=false max-buffers=8 drop=false");}
  GError *err=NULL;GstElement *p=gst_parse_launch(desc,&err);g_free(desc);
  gboolean ok=FALSE;GstElement *sink=NULL;
  if(err||!p){g_printerr("CAPTURE_PARSE track=%u error=%s\n",track,err?err->message:"null pipeline");goto done;}
  sink=gst_bin_get_by_name(GST_BIN(p),"s");
  if(!sink||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE){g_printerr("CAPTURE_STATE track=%u\n",track);goto done;}
  for(guint i=0;i<count(track);i++){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),10*GST_SECOND);
    if(!sample){g_printerr("CAPTURE_PULL track=%u index=%u eos=%u\n",track,i,gst_app_sink_is_eos(GST_APP_SINK(sink))?1u:0u);goto done;}
    GstBuffer *b=gst_sample_get_buffer(sample);GstCaps *caps=gst_sample_get_caps(sample);
    if(!b||!caps||!GST_BUFFER_PTS_IS_VALID(b)||!GST_BUFFER_DURATION_IS_VALID(b)||
       (x->caps&&!gst_caps_is_equal(x->caps,caps))){
      gchar *old_caps=x->caps?gst_caps_to_string(x->caps):g_strdup("none");
      gchar *new_caps=caps?gst_caps_to_string(caps):g_strdup("none");
      g_printerr("CAPTURE_SAMPLE track=%u index=%u buffer=%u pts_valid=%u duration_valid=%u old_caps=%s new_caps=%s\n",track,i,b?1u:0u,b&&GST_BUFFER_PTS_IS_VALID(b)?1u:0u,b&&GST_BUFFER_DURATION_IS_VALID(b)?1u:0u,old_caps,new_caps);
      g_free(old_caps);g_free(new_caps);gst_sample_unref(sample);goto done;
    }
    if(!x->caps)x->caps=gst_caps_ref(caps);
    /* Normalize the synthetic source segment to a common zero epoch.
     * x264 may add a large timestamp offset. No production mutation. */
    const GstSegment *seg=gst_sample_get_segment(sample);
    guint64 pts=seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
    GstBuffer *c=gst_buffer_copy(b);
    if(!c||!GST_CLOCK_TIME_IS_VALID(pts)){
      if(c)gst_buffer_unref(c);
      gst_sample_unref(sample);goto done;
    }
    GST_BUFFER_PTS(c)=pts;
    GST_BUFFER_DTS(c)=pts; /* no B-frames in this fixture */
    x->b[x->n++]=c;
    if(i>=prefix(track))for(guint j=0;j<gst_buffer_n_memory(b);j++){
      gsize max=0;gst_memory_get_sizes(gst_buffer_peek_memory(b,j),NULL,&max);
      x->charge+=max;
    }
    gst_sample_unref(sample);
  }
  /* The pause begins on a dependent AU, not on an independently decodable IDR. */
  ok=track==2||GST_BUFFER_FLAG_IS_SET(x->b[prefix(track)],GST_BUFFER_FLAG_DELTA_UNIT);
  guint keyframes=0;
  for(guint i=0;i<x->n;i++)if(!GST_BUFFER_FLAG_IS_SET(x->b[i],GST_BUFFER_FLAG_DELTA_UNIT))keyframes++;
  g_print("C545D_COMPRESSED_CAPTURE,track=%u,rows=%u,keyframes=%u,prefix_delta=%u,charge=%" G_GUINT64_FORMAT "\n",track,x->n,keyframes,ok?1u:0u,x->charge);
done:
  if(!ok&&p){
    GstBus *bus=gst_element_get_bus(p);GstMessage *m=NULL;
    if(bus){
      while((m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR))){
        GError *error=NULL;gchar *debug=NULL;gst_message_parse_error(m,&error,&debug);
        g_printerr("CAPTURE_BUS track=%u error=%s debug=%s\n",track,error?error->message:"none",debug?debug:"none");
        if(error)g_error_free(error);
        g_free(debug);gst_message_unref(m);
      }
      gst_object_unref(bus);
    }
  }
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(sink)gst_object_unref(sink);
  if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  return ok;
}
static GstFlowReturn receive(GstAppSink *sink,gpointer data){
  Output *o=data;GstSample *s=gst_app_sink_pull_sample(sink);
  if(!s)return GST_FLOW_ERROR;
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);
  gboolean ok=b&&caps&&GST_BUFFER_PTS_IS_VALID(b)&&GST_BUFFER_DURATION_IS_VALID(b);
  GChecksum *hash=g_checksum_new(G_CHECKSUM_SHA256);
  if(ok&&o->track==2){
    GstMapInfo m=GST_MAP_INFO_INIT;
    ok=gst_buffer_map(b,&m,GST_MAP_READ);
    if(ok){
      ok=m.size==320&&GST_BUFFER_DURATION(b)==20*GST_MSECOND;
      if(ok)g_checksum_update(hash,m.data,m.size);
      gst_buffer_unmap(b,&m);
    }
  }else if(ok){
    GstVideoInfo vi;GstVideoFrame f={0};
    ok=gst_video_info_from_caps(&vi,caps)&&GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&
      GST_VIDEO_INFO_WIDTH(&vi)==1280&&GST_VIDEO_INFO_HEIGHT(&vi)==720&&gst_video_frame_map(&f,&vi,b,GST_MAP_READ);
    if(ok){
      for(guint k=0;k<3;k++){
        guint width=k?640:1280,height=k?360:720;
        const guint8 *pixels=GST_VIDEO_FRAME_COMP_DATA(&f,k);
        gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&f,k);
        if(stride<(gint)width){ok=FALSE;break;}
        for(guint y=0;y<height;y++)g_checksum_update(hash,pixels+(gsize)y*stride,width);
      }
      gst_video_frame_unmap(&f);
    }
  }
  g_mutex_lock(&o->lock);
  if(ok&&o->n<count(o->track)){
    o->pts[o->n]=GST_BUFFER_PTS(b);o->duration[o->n]=GST_BUFFER_DURATION(b);
    g_strlcpy(o->digest[o->n],g_checksum_get_string(hash),65);o->n++;
  }else{ok=FALSE;o->bad=TRUE;}
  g_cond_broadcast(&o->cond);g_mutex_unlock(&o->lock);
  g_checksum_free(hash);gst_sample_unref(s);return ok?GST_FLOW_OK:GST_FLOW_ERROR;
}
typedef struct {GstElement *p,*src,*sink;GstBus *bus;} Graph;
static void close_graph(Graph *g){
  if(g->p)gst_element_set_state(g->p,GST_STATE_NULL);
  if(g->bus)gst_object_unref(g->bus);
  if(g->src)gst_object_unref(g->src);
  if(g->sink)gst_object_unref(g->sink);
  if(g->p)gst_object_unref(g->p);
}
static gboolean open_graph(Graph *g,Input *x,Output *o){
  const gchar *desc=o->track==2?
    "appsrc name=a format=time is-live=false block=true max-bytes=8388608 ! alawdec ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! appsink name=s sync=false emit-signals=true":
    "appsrc name=a format=time is-live=false block=true max-bytes=8388608 ! h264parse ! avdec_h264 max-threads=2 ! video/x-raw,format=I420 ! appsink name=s sync=false emit-signals=true";
  GError *err=NULL;g->p=gst_parse_launch(desc,&err);
  if(err){g_printerr("GRAPH_PARSE %s\n",err->message);g_error_free(err);return FALSE;}
  if(!g->p)return FALSE;
  g->src=gst_bin_get_by_name(GST_BIN(g->p),"a");g->sink=gst_bin_get_by_name(GST_BIN(g->p),"s");
  if(!g->src||!g->sink)return FALSE;
  g->bus=gst_element_get_bus(g->p);
  gst_app_src_set_caps(GST_APP_SRC(g->src),x->caps);
  g_signal_connect(g->sink,"new-sample",G_CALLBACK(receive),o);
  return gst_element_set_state(g->p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
}
/* Feed each track in timestamp order; common barrier before 3s suffix.
 * Actual wall pause >=5s, all graphs stay alive. Captured input is already
 * in memory; this tests pause/resume, not live capture or a deadline cap. */
static gboolean decode_all(Input x[TRACKS],Output o[TRACKS],gboolean pause){
  Graph g[TRACKS]={0};guint cursor[TRACKS]={0};gboolean ok=FALSE;
  for(guint k=0;k<TRACKS;k++)if(!open_graph(&g[k],&x[k],&o[k]))goto done;
  guint phases=pause?2:1;
  for(guint phase=0;phase<phases;phase++){
    while(TRUE){
      guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
      for(guint j=0;j<TRACKS;j++){
        guint end=pause&&phase==0?prefix(j):count(j);
        if(cursor[j]<end&&GST_BUFFER_PTS(x[j].b[cursor[j]])<earliest){
          k=j;earliest=GST_BUFFER_PTS(x[j].b[cursor[j]]);
        }
      }
      if(k==TRACKS)break;
      if(gst_app_src_push_buffer(GST_APP_SRC(g[k].src),gst_buffer_ref(x[k].b[cursor[k]++]))!=GST_FLOW_OK)goto done;
    }
    if(pause&&phase==0){
      gint64 deadline=g_get_monotonic_time()+10*G_TIME_SPAN_SECOND;
      for(guint k=0;k<TRACKS;k++){
        guint need=prefix(k)-(k==2?0:8);
        g_mutex_lock(&o[k].lock);
        while(!o[k].bad&&o[k].n<need&&g_cond_wait_until(&o[k].cond,&o[k].lock,deadline)){}
        gboolean ready=!o[k].bad&&o[k].n>=need;
        g_mutex_unlock(&o[k].lock);
        if(!ready){g_printerr("PREFIX_TIMEOUT track=%u\n",k);goto done;}
      }
      gint64 start=g_get_monotonic_time();
      g_usleep(5*G_USEC_PER_SEC);
      gint64 elapsed=g_get_monotonic_time()-start;
      if(elapsed<5*G_USEC_PER_SEC)goto done;
      g_print("C545D_AV_HOLD_PAUSE,elapsed_us=%" G_GINT64_FORMAT ",tracks=3\n",elapsed);
    }
  }
  for(guint k=0;k<TRACKS;k++)if(gst_app_src_end_of_stream(GST_APP_SRC(g[k].src))!=GST_FLOW_OK)goto done;
  for(guint k=0;k<TRACKS;k++){
    GstMessage *m=gst_bus_timed_pop_filtered(g[k].bus,30*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean good=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
    if(m)gst_message_unref(m);
    if(!good||o[k].bad||o[k].n!=count(k)){g_printerr("DECODE_FAIL track=%u rows=%u\n",k,o[k].n);goto done;}
  }
  ok=TRUE;
done:
  for(guint k=0;k<TRACKS;k++)close_graph(&g[k]);
  return ok;
}
int main(int argc,char **argv){
  gst_init(&argc,&argv);
  Input x[TRACKS]={0};Output *a=g_new0(Output,TRACKS),*b=g_new0(Output,TRACKS);
  gboolean ok=FALSE;guint64 charge=0;
  for(guint k=0;k<TRACKS;k++){
    a[k].track=b[k].track=k;
    g_mutex_init(&a[k].lock);g_cond_init(&a[k].cond);g_mutex_init(&b[k].lock);g_cond_init(&b[k].cond);
  }
  for(guint k=0;k<TRACKS;k++){
    if(!capture(&x[k],k)){g_printerr("CAPTURE_FAIL track=%u\n",k);goto done;}
    charge+=x[k].charge;
    if(GST_BUFFER_PTS(x[k].b[0])!=0||GST_BUFFER_PTS(x[k].b[prefix(k)])!=3*GST_SECOND)goto done;
  }
  if(charge>LIMIT||!decode_all(x,a,FALSE)||!decode_all(x,b,TRUE))goto done;
  for(guint k=0;k<TRACKS;k++){
    for(guint i=0;i<count(k);i++){
      guint64 expected=gst_util_uint64_scale(i,GST_SECOND,k==2?50:15);
      if(a[k].pts[i]!=b[k].pts[i]||a[k].pts[i]!=expected||
         a[k].duration[i]!=b[k].duration[i]||strcmp(a[k].digest[i],b[k].digest[i])){
        g_printerr("AV_MISMATCH track=%u row=%u baseline_pts=%" G_GUINT64_FORMAT " held_pts=%" G_GUINT64_FORMAT " expected=%" G_GUINT64_FORMAT "\n",k,i,a[k].pts[i],b[k].pts[i],expected);goto done;
      }
    }
    g_print("C545D_AV_HOLD_TRACK,track=%u,rows=%u,hash_match=%u,pts_match=%u,duration_match=%u,charge=%" G_GUINT64_FORMAT "\n",k,count(k),count(k),count(k),count(k),x[k].charge);
  }
  g_print("C545D_AV_HOLD_PASS,tracks=3,video_frames=240,audio_buffers=400,held_rows=400,charge=%" G_GUINT64_FORMAT ",limit=%u,live_rtsp=0,physical_sync_proof=0\n",charge,LIMIT);
  ok=TRUE;
done:
  for(guint k=0;k<TRACKS;k++){
    input_clear(&x[k]);g_cond_clear(&a[k].cond);g_mutex_clear(&a[k].lock);g_cond_clear(&b[k].cond);g_mutex_clear(&b[k].lock);
  }
  g_free(a);g_free(b);gst_deinit();return ok?0:1;
}
