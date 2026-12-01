/* Hosted CI only: independently decode the finite 90s candidate MP4.
 * Numeric full-frame barcode and audio continuity census; no media retained.
 * Source-time joins and strict synchronization gates are separate. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <stdio.h>
/* Independent output census, not a source-clock truth gate.
 * Barcode wraps every 512 source frames. Duplicates/skips are reported,
 * not automatically classified as loss: videorate and start/end grids matter. */
typedef struct {guint count,valid,invalid,duplicates,skips,reverse,wraps,last,bright,edges;guint64 pts,edge[4];gboolean found,high;GChecksum *pcm;} Mark;
static gboolean video_mark(GstSample *s,guint64 t,Mark m[3]){
  GstVideoInfo vi;GstVideoFrame vf={0};
  if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))||
     GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||GST_VIDEO_INFO_WIDTH(&vi)!=2560||
     GST_VIDEO_INFO_HEIGHT(&vi)!=720||GST_VIDEO_INFO_FPS_N(&vi)!=15||GST_VIDEO_INFO_FPS_D(&vi)!=1||
     !gst_video_frame_map(&vf,&vi,gst_sample_get_buffer(s),GST_MAP_READ))return FALSE;
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  gboolean ok=stride>=2560;
  guint ids[2]={0};gboolean good[2]={FALSE,FALSE};
  for(guint k=0;k<2&&ok;k++){
    Mark *a=&m[k];a->count++;
    guint center=0;
    for(guint j=340;j<360;j++)for(guint i=620;i<640;i++)center+=y[j*stride+k*1280+i];
    gboolean bright=center>=400*180;
    if(bright){a->bright++;if(!a->high){if(a->edges<4)a->edge[a->edges]=t;a->edges++;}}
    a->high=bright;
    guint id=0;gboolean valid=TRUE;
    for(guint bit=0;bit<12;bit++){
      guint x=k*1280+(bit+2)*1280/16,yy=3*720/32,sum=0;
      for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
      guint v=sum>=25*180?1:sum<=25*70?0:2;
      if(v==2||(bit==0&&v!=1)||(bit==11&&v!=0)){valid=FALSE;break;}
      if(bit>0&&bit<11&&v==1)id|=1u<<(bit-1);
    }
    if(!valid||id<k*512||id>=k*512+512){a->invalid++;continue;}
    id-=k*512;ids[k]=id;good[k]=TRUE;
    if(a->found){
      guint d=(id+512-a->last)%512;
      if(!d)a->duplicates++;
      else if(d>=256)a->reverse++;
      else {if(id<a->last)a->wraps++;if(d>1)a->skips+=d-1;}
    }
    a->last=id;a->found=TRUE;a->valid++;a->pts=t;
  }
  if(ok)printf("C545D_FULL_VIDEO,pts_ns=%llu,left_valid=%u,left=%u,right_valid=%u,right=%u,left_bright=%u,right_bright=%u\n",
    (unsigned long long)t,good[0],ids[0],good[1],ids[1],m[0].high,m[1].high);
  gst_video_frame_unmap(&vf);return ok;
}
static gboolean audio_mark(GstSample *s,guint64 t,Mark *m){
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);GstMapInfo map;
  if(!caps||gst_caps_get_size(caps)!=1)return FALSE;
  const GstStructure *st=gst_caps_get_structure(caps,0);gint rate=0,ch=0;
  if(!gst_structure_has_name(st,"audio/x-raw")||!gst_structure_get_int(st,"rate",&rate)||rate!=48000||
     !gst_structure_get_int(st,"channels",&ch)||ch!=1||g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")||
     !gst_buffer_map(b,&map,GST_MAP_READ))return FALSE;
  gboolean ok=map.size>0&&map.size%2==0;
  if(ok){
    guint64 samples=map.size/2,duration=gst_util_uint64_scale(samples,GST_SECOND,48000);
    if(t>=GST_CLOCK_TIME_NONE-duration||samples>G_MAXUINT-m->valid)ok=FALSE;
    else{
      if(m->found){
        guint64 diff=t>=m->pts?t-m->pts:m->pts-t;
        if(diff>GST_MSECOND)m->skips++;
        if(t<m->pts&&diff>GST_MSECOND)m->reverse++;
      }
      if(m->pcm)g_checksum_update(m->pcm,map.data,map.size);
      m->count++;m->valid+=(guint)samples;m->pts=t+duration;m->found=TRUE;
      /* Detect tone envelopes, allowing short zero crossings and AAC ringing.
       * First above-threshold sample after at least 100 ms quiet. */
      for(gsize i=0;i<samples;i++){
        gint16 v=(gint16)GST_READ_UINT16_LE(map.data+2*i);
        if(v>5000||v< -5000){
          if(!m->high||m->last>=4800){
            guint64 edge=t+gst_util_uint64_scale(i,GST_SECOND,48000);
            if(m->edges<4)m->edge[m->edges]=edge;m->edges++;
          }
          m->high=TRUE;m->last=0;
        }else if(m->last<4800)m->last++;
      }
    }
  }
  gst_buffer_unmap(b,&map);return ok;
}
static gboolean run(const gchar *path,Mark m[3],gboolean split){
  GError *err=NULL;
  gchar *desc=g_strconcat(split?"splitmuxsrc name=src ":"filesrc name=src ! qtdemux name=d ",
    split?"src.video_0 ":"d.video_0 ",
    "! queue ! h264parse ! avdec_h264 ! video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! appsink name=v sync=false max-buffers=8 ",
    split?"src.audio_0 ":"d.audio_0 ",
    "! queue ! aacparse ! avdec_aac ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1,layout=interleaved ! appsink name=a sync=false max-buffers=8",NULL);
  GstElement *p=gst_parse_launch(desc,&err);g_free(desc);
  /* Both branches are explicit; splitmuxsrc reconstructs continuous elementary streams. */
  GstElement *src=NULL,*sink[2]={0};GstBus *bus=NULL;GstMessage *msg=NULL;
  gboolean ok=FALSE;guint64 last[2]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};guint n=0;
  if(!p||err)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"src");sink[0]=gst_bin_get_by_name(GST_BIN(p),"v");sink[1]=gst_bin_get_by_name(GST_BIN(p),"a");
  bus=gst_element_get_bus(p);if(!src||!sink[0]||!sink[1]||!bus)goto done;
  g_object_set(src,"location",path,NULL);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 end=g_get_monotonic_time()+120*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<end&&n<12000){
    msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);if(msg)goto done;
    for(guint k=0;k<2;k++){
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),10*GST_MSECOND);
      if(!s)continue;
      GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
      guint64 t=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
      gboolean good=GST_CLOCK_TIME_IS_VALID(t)&&t<=120*GST_SECOND&&
        (!GST_CLOCK_TIME_IS_VALID(last[k])||t>last[k])&&
        (k==0?video_mark(s,t,m):audio_mark(s,t,&m[2]));
      gst_sample_unref(s);if(!good)goto done;last[k]=t;n++;
    }
    if(gst_app_sink_is_eos(GST_APP_SINK(sink[0]))&&gst_app_sink_is_eos(GST_APP_SINK(sink[1]))){
      msg=gst_bus_timed_pop_filtered(bus,GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
      ok=msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS&&m[0].found&&m[1].found&&m[2].found;break;
    }
  }
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(src)gst_object_unref(src);
  for(guint k=0;k<2;k++)if(sink[k])gst_object_unref(sink[k]);
  if(p)gst_object_unref(p);if(err)g_error_free(err);return ok;
}
int main(int argc,char **argv){
  gboolean split=argc==3&&!g_strcmp0(argv[1],"--split");
  if((argc!=2&&!split)||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);Mark m[3]={{0}};m[2].pcm=g_checksum_new(G_CHECKSUM_SHA256);gboolean ok=run(argv[split?2:1],m,split);
  for(guint k=0;k<3;k++){
    printf("C545D_FULL_CONTENT,track=%u,buffers=%u,valid=%u,invalid=%u,duplicates=%u,skips=%u,reverse=%u,wraps=%u,edges=%u,end_ns=%llu\n",
      k,m[k].count,m[k].valid,m[k].invalid,m[k].duplicates,m[k].skips,m[k].reverse,m[k].wraps,m[k].edges,(unsigned long long)m[k].pts);
    for(guint i=0;i<MIN(m[k].edges,4u);i++)printf("C545D_FULL_MARK,track=%u,index=%u,pts_ns=%llu\n",k,i,(unsigned long long)m[k].edge[i]);
  }
  if(ok)printf("C545D_FULL_PCM,samples=%u,sha256=%s\n",m[2].valid,g_checksum_get_string(m[2].pcm));
  g_checksum_free(m[2].pcm);gst_deinit();return ok?0:3;
}
