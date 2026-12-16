/* Hosted CI only: independently decode the short native candidate MP4.
 * First synthetic bright/tone marker, full-resolution video barcode.
 * No camera content, no independent per-track clock alignment. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <stdio.h>
typedef struct {guint count,id;guint64 pts;gboolean found;} Mark;
static gboolean report_all_ids=FALSE,ids_only=FALSE;
/* Independent decoded running-time census, not a cross-file clock mapping.
 * Audio duration is derived from actual S16LE mono sample count. */
typedef struct {
  guint buffers,invalid_duration;
  guint64 units,first,last,end,gap,overlap;
  gboolean prev_end_valid;
} Timing;
static gboolean timing_add(Timing *a,GstBuffer *b,guint64 t,guint k){
  guint64 units=k==0?1:gst_buffer_get_size(b)/2;
  guint64 dur=k==0?GST_BUFFER_DURATION(b):gst_util_uint64_scale(units,GST_SECOND,48000);
  if(!units||a->units>G_MAXUINT64-units||a->buffers==G_MAXUINT)return FALSE;
  if(!a->buffers)a->first=t;
  if(a->prev_end_valid){
    if(t>a->end)a->gap=MAX(a->gap,t-a->end);
    if(t<a->end)a->overlap=MAX(a->overlap,a->end-t);
  }
  a->buffers++;a->units+=units;a->last=t;
  a->prev_end_valid=GST_CLOCK_TIME_IS_VALID(dur)&&dur&&t<G_MAXUINT64-dur;
  if(a->prev_end_valid)a->end=t+dur;
  else{a->invalid_duration++;a->end=0;}
  return TRUE;
}
static gboolean video_mark(GstSample *s,guint64 t,Mark m[3]){
  GstVideoInfo vi;GstVideoFrame vf={0};
  if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))||
     GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||GST_VIDEO_INFO_WIDTH(&vi)!=2560||
     GST_VIDEO_INFO_HEIGHT(&vi)!=720||GST_VIDEO_INFO_FPS_N(&vi)!=15||GST_VIDEO_INFO_FPS_D(&vi)!=1||
     !gst_video_frame_map(&vf,&vi,gst_sample_get_buffer(s),GST_MAP_READ))return FALSE;
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  gboolean ok=stride>=2560;
  for(guint k=0;k<2&&ok;k++){
    m[k].count++;
    guint center=0;
    for(guint j=340;j<360;j++)for(guint i=620;i<640;i++)center+=y[j*stride+k*1280+i];
    /* Decode every synthetic barcode for separate whole-file evidence.
     * Invalid non-marker rows are reported, not silently treated as proof. */
    guint id=0;gboolean valid=TRUE;
    for(guint bit=0;bit<12;bit++){
      guint x=k*1280+(bit+2)*1280/16,yy=3*720/32,sum=0;
      for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
      guint v=sum>=25*180?1:sum<=25*70?0:2;
      if(v==2||(bit==0&&v!=1)||(bit==11&&v!=0)){valid=FALSE;break;}
      if(bit>0&&bit<11&&v==1)id|=1u<<(bit-1);
    }
    valid=valid&&id>=k*512&&id<k*512+330;
    if(report_all_ids)printf("C545D_NATIVE_DECODE_ID,track=%u,row=%u,id=%d,pts_ns=%llu\n",
      k,m[k].count-1,valid?(gint)(id-k*512):-1,(unsigned long long)t);
    if(ids_only||center<400*180||m[k].found)continue;
    if(!valid){ok=FALSE;break;}
    m[k].found=TRUE;m[k].id=id-k*512;m[k].pts=t;
  }
  gst_video_frame_unmap(&vf);return ok;
}
static gboolean audio_mark(GstSample *s,guint64 t,Mark *m){
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);GstMapInfo map;
  if(!caps||gst_caps_get_size(caps)!=1)return FALSE;
  const GstStructure *st=gst_caps_get_structure(caps,0);gint rate=0,ch=0;
  if(!gst_structure_has_name(st,"audio/x-raw")||!gst_structure_get_int(st,"rate",&rate)||rate!=48000||
     !gst_structure_get_int(st,"channels",&ch)||ch!=1||
     g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")||
     !gst_buffer_map(b,&map,GST_MAP_READ))return FALSE;
  gboolean ok=map.size>0&&map.size%2==0;
  if(ok){m->count++;
    for(gsize i=0;i<map.size/2&&!m->found;i++){
      gint16 v=(gint16)GST_READ_UINT16_LE(map.data+2*i);
      if(v>5000||v< -5000){m->found=TRUE;m->pts=t+gst_util_uint64_scale(i,GST_SECOND,48000);m->id=G_MAXUINT;}
    }
  }
  gst_buffer_unmap(b,&map);return ok;
}
static gboolean run(const gchar *path,Mark m[3],Timing timing[2]){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("filesrc name=src ! qtdemux name=d "
    "d.video_0 ! queue ! h264parse ! avdec_h264 ! video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! appsink name=v sync=false max-buffers=8 "
    "d.audio_0 ! queue ! aacparse ! avdec_aac ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1,layout=interleaved ! appsink name=a sync=false max-buffers=8",&err);
  GstElement *src=NULL,*sink[2]={0};GstBus *bus=NULL;GstMessage *msg=NULL;
  gboolean ok=FALSE;guint64 last[2]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};guint n=0;
  if(!p||err)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"src");sink[0]=gst_bin_get_by_name(GST_BIN(p),"v");sink[1]=gst_bin_get_by_name(GST_BIN(p),"a");
  bus=gst_element_get_bus(p);if(!src||!sink[0]||!sink[1]||!bus)goto done;
  g_object_set(src,"location",path,NULL);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 end=g_get_monotonic_time()+20*G_TIME_SPAN_SECOND;
  gboolean bus_eos=FALSE;
  while(g_get_monotonic_time()<end&&n<2000){
    /* An ERROR-only poll discards EOS if it arrived between sink checks.
     * Keep bus completion separate from draining both decoded queues. */
    msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg){
      if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR)goto done;
      bus_eos=TRUE;
      gst_message_unref(msg);msg=NULL;
    }
    for(guint k=0;k<2;k++){
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),10*GST_MSECOND);
      if(!s)continue;
      GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
      guint64 t=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
      gboolean good=GST_CLOCK_TIME_IS_VALID(t)&&t<=20*GST_SECOND&&
        (!GST_CLOCK_TIME_IS_VALID(last[k])||t>=last[k])&&
        (k==0?video_mark(s,t,m):audio_mark(s,t,&m[2]));
      if(good&&report_all_ids)good=timing_add(&timing[k],b,t,k);
      gst_sample_unref(s);if(!good)goto done;last[k]=t;n++;
    }
    if(gst_app_sink_is_eos(GST_APP_SINK(sink[0]))&&gst_app_sink_is_eos(GST_APP_SINK(sink[1]))){
      if(!bus_eos){
        msg=gst_bus_timed_pop_filtered(bus,GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
        if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
        gst_message_unref(msg);
      }
      msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);
      ok=!msg&&
        (ids_only?(m[0].count&&m[1].count&&m[2].count):(m[0].found&&m[1].found&&m[2].found));break;
    }
  }
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(src)gst_object_unref(src);
  for(guint k=0;k<2;k++)if(sink[k])gst_object_unref(sink[k]);
  if(p)gst_object_unref(p);if(err)g_error_free(err);return ok;
}
int main(int argc,char **argv){
  if((argc!=2&&(argc!=3||(g_strcmp0(argv[2],"ids")&&g_strcmp0(argv[2],"ids-only"))))||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  report_all_ids=argc==3;ids_only=report_all_ids&&!g_strcmp0(argv[2],"ids-only");
  gst_init(NULL,NULL);Mark m[3]={{0}};Timing timing[2]={{0}};gboolean ok=run(argv[1],m,timing);
  for(guint k=0;k<3;k++)printf("C545D_NATIVE_DECODE_MARK,track=%u,found=%u,ordinal=%u,pts_ns=%llu,buffers=%u\n",
    k,m[k].found?1u:0u,m[k].id,(unsigned long long)m[k].pts,m[k].count);
  if(report_all_ids&&ok)for(guint k=0;k<2;k++){
    Timing *a=&timing[k];
    printf("C545D_NATIVE_DECODE_TIMING,track=%u,buffers=%u,units=%llu,first_ns=%llu,last_ns=%llu,end_ns=%llu,gap_ns=%llu,overlap_ns=%llu,invalid_duration=%u\n",
      k?2u:0u,a->buffers,(unsigned long long)a->units,(unsigned long long)a->first,
      (unsigned long long)a->last,(unsigned long long)a->end,(unsigned long long)a->gap,
      (unsigned long long)a->overlap,a->invalid_duration);
  }
  gst_deinit();return ok?0:3;
}
