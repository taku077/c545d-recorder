/* Disposable CI-only MP4 roundtrip of the actual corrected RTSP bridge.
 * Raw bridge counts and source oracle remain mandatory. Decode all media,
 * associate both video halves by synthetic barcode, and compare against
 * the explicitly rebased common zero media origin, not the first displayed
 * (possibly repeated) video frame. No fitted offset or per-track re-anchoring.
 * Content onset audit: independent source oracle, fixed four markers. */
#include <glib/gstdio.h>
#include <gst/audio/gstaudiometa.h>
#define MP4_FRAME_MAX 336u
#define MP4_MARKERS 4u
#define MP4_AUDIO_WINDOW 240u /* 5 ms at 48 kHz */
typedef struct {
  guint frames, seen[2], last[2], absent[2], checker_tail[2], bad, video_reject, audio_reject;
  gboolean ended[2];
  guint64 video_peak[2], pair_peak, audio_first, audio_samples, audio_gap;
  guint64 video_pts[MP4_FRAME_MAX];
  gint ids[MP4_FRAME_MAX][2];
  gboolean content_on[3];
  guint content_n[3],content_id[2][MP4_MARKERS];
  guint64 content_pts[3][MP4_MARKERS];
  guint win_n,high_run,low_run;
  guint64 win_energy,high_start;
  guint64 audio_last_pts,audio_last_samples,audio_last_seg_start,audio_last_seg_stop,audio_last_duration;
} Mp4Audit;
/* Pinned compositor 1.28.8 planar I420 background: alternating 8x8
 * luma tiles 80/160, neutral chroma. Validate 16 separated 16x16 cells
 * (64 tile means, sampled away from edges), not just ambiguous barcode.
 * Bounded tolerance for lossy H264, never recognize uniform gray as checker. */
