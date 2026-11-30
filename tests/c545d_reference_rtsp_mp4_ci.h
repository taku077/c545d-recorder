/* Disposable CI-only MP4 roundtrip of the actual corrected RTSP bridge.
 * Raw bridge counts and source oracle remain mandatory. Decode all media,
 * associate both video halves by synthetic barcode, and use ONE shared
 * output-to-raw offset. No per-track re-anchoring. Not physical camera truth.
 * AAC continuity/count and start-time audit are not audio content alignment. */
#include <glib/gstdio.h>
#define MP4_FRAME_MAX 336u
typedef struct {
  guint frames, seen[2], last[2], absent[2], bad, video_reject, audio_reject;
  gboolean ended[2], anchor_set;
  gint64 common;
  guint64 video_peak[2], pair_peak, audio_first, audio_samples, audio_gap;
  guint64 video_pts[MP4_FRAME_MAX];
  gint ids[MP4_FRAME_MAX][2];
} Mp4Audit;
static gint mp4_id(const guint8 *y,gint stride,guint k){
  guint id=0,zeros=0;
  for(guint bit=0;bit<12;bit++){
    guint x=k*1280+(bit+2)*1280/16,yy=3*720/32,sum=0;
    for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
    guint v=sum>=25*180?1:sum<=25*70?0:2;
    if(v==2)return -2;
    if(!v)zeros++;
    if(bit==0&&v==0){ /* black half is allowed only outside its media interval */
      for(guint b=1;b<12;b++){
        guint xx=k*1280+(b+2)*1280/16;
        if(y[yy*stride+xx]>70)return -2;
      }
      return -1;
    }
    if(bit==11&&v)return -2;
    if(bit>0&&bit<11&&v)id|=1u<<(bit-1);
  }
  (void)zeros;
  return id>=k*512&&id<k*512+330?(gint)(id-k*512):-2;
}
static gboolean mp4_video(GstSample *s,Mp4Audit *a,const Census c[3]){
  GstBuffer *b=gst_sample_get_buffer(s);GstVideoInfo vi;GstVideoFrame vf={0};
  if(!b||a->frames>=MP4_FRAME_MAX){a->video_reject=1;return FALSE;}
  if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))){a->video_reject=2;return FALSE;}
  if(GST_VIDEO_INFO_WIDTH(&vi)!=2560||GST_VIDEO_INFO_HEIGHT(&vi)!=720||
     GST_VIDEO_INFO_FPS_N(&vi)!=15||GST_VIDEO_INFO_FPS_D(&vi)!=1||
     GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420){
    printf("C545D_RTSP_MP4_VIDEO_CAPS_REJECT,width=%u,height=%u,fps_n=%d,fps_d=%d,format=%d\n",
      GST_VIDEO_INFO_WIDTH(&vi),GST_VIDEO_INFO_HEIGHT(&vi),GST_VIDEO_INFO_FPS_N(&vi),GST_VIDEO_INFO_FPS_D(&vi),GST_VIDEO_INFO_FORMAT(&vi));
    a->video_reject=3;return FALSE;
  }
  if(!gst_video_frame_map(&vf,&vi,b,GST_MAP_READ)){a->video_reject=4;return FALSE;}
  guint64 pts=gst_segment_to_running_time(gst_sample_get_segment(s),GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  gboolean ok=GST_CLOCK_TIME_IS_VALID(pts)&&(!a->frames||pts>a->video_pts[a->frames-1]);
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  gint ids[2]={-2,-2};
  if(stride>0){ids[0]=mp4_id(y,stride,0);ids[1]=mp4_id(y,stride,1);}
  if(!ok||ids[0]<-1||ids[1]<-1){
    a->video_reject=!ok?5:6;
    printf("C545D_RTSP_MP4_VIDEO_REJECT,index=%u,reason=%u,pts_ns=%llu,prev_ns=%llu,left_id=%d,right_id=%d,stride=%d,flags=%u\n",
      a->frames,a->video_reject,(unsigned long long)pts,(unsigned long long)(a->frames?a->video_pts[a->frames-1]:0),
      ids[0],ids[1],stride,(guint)GST_BUFFER_FLAGS(b));
    if(stride>0)for(guint k=0;k<2;k++)for(guint bit=0;bit<12;bit++){
      guint sum=0,x=k*1280+(bit+2)*1280/16,yy=3*720/32;
      for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
      printf("C545D_RTSP_MP4_VIDEO_REJECT_PIXEL,track=%u,bit=%u,sum25=%u\n",k,bit,sum);
    }
    gst_video_frame_unmap(&vf);return FALSE;
  }
  gst_video_frame_unmap(&vf);
  if(!a->anchor_set&&ids[0]>=0){a->common=(gint64)pts-(gint64)c[0].pts[ids[0]];a->anchor_set=TRUE;}
  for(guint k=0;k<2;k++){
    if(ids[k]<0){
      a->absent[k]++;
      if(a->seen[k])a->ended[k]=TRUE;
      if(a->absent[k]>3){a->video_reject=7;return FALSE;}
      continue;
    }
    guint id=(guint)ids[k];
    if(a->ended[k]||(!a->seen[k]&&id!=0)||(a->seen[k]&&(id<a->last[k]||id>a->last[k]+1))){
      a->video_reject=8;
      printf("C545D_RTSP_MP4_ID_REJECT,track=%u,index=%u,id=%u,last=%u,seen=%u,ended=%d\n",k,a->frames,id,a->last[k],a->seen[k],a->ended[k]);return FALSE;
    }
    if(!a->seen[k]||id!=a->last[k])a->seen[k]++;
    a->last[k]=id;
    if(a->anchor_set){
      gint64 e=(gint64)pts-(gint64)c[k].pts[id]-a->common;
      guint64 d=(guint64)(e<0?-e:e);
      a->video_peak[k]=MAX(a->video_peak[k],d);
    }
  }
  if(ids[0]>=0&&ids[1]>=0){
    guint64 delta=rt_distance(c[0].pts[ids[0]],c[1].pts[ids[1]]);
    a->pair_peak=MAX(a->pair_peak,delta);
  }
  a->video_pts[a->frames]=pts;
  a->ids[a->frames][0]=ids[0];a->ids[a->frames][1]=ids[1];a->frames++;
  return TRUE;
}
static gboolean mp4_audio(GstSample *s,Mp4Audit *a){
  GstBuffer *b=gst_sample_get_buffer(s);GstMapInfo m;GstCaps *caps=gst_sample_get_caps(s);
  if(!b||!caps||!gst_buffer_map(b,&m,GST_MAP_READ)){a->audio_reject=1;return FALSE;}
  guint64 pts=gst_segment_to_running_time(gst_sample_get_segment(s),GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  const GstStructure *st=gst_caps_get_structure(caps,0);gint rate=0,channels=0;
  gboolean ok=GST_CLOCK_TIME_IS_VALID(pts)&&m.size>0&&m.size%2==0&&
    gst_structure_get_int(st,"rate",&rate)&&rate==48000&&gst_structure_get_int(st,"channels",&channels)&&channels==1;
  if(ok){
    if(!a->audio_samples)a->audio_first=pts;
    guint64 expect=a->audio_first+gst_util_uint64_scale_int_round(a->audio_samples,GST_SECOND,48000);
    a->audio_gap=MAX(a->audio_gap,rt_distance(pts,expect));
    a->audio_samples+=m.size/2;
    ok=a->audio_samples<=1056000+4096;
  }
  if(!ok){
    a->audio_reject=2;
    printf("C545D_RTSP_MP4_AUDIO_REJECT,pts_ns=%llu,bytes=%llu,rate=%d,channels=%d,samples=%llu\n",
      (unsigned long long)pts,(unsigned long long)m.size,rate,channels,(unsigned long long)a->audio_samples);
  }
  gst_buffer_unmap(b,&m);return ok;
}
static gboolean mp4_roundtrip(const gchar *path,const Census c[3]){
  gboolean ok=FALSE;GError *err=NULL;GstElement *p=NULL,*file=NULL,*sinks[2]={NULL};
  GstBus *bus=NULL;GstMessage *msg=NULL;Mp4Audit a={0};guint stage=1;
  GStatBuf info;gboolean exists=g_stat(path,&info)==0;
  printf("C545D_RTSP_MP4_FILE,stat_ok=%d,bytes=%llu\n",exists,(unsigned long long)(exists?info.st_size:0));
  if(!exists||info.st_size<=0)goto done;
  stage=2;
  p=gst_parse_launch(
    "filesrc name=input ! qtdemux name=d "
    "d.video_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! h264parse ! video/x-h264,profile=high ! avdec_h264 ! videoconvert ! video/x-raw,format=I420 ! appsink name=vs sync=false async=false max-buffers=8 drop=false "
    "d.audio_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! aacparse ! avdec_aac ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! appsink name=as sync=false async=false max-buffers=16 drop=false",&err);
  if(!p||err)goto done;
  file=gst_bin_get_by_name(GST_BIN(p),"input");sinks[0]=gst_bin_get_by_name(GST_BIN(p),"vs");sinks[1]=gst_bin_get_by_name(GST_BIN(p),"as");
  bus=gst_element_get_bus(p);
  if(!file||!sinks[0]||!sinks[1]||!bus)goto done;
  g_object_set(file,"location",path,NULL);
  stage=3;
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gboolean eos_seen=FALSE;
  guint decode_rows[2]={0},discarded[2]={0},first_reject=0;
  guint64 start=gst_util_get_timestamp();
  while(gst_util_get_timestamp()-start<90*GST_SECOND){
    gboolean progress=FALSE,all_eos=TRUE;
    msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg){
      if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR){stage=4;goto done;}
      eos_seen=TRUE;gst_message_unref(msg);msg=NULL;
    }
    for(guint k=0;k<2;k++){
      GstAppSink *s=GST_APP_SINK(sinks[k]);
      if(!gst_app_sink_is_eos(s))all_eos=FALSE;
      GstSample *sample=gst_app_sink_try_pull_sample(s,0);
      if(!sample)continue;
      progress=TRUE;
      /* Preserve first failure, but drain both bounded sinks for independent
       * final audio sample/continuity and actual EOS evidence. No failed
       * row is accepted, and no pass is possible after any rejection. */
      if(++decode_rows[k]>(k?1100u:350u)){gst_sample_unref(sample);stage=10;goto done;}
      gboolean rejected=k?a.audio_reject!=0:a.video_reject!=0;
      gboolean good=FALSE;
      if(!rejected)good=k?mp4_audio(sample,&a):mp4_video(sample,&a,c);
      gst_sample_unref(sample);
      if(!good){discarded[k]++;if(!first_reject)first_reject=5+k;}
    }
    if(all_eos&&!progress)break;
    if(!progress)g_usleep(1000);
  }
  stage=7;
  if(!gst_app_sink_is_eos(GST_APP_SINK(sinks[0]))||!gst_app_sink_is_eos(GST_APP_SINK(sinks[1])))goto done;
  if(!eos_seen){
    msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  }
  printf("C545D_RTSP_MP4_DECODE_DRAIN,video_rows=%u,audio_rows=%u,video_discarded=%u,audio_discarded=%u,eos=1,video_reject=%u,audio_reject=%u\n",
    decode_rows[0],decode_rows[1],discarded[0],discarded[1],a.video_reject,a.audio_reject);
  stage=8;
  if(!a.anchor_set||a.frames<330||a.seen[0]!=330||a.seen[1]!=330||
     a.last[0]!=329||a.last[1]!=329||!a.audio_samples)goto done;
  stage=9;
  /* Recheck all decoded rows after the common left anchor is known,
   * including any right-only leading frames before the left anchor. */
  for(guint i=0;i<a.frames;i++)for(guint k=0;k<2;k++)if(a.ids[i][k]>=0){
    gint64 e=(gint64)a.video_pts[i]-(gint64)c[k].pts[a.ids[i][k]]-a.common;
    guint64 d=(guint64)(e<0?-e:e);
    a.video_peak[k]=MAX(a.video_peak[k],d);
  }
  /* Audit first decoded audio position with the SAME video-derived offset.
   * 45ms is the prior synthetic AAC fixture limit, not production approval. */
  gint64 ae=(gint64)a.audio_first-(gint64)c[2].pts[0]-a.common;
  guint64 audio_error=(guint64)(ae<0?-ae:ae);
  printf("C545D_RTSP_MP4_TIMING,left_peak_ns=%llu,right_peak_ns=%llu,pair_peak_ns=%llu,audio_start_error_ns=%llu,audio_gap_ns=%llu\n",
    (unsigned long long)a.video_peak[0],(unsigned long long)a.video_peak[1],(unsigned long long)a.pair_peak,
    (unsigned long long)audio_error,(unsigned long long)a.audio_gap);
  if(first_reject){stage=first_reject;goto done;}
  if(a.video_peak[0]>GST_SECOND/15+1||a.video_peak[1]>GST_SECOND/15+1||
     a.pair_peak>GST_SECOND/15+1||audio_error>45*GST_MSECOND||a.audio_gap>GST_SECOND/48000+1||
     a.audio_samples<1056000-2048||a.audio_samples>1056000+2048)goto done;
  stage=0;ok=TRUE;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  for(guint i=0;i<a.frames;i++)
    printf("C545D_RTSP_MP4_FRAME,index=%u,pts_ns=%llu,left_id=%d,right_id=%d\n",i,(unsigned long long)a.video_pts[i],a.ids[i][0],a.ids[i][1]);
  printf("C545D_RTSP_MP4_REJECT_SUMMARY,video_reason=%u,audio_reason=%u,audio_first_ns=%llu,audio_gap_ns=%llu\n",
    a.video_reject,a.audio_reject,(unsigned long long)a.audio_first,(unsigned long long)a.audio_gap);
  printf("C545D_RTSP_MP4_RESULT,complete=%d,stage=%u,frames=%u,left_unique=%u,right_unique=%u,left_absent=%u,right_absent=%u,audio_samples=%llu,production_qualification_implied=0\n",
    ok,stage,a.frames,a.seen[0],a.seen[1],a.absent[0],a.absent[1],(unsigned long long)a.audio_samples);
  for(guint k=0;k<2;k++)if(sinks[k])gst_object_unref(sinks[k]);
  if(file)gst_object_unref(file);if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);
  if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok;
}
