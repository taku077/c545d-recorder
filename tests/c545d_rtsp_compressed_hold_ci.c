/* CI-only Windows loopback RTSP three-track ingress. Decode the prefix as it
 * arrives, keep decoders alive, then accumulate the compressed suffix
 * under a shared pre-insertion cap. Compare with replay of identical
 * captured AUs. No SR repair or physical clock qualification. */
#include "c545d_rtsp_hold_decode_ci.h"

static gboolean charge_buffer(GstBuffer *b,guint64 remaining,guint64 *out){
  guint64 total=0;
  for(guint j=0;j<gst_buffer_n_memory(b);j++){
    gsize max=0;gst_memory_get_sizes(gst_buffer_peek_memory(b,j),NULL,&max);
    if(max>remaining-total)return FALSE;
    total+=max;
  }
  if(!total||total<gst_buffer_get_size(b))return FALSE;
  *out=total;return TRUE;
}
static gboolean live_capture(Input x[TRACKS],Output o[TRACKS]){
  const gchar *desc=
    "rtspsrc location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=200 name=wide "
    "wide. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=l sync=false max-buffers=8 max-bytes=2097152 drop=false "
    "wide. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay ! appsink name=u sync=false max-buffers=8 max-bytes=2097152 drop=false "
    "rtspsrc location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=200 name=tele "
    "tele. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=r sync=false max-buffers=8 max-bytes=2097152 drop=false "
    "tele. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay ! fakesink sync=false async=false";
  const gchar *names[]={"l","r","u"};
  GError *err=NULL;GstElement *p=gst_parse_launch(desc,&err),*sink[TRACKS]={0};
  Graph g[TRACKS]={0};GstBus *bus=NULL;
  guint64 total=0,held=0;guint rows=0,held_rows=0,derived_audio=0,derived_video=0;
  gint64 first_hold=0,last_hold=0,start=g_get_monotonic_time();
  gboolean ok=FALSE;
  if(err||!p){g_printerr("LIVE_PARSE %s\n",err?err->message:"null");goto done;}
  for(guint k=0;k<TRACKS;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(p),names[k]);if(!sink[k])goto done;
  }
  bus=gst_element_get_bus(p);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  while(rows<440){
    gboolean progress=FALSE;
    if(g_get_monotonic_time()-start>30*G_TIME_SPAN_SECOND)goto done;
    if(first_hold&&g_get_monotonic_time()-first_hold>=6*G_TIME_SPAN_SECOND)goto done;
    GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);
    if(m){gst_message_unref(m);goto done;}
    for(guint k=0;k<TRACKS;k++){
      if(x[k].n==count(k))continue;
      GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
      if(!sample)continue;
      GstBuffer *b=gst_sample_get_buffer(sample);
      GstCaps *caps=gst_sample_get_caps(sample);
      const GstSegment *seg=gst_sample_get_segment(sample);
      guint64 pts=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
      guint64 bytes=0;
      if(!b||!caps||!GST_CLOCK_TIME_IS_VALID(pts)||
         GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||
         (x[k].n&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT))||
         (k==2&&gst_buffer_get_size(b)!=320)||
         (k<2&&GST_BUFFER_DTS_IS_VALID(b)&&GST_BUFFER_DTS(b)!=GST_BUFFER_PTS(b))||
         (x[k].caps&&!gst_caps_is_equal(x[k].caps,caps))||
         (x[k].n&&pts<=GST_BUFFER_PTS(x[k].b[x[k].n-1]))||
         !charge_buffer(b,LIMIT-total,&bytes)){
        gst_sample_unref(sample);g_printerr("LIVE_SAMPLE_REJECT track=%u row=%u\n",k,x[k].n);goto done;
      }
      GstBuffer *copy=gst_buffer_copy(b);
      if(!copy){gst_sample_unref(sample);goto done;}
      GST_BUFFER_PTS(copy)=pts;GST_BUFFER_DTS(copy)=pts;
      /* RTSP depayloaders need not supply duration. Fixture has known
       * PCMA 320 samples/8kHz and H264 15fps, no B-frames. Record derivation. */
      if(!GST_BUFFER_DURATION_IS_VALID(copy)){
        GST_BUFFER_DURATION(copy)=k==2?40*GST_MSECOND:gst_util_uint64_scale(1,GST_SECOND,15);
        if(k==2)derived_audio++;else derived_video++;
      }
      if(!x[k].caps)x[k].caps=gst_caps_ref(caps);
      gst_sample_unref(sample);
      guint i=x[k].n++;
      x[k].b[i]=copy;total+=bytes;rows++;progress=TRUE;
      if(i==0&&!open_graph(&g[k],&x[k],&o[k]))goto done;
      if(i<prefix(k)){
        if(bounded_feed(GST_APP_SRC(g[k].src),copy,g_get_monotonic_time()+G_TIME_SPAN_SECOND,NULL)!=FEED_OK)goto done;
      }else{
        if(i==prefix(k)&&k<2&&!GST_BUFFER_FLAG_IS_SET(copy,GST_BUFFER_FLAG_DELTA_UNIT))goto done;
        gint64 now=g_get_monotonic_time();
        if(!first_hold)first_hold=now;
        last_hold=now;held+=bytes;held_rows++;x[k].charge+=bytes;
      }
    }
    if(!progress)g_usleep(1000);
  }
  if(held_rows!=275||last_hold-first_hold<4700000||
     g_get_monotonic_time()-first_hold>=6*G_TIME_SPAN_SECOND||total>LIMIT)goto done;
  /* All three held suffixes must exist before any suffix push. This is
   * a common barrier, not atomic downstream publication on push failure. */
  guint cursor[TRACKS];for(guint k=0;k<TRACKS;k++)cursor[k]=prefix(k);
  for(guint i=0;i<held_rows;i++){
    guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
    for(guint j=0;j<TRACKS;j++)if(cursor[j]<count(j)&&GST_BUFFER_PTS(x[j].b[cursor[j]])<earliest){
      earliest=GST_BUFFER_PTS(x[j].b[cursor[j]]);k=j;
    }
    if(k==TRACKS||bounded_feed(GST_APP_SRC(g[k].src),x[k].b[cursor[k]++],g_get_monotonic_time()+G_TIME_SPAN_SECOND,NULL)!=FEED_OK)goto done;
  }
  for(guint k=0;k<TRACKS;k++)if(gst_app_src_end_of_stream(GST_APP_SRC(g[k].src))!=GST_FLOW_OK)goto done;
  for(guint k=0;k<TRACKS;k++){
    GstMessage *m=gst_bus_timed_pop_filtered(g[k].bus,30*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean good=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;if(m)gst_message_unref(m);
    if(!good||o[k].bad||o[k].n!=count(k))goto done;
  }
  g_print("C545D_LIVE_HOLD_CAPTURE,rows=%u,held_rows=%u,total_charge=%" G_GUINT64_FORMAT ",held_charge=%" G_GUINT64_FORMAT ",span_us=%" G_GINT64_FORMAT ",cap=%u\n",rows,held_rows,total,held,last_hold-first_hold,LIMIT);
  g_print("C545D_RTSP_HOLD_DURATIONS,derived_video=%u,derived_audio=%u\n",derived_video,derived_audio);
  ok=TRUE;
done:
  if(!ok)g_printerr("LIVE_CAPTURE_FAIL rows=%u held=%u charge=%" G_GUINT64_FORMAT "\n",rows,held_rows,total);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  for(guint k=0;k<TRACKS;k++){close_graph(&g[k]);if(sink[k])gst_object_unref(sink[k]);}
  if(bus)gst_object_unref(bus);
  if(p)gst_object_unref(p);
  if(err)g_error_free(err);
  return ok;
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 3;
  gst_init(&argc,&argv);
  Input x[TRACKS]={0};Output *live=g_new0(Output,TRACKS),*base=g_new0(Output,TRACKS);
  gboolean ok=FALSE;
  for(guint k=0;k<TRACKS;k++){
    live[k].track=base[k].track=k;
    g_mutex_init(&live[k].lock);g_cond_init(&live[k].cond);
    g_mutex_init(&base[k].lock);g_cond_init(&base[k].cond);
  }
  if(!live_capture(x,live)||!decode_all(x,base,FALSE))goto done;
  for(guint k=0;k<TRACKS;k++)for(guint i=0;i<count(k);i++){
    if(live[k].pts[i]!=base[k].pts[i]||live[k].duration[i]!=base[k].duration[i]||
       strcmp(live[k].digest[i],base[k].digest[i])){
      g_printerr("LIVE_COMPARE_FAIL track=%u row=%u\n",k,i);goto done;
    }
  }
  g_print("C545D_RTSP_HOLD_PASS,tracks=3,video_frames=240,audio_buffers=200,hash_match=440,pts_match=440,duration_match=440,live_rtsp=1,sr_repair=0\n");
  ok=TRUE;
done:
  for(guint k=0;k<TRACKS;k++){
    input_clear(&x[k]);g_cond_clear(&live[k].cond);g_mutex_clear(&live[k].lock);
    g_cond_clear(&base[k].cond);g_mutex_clear(&base[k].lock);
  }
  g_free(live);g_free(base);gst_deinit();return ok?0:1;
}