static gboolean mp4_checker(const guint8 *y,gint stride,guint k){
  if(!y||stride<2560||k>1)return FALSE;
  for(guint gy=0;gy<4;gy++)for(guint gx=0;gx<4;gx++){
    guint x=k*1280+64+gx*320,yy=32+gy*192;
    guint means[4]={0};
    for(guint j=0;j<2;j++)for(guint i=0;i<2;i++){
      guint sum=0;
      for(guint dy=2;dy<6;dy++)for(guint dx=2;dx<6;dx++)
        sum+=y[(yy+j*8+dy)*stride+x+i*8+dx];
      guint v=(sum+8)/16,expected=((i+j)&1)?160u:80u;
      if(v+24<expected||v>expected+24)return FALSE;
      means[j*2+i]=v;
    }
    if(MIN(means[1],means[2])<MAX(means[0],means[3])+40)return FALSE;
  }
  return TRUE;
}
static gboolean mp4_tail_allowed(guint seen,guint last,guint prior,guint64 pts,guint64 raw_last){
  const guint64 period=GST_SECOND/15+1;
  /* A single endpoint frame only, all source IDs already seen. The
   * output grid can end within a frame of the actual raw end. */
  return seen==330&&last==329&&!prior&&pts>raw_last&&
    pts-raw_last<=2*period;
}
static gboolean mp4_checker_selftest(void){
  guint8 *y=g_try_malloc(2560u*720u);if(!y)return FALSE;
  for(guint yy=0;yy<720;yy++)for(guint x=0;x<2560;x++)
    y[yy*2560+x]=(((x/8+yy/8)&1)?160:80);
  gboolean ok=mp4_checker(y,2560,0)&&mp4_checker(y,2560,1);
  /* Corrupt one cell on right; left must still qualify. */
  for(guint yy=32;yy<48;yy++)memset(y+yy*2560+1280+64,112,16);
  ok=ok&&mp4_checker(y,2560,0)&&!mp4_checker(y,2560,1);
  memset(y,112,2560u*720u);ok=ok&&!mp4_checker(y,2560,0);
  memset(y,16,2560u*720u);ok=ok&&!mp4_checker(y,2560,1);
  g_free(y);
  ok=ok&&mp4_tail_allowed(330,329,0,22000000000ULL,21933333333ULL)&&
    !mp4_tail_allowed(329,328,0,22000000000ULL,21933333333ULL)&&
    !mp4_tail_allowed(330,329,1,22000000000ULL,21933333333ULL)&&
    !mp4_tail_allowed(330,329,0,21933333333ULL,21933333333ULL)&&
    !mp4_tail_allowed(330,329,0,22200000000ULL,21933333333ULL);
  printf("C545D_RTSP_MP4_CHECKER_SELFTEST,pass=%d\n",ok);return ok;
}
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
static gboolean mp4_video(GstSample *s,Mp4Audit *a,const Census c[3],guint64 origin){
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
  gboolean valid=GST_CLOCK_TIME_IS_VALID(pts)&&pts<GST_CLOCK_TIME_NONE-origin;
  if(valid)pts+=origin;
  gboolean ok=valid&&(!a->frames||pts>a->video_pts[a->frames-1]);
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  gint ids[2]={-2,-2};
  if(stride>0){ids[0]=mp4_id(y,stride,0);ids[1]=mp4_id(y,stride,1);}
  gboolean checker[2]={FALSE,FALSE};
  if(ok&&stride>=2560)for(guint k=0;k<2;k++){
    guint n=c[k].count;
    gboolean tail=n==330?mp4_tail_allowed(a->seen[k],a->last[k],a->checker_tail[k],pts,c[k].pts[329]):
      n>0&&n<330&&a->seen[k]==n&&a->last[k]==n-1&&!a->checker_tail[k]&&
      pts>c[k].pts[n-1]&&pts-c[k].pts[n-1]<=2*(GST_SECOND/15+1);
    if(ids[k]==-2&&ids[1-k]>=0&&mp4_checker(y,stride,k)&&tail){
      checker[k]=TRUE;ids[k]=-1;
    }
  }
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
  /* Separate central marker from top-band identity. No fitting of
   * brightness event times to the source markers. */
  for(guint k=0;k<2;k++)if(ids[k]>=0){
    guint sum=0;
    for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)
      sum+=y[(360+dy)*stride+(gint)(640+k*1280)+dx];
    if(sum>25*70&&sum<25*180){a->video_reject=9;gst_video_frame_unmap(&vf);return FALSE;}
    gboolean on=sum>=25*180;
    if(on&&!a->content_on[k]){
      if(a->content_n[k]>=MP4_MARKERS){a->video_reject=9;gst_video_frame_unmap(&vf);return FALSE;}
      guint i=a->content_n[k]++;
      a->content_pts[k][i]=pts;a->content_id[k][i]=(guint)ids[k];
    }
    a->content_on[k]=on;
  }
  gst_video_frame_unmap(&vf);
  for(guint k=0;k<2;k++){
    if(ids[k]<0){
      if(checker[k]){
        a->checker_tail[k]++;
        printf("C545D_RTSP_MP4_CHECKER_TAIL,track=%u,index=%u,pts_ns=%llu,raw_last_ns=%llu\n",
          k,a->frames,(unsigned long long)pts,(unsigned long long)c[k].pts[c[k].count-1]);
      }
      a->absent[k]++;
      if(a->seen[k])a->ended[k]=TRUE;
      if(a->absent[k]>3){a->video_reject=7;return FALSE;}
      continue;
    }
    guint id=(guint)ids[k];
    if(id>=c[k].count||a->ended[k]||(!a->seen[k]&&id!=0)||(a->seen[k]&&(id<a->last[k]||id>a->last[k]+1))){
      a->video_reject=8;
      printf("C545D_RTSP_MP4_ID_REJECT,track=%u,index=%u,id=%u,last=%u,seen=%u,ended=%d\n",k,a->frames,id,a->last[k],a->seen[k],a->ended[k]);return FALSE;
    }
    if(!a->seen[k]||id!=a->last[k])a->seen[k]++;
    a->last[k]=id;
    a->video_peak[k]=MAX(a->video_peak[k],rt_distance(pts,c[k].pts[id]));
  }
  if(ids[0]>=0&&ids[1]>=0){
    guint64 delta=rt_distance(c[0].pts[ids[0]],c[1].pts[ids[1]]);
    a->pair_peak=MAX(a->pair_peak,delta);
  }
  a->video_pts[a->frames]=pts;
  a->ids[a->frames][0]=ids[0];a->ids[a->frames][1]=ids[1];a->frames++;
  return TRUE;
}
/* PCM envelope: 5ms windows across AAC buffer boundaries, three
 * consecutive high/low windows to reject isolated codec ringing.
 * Timestamp is the beginning of the first qualifying high window.
 * Energy threshold 2000 RMS, well below synthetic source tone.
 * No sample payload retention, bounded four marker rows. */
static gboolean mp4_audio_content(Mp4Audit *a,const guint8 *d,guint n){
  for(guint j=0;j<n;j++){
    gint64 sample=(gint16)GST_READ_UINT16_LE(d+2*j);
    a->win_energy+=(guint64)(sample*sample);
    if(++a->win_n!=MP4_AUDIO_WINDOW)continue;
    guint64 first=a->audio_samples+j+1-MP4_AUDIO_WINDOW;
    gboolean high=a->win_energy>=G_GUINT64_CONSTANT(4000000)*MP4_AUDIO_WINDOW;
    a->win_energy=0;a->win_n=0;
    if(high){
      a->low_run=0;
      if(!a->high_run)a->high_start=first;
      if(a->high_run<3)a->high_run++;
      if(!a->content_on[2]&&a->high_run==3){
        if(a->content_n[2]>=MP4_MARKERS)return FALSE;
        a->content_pts[2][a->content_n[2]++]=a->audio_first+
          gst_util_uint64_scale(a->high_start,GST_SECOND,48000);
        a->content_on[2]=TRUE;
      }
    }else{
      a->high_run=0;
      if(a->low_run<3)a->low_run++;
      if(a->low_run==3)a->content_on[2]=FALSE;
    }
  }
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
    ok=mp4_audio_content(a,m.data,(guint)(m.size/2));
    a->audio_last_pts=pts;a->audio_last_samples=m.size/2;
    const GstSegment *seg=gst_sample_get_segment(s);
    a->audio_last_seg_start=seg->start;a->audio_last_seg_stop=seg->stop;
    a->audio_last_duration=GST_BUFFER_DURATION(b);
    a->audio_samples+=m.size/2;
    ok=ok&&a->audio_samples<=1056000+4096;
  }
  if(!ok){
    a->audio_reject=2;
    printf("C545D_RTSP_MP4_AUDIO_REJECT,pts_ns=%llu,bytes=%llu,rate=%d,channels=%d,samples=%llu\n",
      (unsigned long long)pts,(unsigned long long)m.size,rate,channels,(unsigned long long)a->audio_samples);
  }
  gst_buffer_unmap(b,&m);return ok;
}
/* Source element pad names are inherited from its underlying demuxer.
 * Report actual names/caps; no media payload or unbounded per-frame logs. */
static void mp4_pad_added(GstElement *element,GstPad *pad,gpointer unused){
  (void)element;(void)unused;
  GstCaps *caps=gst_pad_get_current_caps(pad);
  const gchar *type=caps&&!gst_caps_is_empty(caps)&&!gst_caps_is_any(caps)?
    gst_structure_get_name(gst_caps_get_structure(caps,0)):"unknown";
  printf("C545D_RTSP_MP4_SOURCE_PAD,name=%s,type=%s\n",GST_PAD_NAME(pad),type);
  if(caps)gst_caps_unref(caps);
}
/* CI-only finite diagnostic of the exact AAC access units entering the
 * decoder. Hash framed encoded bytes, not timestamps, with one cumulative
 * digest across the independent fragments. No media payload is exported.
 * Capture clipping metadata and segment limits, including final AU. */
typedef struct {
  GChecksum *sum;
  guint count,bad,segments,clip_rows,clip_default,clip_other;
  guint64 bytes,clip_start,clip_stop,last_pts,last_duration,last_size;
  guint64 seg_start,seg_stop,seg_time,seg_base,last_clip_start,last_clip_stop;
} Mp4AacTrace;
static GstPadProbeReturn mp4_aac_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Mp4AacTrace *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM){
    GstEvent *event=GST_PAD_PROBE_INFO_EVENT(info);
    if(GST_EVENT_TYPE(event)==GST_EVENT_SEGMENT){
      const GstSegment *s=NULL;gst_event_parse_segment(event,&s);
      if(s&&s->format==GST_FORMAT_TIME){
        t->segments++;t->seg_start=s->start;t->seg_stop=s->stop;t->seg_time=s->time;t->seg_base=s->base;
      }else t->bad++;
    }
  }else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstMapInfo m;
    if(++t->count>1200||!b||!gst_buffer_map(b,&m,GST_MAP_READ)){t->bad++;return GST_PAD_PROBE_OK;}
    if(m.size>65536||t->bytes+m.size>16*1024*1024){t->bad++;gst_buffer_unmap(b,&m);return GST_PAD_PROBE_OK;}
    guint64 n=GUINT64_TO_LE((guint64)m.size);
    g_checksum_update(t->sum,(const guchar *)&n,sizeof(n));
    g_checksum_update(t->sum,m.data,(gssize)m.size);
    t->bytes+=m.size;t->last_size=m.size;
    gst_buffer_unmap(b,&m);
    t->last_pts=GST_BUFFER_PTS(b);t->last_duration=GST_BUFFER_DURATION(b);
    t->last_clip_start=t->last_clip_stop=0;
    GstAudioClippingMeta *clip=gst_buffer_get_audio_clipping_meta(b);
    if(clip){
      t->clip_rows++;t->last_clip_start=clip->start;t->last_clip_stop=clip->end;
      if(clip->format==GST_FORMAT_DEFAULT){t->clip_default++;t->clip_start+=clip->start;t->clip_stop+=clip->end;}
      else t->clip_other++;
    }
  }
  return GST_PAD_PROBE_OK;
}
static gboolean mp4_aac_attach(GstElement *p,Mp4AacTrace *t){
  GstElement *decoder=gst_bin_get_by_name(GST_BIN(p),"aac_decoder");
  GstPad *pad=decoder?gst_element_get_static_pad(decoder,"sink"):NULL;
  if(decoder)gst_object_unref(decoder);
  if(!pad||!t->sum){if(pad)gst_object_unref(pad);return FALSE;}
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,mp4_aac_probe,t,NULL);
  gst_object_unref(pad);return token!=0;
}
static void mp4_aac_report(const gchar *mode,guint index,const Mp4AacTrace *t,const Mp4Audit *a){
  printf("C545D_AAC_INPUT,mode=%s,index=%u,count=%u,bytes=%llu,bad=%u,segments=%u,clip_rows=%u,clip_default=%u,clip_other=%u,clip_start=%llu,clip_end=%llu,last_pts_ns=%llu,last_duration_ns=%llu,last_size=%llu,last_clip_start=%llu,last_clip_end=%llu,segment_start_ns=%llu,segment_stop_ns=%llu,segment_time_ns=%llu,segment_base_ns=%llu\n",
    mode,index,t->count,(unsigned long long)t->bytes,t->bad,t->segments,t->clip_rows,t->clip_default,t->clip_other,
    (unsigned long long)t->clip_start,(unsigned long long)t->clip_stop,(unsigned long long)t->last_pts,
    (unsigned long long)t->last_duration,(unsigned long long)t->last_size,(unsigned long long)t->last_clip_start,
    (unsigned long long)t->last_clip_stop,(unsigned long long)t->seg_start,(unsigned long long)t->seg_stop,
    (unsigned long long)t->seg_time,(unsigned long long)t->seg_base);
  printf("C545D_AAC_OUTPUT,mode=%s,index=%u,samples=%llu,last_pts_ns=%llu,last_samples=%llu,last_duration_ns=%llu,segment_start_ns=%llu,segment_stop_ns=%llu\n",
    mode,index,(unsigned long long)a->audio_samples,(unsigned long long)a->audio_last_pts,
    (unsigned long long)a->audio_last_samples,(unsigned long long)a->audio_last_duration,
    (unsigned long long)a->audio_last_seg_start,(unsigned long long)a->audio_last_seg_stop);
}
static gboolean mp4_roundtrip(const gchar *path,const Census c[3],gboolean split_mode,gboolean partial){
  gboolean ok=FALSE;GError *err=NULL;GstElement *p=NULL,*file=NULL,*sinks[2]={NULL};
  GstBus *bus=NULL;GstMessage *msg=NULL;Mp4Audit a={0};guint stage=1;
  Mp4AacTrace trace={0};trace.sum=g_checksum_new(G_CHECKSUM_SHA256);
  if(!mp4_checker_selftest())goto done;
  if(!split_mode){
    GStatBuf info;gboolean exists=g_stat(path,&info)==0;
    printf("C545D_RTSP_MP4_FILE,stat_ok=%d,bytes=%llu\n",exists,(unsigned long long)(exists?info.st_size:0));
    if(!exists||info.st_size<=0)goto done;
  }
  stage=2;
  gchar *pipeline=g_strdup_printf("%s d.video_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! h264parse ! video/x-h264,profile=high ! avdec_h264 ! videoconvert ! video/x-raw,format=I420 ! appsink name=vs sync=false async=false max-buffers=8 drop=false "
    "d.audio_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! aacparse ! avdec_aac name=aac_decoder ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! appsink name=as sync=false async=false max-buffers=16 drop=false",
    split_mode?"splitmuxsrc name=d num-open-fragments=2 num-lookahead=1":"filesrc name=input ! qtdemux name=d");
  p=gst_parse_launch(pipeline,&err);g_free(pipeline);
  if(!p||err)goto done;
  file=gst_bin_get_by_name(GST_BIN(p),split_mode?"d":"input");sinks[0]=gst_bin_get_by_name(GST_BIN(p),"vs");sinks[1]=gst_bin_get_by_name(GST_BIN(p),"as");
  bus=gst_element_get_bus(p);
  if(!file||!sinks[0]||!sinks[1]||!bus||!mp4_aac_attach(p,&trace))goto done;
  GstElement *demux=gst_bin_get_by_name(GST_BIN(p),"d");
  if(!demux)goto done;
  g_signal_connect(demux,"pad-added",G_CALLBACK(mp4_pad_added),NULL);
  gst_object_unref(demux);
  gchar *location=split_mode?g_build_filename(path,"segment-*.mp4",NULL):g_strdup(path);
  g_object_set(file,"location",location,NULL);g_free(location);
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
      if(!rejected)good=k?mp4_audio(sample,&a):mp4_video(sample,&a,c,0);
      gst_sample_unref(sample);
      if(!good){discarded[k]++;if(!first_reject)first_reject=5+k;}
    }
    if(all_eos&&!progress)break;
    if(!progress)g_usleep(1000);
  }
  stage=7;
  if(!gst_app_sink_is_eos(GST_APP_SINK(sinks[0]))||!gst_app_sink_is_eos(GST_APP_SINK(sinks[1]))){
    printf("C545D_RTSP_MP4_DRAIN_TIMEOUT,video_rows=%u,audio_rows=%u,video_eos=%d,audio_eos=%d,bus_eos=%d\n",
      decode_rows[0],decode_rows[1],gst_app_sink_is_eos(GST_APP_SINK(sinks[0])),
      gst_app_sink_is_eos(GST_APP_SINK(sinks[1])),eos_seen);
    goto done;
  }
  if(!eos_seen){
    msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  }
  printf("C545D_RTSP_MP4_DECODE_DRAIN,video_rows=%u,audio_rows=%u,video_discarded=%u,audio_discarded=%u,eos=1,video_reject=%u,audio_reject=%u\n",
    decode_rows[0],decode_rows[1],discarded[0],discarded[1],a.video_reject,a.audio_reject);
  stage=8;
  if(!c[0].count||!c[1].count||!c[2].count)goto done;
  if(!partial&&(c[0].count!=330||c[1].count!=330||c[2].count!=550))goto done;
  if(a.frames<MAX(c[0].count,c[1].count)||a.seen[0]!=c[0].count||a.seen[1]!=c[1].count||
     a.last[0]!=c[0].count-1||a.last[1]!=c[1].count-1||!a.audio_samples)goto done;
  stage=9;
  /* The raw pad census is already in the one common zero-based output
   * timeline. Do not fit an offset to any decoded video or audio row.
   * 45ms is the prior synthetic AAC fixture limit, not production approval. */
  guint64 audio_error=rt_distance(a.audio_first,c[2].pts[0]);
  printf("C545D_RTSP_MP4_TIMING,left_peak_ns=%llu,right_peak_ns=%llu,pair_peak_ns=%llu,audio_start_error_ns=%llu,audio_gap_ns=%llu\n",
    (unsigned long long)a.video_peak[0],(unsigned long long)a.video_peak[1],(unsigned long long)a.pair_peak,
    (unsigned long long)audio_error,(unsigned long long)a.audio_gap);
  if(first_reject){stage=first_reject;goto done;}
  guint64 expected_audio=(guint64)c[2].count*1920; /* 40ms raw PCMA buffers at 48kHz */
  if(a.video_peak[0]>GST_SECOND/15+1||a.video_peak[1]>GST_SECOND/15+1||
     a.pair_peak>GST_SECOND/15+1||audio_error>45*GST_MSECOND||a.audio_gap>GST_SECOND/48000+1||
     rt_distance(a.audio_samples,expected_audio)>2048)goto done;
  stage=11;
  if(!partial)for(guint k=0;k<3;k++)if(a.content_n[k]!=MP4_MARKERS||a.content_on[k])goto done;
  stage=0;ok=TRUE;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  mp4_aac_report(split_mode?"continuous":"single",0,&trace,&a);
  if(trace.sum){
    printf("C545D_AAC_DIGEST,mode=%s,count=%u,bytes=%llu,bad=%u,sha256=%s\n",
      split_mode?"continuous":"single",trace.count,(unsigned long long)trace.bytes,trace.bad,g_checksum_get_string(trace.sum));
    g_checksum_free(trace.sum);
  }
  for(guint i=0;i<a.frames;i++)
    printf("C545D_RTSP_MP4_FRAME,index=%u,pts_ns=%llu,left_id=%d,right_id=%d\n",i,(unsigned long long)a.video_pts[i],a.ids[i][0],a.ids[i][1]);
  for(guint k=0;k<3;k++)for(guint i=0;i<a.content_n[k];i++)
    printf("C545D_MP4_CONTENT_MARKER,track=%u,index=%u,ordinal=%u,pts_ns=%llu\n",
      k,i,k<2?a.content_id[k][i]:G_MAXUINT,(unsigned long long)a.content_pts[k][i]);
  printf("C545D_MP4_CONTENT_CENSUS,left=%u,right=%u,audio=%u\n",a.content_n[0],a.content_n[1],a.content_n[2]);
  printf("C545D_RTSP_MP4_REJECT_SUMMARY,video_reason=%u,audio_reason=%u,audio_first_ns=%llu,audio_gap_ns=%llu\n",
    a.video_reject,a.audio_reject,(unsigned long long)a.audio_first,(unsigned long long)a.audio_gap);
  printf("C545D_RTSP_MP4_CHECKER_CENSUS,left=%u,right=%u\n",a.checker_tail[0],a.checker_tail[1]);
  if(partial)printf("C545D_RECONNECT_PARTIAL_DECODE,complete=%d,stage=%u,left_expected=%u,right_expected=%u,audio_expected=%llu,left_unique=%u,right_unique=%u,audio_samples=%llu,production_qualification_implied=0\n",
    ok,stage,c[0].count,c[1].count,(unsigned long long)c[2].count*1920,a.seen[0],a.seen[1],(unsigned long long)a.audio_samples);
  printf("C545D_RTSP_MP4_RESULT,complete=%d,stage=%u,frames=%u,left_unique=%u,right_unique=%u,left_absent=%u,right_absent=%u,audio_samples=%llu,production_qualification_implied=0\n",
    ok,stage,a.frames,a.seen[0],a.seen[1],a.absent[0],a.absent[1],(unsigned long long)a.audio_samples);
  for(guint k=0;k<2;k++)if(sinks[k])gst_object_unref(sinks[k]);
  if(file)gst_object_unref(file);if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);
  if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok;
}

/* Independent fragment playback. Fresh qtdemux + decoders for every file,
 * not splitmuxsrc. Only recorded splitmuxsink boundary supplies the offset.
 * No fitted per-file or per-track offsets. Existing continuous gate remains
 * mandatory. Audio boundary delta is measured separately from continuity
 * within a fragment, since AAC access units are 1024 samples. */
static gboolean mp4_standalone(const gchar *dir,const Census c[3],guint count,const guint64 *opened,const guint64 *closed){
  Mp4Audit video={0};
  guint64 total_audio=0,prior_audio_end=0,peak_audio_boundary=0,peak_video_step=0;
  guint audio_markers=0,decoded=0,total_au=0,total_bad=0;
  guint64 total_encoded_bytes=0;
  GChecksum *sum=g_checksum_new(G_CHECKSUM_SHA256);
  gboolean ok=FALSE;
  for(guint f=0;f<count;f++){
    gboolean good=FALSE,eos=FALSE;
    guint stage=1,rows[2]={0};
    guint before=video.frames;
    Mp4Audit audio={0};Mp4AacTrace trace={0};trace.sum=sum;
    GstElement *p=NULL,*file=NULL,*sinks[2]={NULL};
    GstBus *bus=NULL;GstMessage *msg=NULL;GError *err=NULL;
    gchar *name=g_strdup_printf("segment-%03u.mp4",f),*path=g_build_filename(dir,name,NULL);
    p=gst_parse_launch(
      "filesrc name=input ! qtdemux name=d "
      "d.video_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! h264parse ! video/x-h264,profile=high ! avdec_h264 ! videoconvert ! video/x-raw,format=I420 ! appsink name=vs sync=false async=false max-buffers=8 drop=false "
      "d.audio_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! aacparse ! avdec_aac name=aac_decoder ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! appsink name=as sync=false async=false max-buffers=16 drop=false",&err);
    if(!p||err)goto fragment_done;
    stage=2;
    file=gst_bin_get_by_name(GST_BIN(p),"input");
    sinks[0]=gst_bin_get_by_name(GST_BIN(p),"vs");sinks[1]=gst_bin_get_by_name(GST_BIN(p),"as");
    bus=gst_element_get_bus(p);
    if(!file||!sinks[0]||!sinks[1]||!bus||!mp4_aac_attach(p,&trace))goto fragment_done;
    g_object_set(file,"location",path,NULL);
    if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto fragment_done;
    stage=3;
    guint64 wall=gst_util_get_timestamp();
    while(gst_util_get_timestamp()-wall<30*GST_SECOND){
      gboolean progress=FALSE,all_eos=TRUE;
      msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
      if(msg){
        if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR)goto fragment_done;
        eos=TRUE;gst_message_unref(msg);msg=NULL;
      }
      for(guint k=0;k<2;k++){
        GstAppSink *s=GST_APP_SINK(sinks[k]);
        if(!gst_app_sink_is_eos(s))all_eos=FALSE;
        GstSample *sample=gst_app_sink_try_pull_sample(s,0);
        if(!sample)continue;
        progress=TRUE;
        gboolean accepted=++rows[k] <= (k?1100u:MP4_FRAME_MAX);
        if(accepted)accepted=k?mp4_audio(sample,&audio):mp4_video(sample,&video,c,opened[f]);
        gst_sample_unref(sample);
        if(!accepted){stage=4+k;goto fragment_done;}
      }
      if(all_eos&&!progress)break;
      if(!progress)g_usleep(1000);
    }
    stage=6;
    if(!gst_app_sink_is_eos(GST_APP_SINK(sinks[0]))||!gst_app_sink_is_eos(GST_APP_SINK(sinks[1])))goto fragment_done;
    if(!eos){
      msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
      if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto fragment_done;
      eos=TRUE;
    }
    stage=7;
    if(video.frames<=before||!audio.audio_samples||audio.audio_gap>GST_SECOND/48000+1)goto fragment_done;
    guint64 first=video.video_pts[before],last=video.video_pts[video.frames-1];
    guint64 af=opened[f]+audio.audio_first;
    guint64 ae=af+gst_util_uint64_scale_int_round(audio.audio_samples,GST_SECOND,48000);
    guint64 boundary=f?rt_distance(af,prior_audio_end):rt_distance(af,c[2].pts[0]);
    peak_audio_boundary=MAX(peak_audio_boundary,boundary);
    for(guint i=MAX(before,1u);i<video.frames;i++)
      peak_video_step=MAX(peak_video_step,rt_distance(video.video_pts[i]-video.video_pts[i-1],GST_SECOND/15));
    printf("C545D_SPLIT_STANDALONE_TIMING,index=%u,video_first_ns=%llu,video_last_ns=%llu,audio_first_ns=%llu,audio_end_ns=%llu,audio_boundary_error_ns=%llu,audio_gap_ns=%llu\n",
      f,(unsigned long long)first,(unsigned long long)last,(unsigned long long)af,(unsigned long long)ae,
      (unsigned long long)boundary,(unsigned long long)audio.audio_gap);
    for(guint i=0;i<audio.content_n[2];i++)
      printf("C545D_SPLIT_CONTENT_MARKER,track=2,index=%u,ordinal=%u,pts_ns=%llu,fragment=%u\n",
        audio_markers+i,G_MAXUINT,(unsigned long long)(opened[f]+audio.content_pts[2][i]),f);
    for(guint k=0;k<2;k++)for(guint i=0;i<video.content_n[k];i++){
      guint64 t=video.content_pts[k][i];
      if(t>=opened[f]&&t<closed[f])
        printf("C545D_SPLIT_CONTENT_MARKER,track=%u,index=%u,ordinal=%u,pts_ns=%llu,fragment=%u\n",
          k,i,video.content_id[k][i],(unsigned long long)t,f);
    }
    stage=8;
    if(rt_distance(first,opened[f])>1||last>closed[f]+GST_SECOND/15+1||
       (f&&boundary>gst_util_uint64_scale_int_round(1024,GST_SECOND,48000)+1)||
       (!f&&boundary>45*GST_MSECOND)||
       peak_video_step>1)goto fragment_done;
    prior_audio_end=ae;total_audio+=audio.audio_samples;audio_markers+=audio.content_n[2];
    decoded++;stage=0;good=TRUE;
fragment_done:
    if(p)gst_element_set_state(p,GST_STATE_NULL);
    mp4_aac_report("standalone",f,&trace,&audio);
    total_au+=trace.count;total_bad+=trace.bad;total_encoded_bytes+=trace.bytes;
    printf("C545D_SPLIT_STANDALONE_FILE,index=%u,complete=%d,stage=%u,eos=%d,video_rows=%u,audio_rows=%u,audio_samples=%llu,video_reason=%u,audio_reason=%u\n",
      f,good,stage,eos,rows[0],rows[1],(unsigned long long)audio.audio_samples,video.video_reject,audio.audio_reject);
    for(guint k=0;k<2;k++)if(sinks[k])gst_object_unref(sinks[k]);
    if(file)gst_object_unref(file);if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);
    if(p)gst_object_unref(p);if(err)g_error_free(err);g_free(path);g_free(name);
    if(!good)goto done;
  }
  ok=decoded==count&&video.seen[0]==330&&video.seen[1]==330&&video.last[0]==329&&video.last[1]==329&&
    video.content_n[0]==MP4_MARKERS&&video.content_n[1]==MP4_MARKERS&&audio_markers==MP4_MARKERS&&
    video.video_peak[0]<=GST_SECOND/15+1&&video.video_peak[1]<=GST_SECOND/15+1&&
    video.pair_peak<=GST_SECOND/15+1&&total_audio>=1056000-2048&&total_audio<=1056000+2048;
done:
  if(sum){
    printf("C545D_AAC_DIGEST,mode=standalone,count=%u,bytes=%llu,bad=%u,sha256=%s\n",
      total_au,(unsigned long long)total_encoded_bytes,total_bad,g_checksum_get_string(sum));
    g_checksum_free(sum);
  }
  printf("C545D_SPLIT_STANDALONE_RESULT,complete=%d,decoded=%u,expected=%u,left_unique=%u,right_unique=%u,audio_samples=%llu,audio_markers=%u,video_step_error_ns=%llu,audio_boundary_error_ns=%llu,production_qualification_implied=0\n",
    ok,decoded,count,video.seen[0],video.seen[1],(unsigned long long)total_audio,audio_markers,
    (unsigned long long)peak_video_step,(unsigned long long)peak_audio_boundary);
  return ok;
}
