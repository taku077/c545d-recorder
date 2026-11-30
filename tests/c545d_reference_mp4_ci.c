/* Hosted synthetic full-resolution MP4 comparison. No RTSP or live startup here.
 * Source truth is independently defined by content markers at 1/3/5s. */
#include <string.h>
#include "c545d_reference_startup_ci.h"
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <stdio.h>
#include <glib/gstdio.h>
#define BASE (G_GUINT64_CONSTANT(3900000000)*GST_SECOND)
#define CHECK(x) do{if(!(x)){printf("C545D_REF_MP4_FAIL,arm=%u,line=%d\n",arm,__LINE__);goto done;}}while(0)
#define VCOUNT 90u
#define ACOUNT 150u
typedef struct {guint64 onset[3][3];guint frames;guint64 samples;guint inferred;} Result;
static guint64 ts(guint k,guint i){return k==2?(guint64)i*40*GST_MSECOND:gst_util_uint64_scale(i,GST_SECOND,15);}
static guint64 bias(guint k){return k==1?200*GST_MSECOND:k==2?120*GST_MSECOND:0;}
static gboolean marker(guint k,guint i){
  for(guint j=0;j<3;j++){
    guint start=k==2?(25+50*j):(15+30*j);
    if(i>=start&&i<start+(k==2?5:3))return TRUE;
  }
  return FALSE;
}
static GstBuffer *make(guint k,guint i,GstCaps *ntp){
  GstBuffer *b=gst_buffer_new_allocate(NULL,k==2?640:1280*720*3/2,NULL);
  if(!b)return NULL;
  GstMapInfo m;if(!gst_buffer_map(b,&m,GST_MAP_WRITE)){gst_buffer_unref(b);return NULL;}
  if(k==2){
    for(guint j=0;j<320;j++)GST_WRITE_UINT16_LE(m.data+2*j,marker(k,i)?12000:0);
  }else{
    /* Deterministic moving texture outside the central marker area.
     * Same source pixels in both arms; avoid degenerate flat-field MP4s. */
    memset(m.data,marker(k,i)?235:16,1280*720);
    memset(m.data+1280*720,128,m.size-1280*720);
    for(guint y=0;y<192;y++)for(guint x=0;x<1280;x++){
      guint xx=(x+13*i+31*k)/8, yy=(y+7*i)/8;
      guint z=(xx*73u)^(yy*151u)^((xx+yy)*37u);
      m.data[y*1280+x]=(guint8)(32+z%192);
    }
  }
  gst_buffer_unmap(b,&m);
  GST_BUFFER_PTS(b)=ts(k,i)+bias(k);GST_BUFFER_DURATION(b)=ts(k,i+1)-ts(k,i);
  if(i==0)GST_BUFFER_FLAG_SET(b,GST_BUFFER_FLAG_DISCONT);
  if(i>=k+1&&!gst_buffer_add_reference_timestamp_meta(b,ntp,BASE+ts(k,i),GST_BUFFER_DURATION(b))){gst_buffer_unref(b);return NULL;}
  return b;
}
static gboolean read_video(GstAppSink *sink,Result *r){
  gboolean prev[2]={FALSE,FALSE};guint hits[2]={0,0};guint64 last=GST_CLOCK_TIME_NONE;
  while(r->frames<100){
    GstSample *s=gst_app_sink_try_pull_sample(sink,3*GST_SECOND);
    if(!s)return gst_app_sink_is_eos(sink)&&hits[0]==3&&hits[1]==3;
    GstBuffer *b=gst_sample_get_buffer(s);GstVideoInfo vi;GstVideoFrame vf={0};
    gboolean ok=b&&GST_BUFFER_PTS_IS_VALID(b)&&(!r->frames||gst_segment_to_running_time(gst_sample_get_segment(s),GST_FORMAT_TIME,GST_BUFFER_PTS(b))>last)&&
      gst_video_info_from_caps(&vi,gst_sample_get_caps(s))&&GST_VIDEO_INFO_WIDTH(&vi)==2560&&GST_VIDEO_INFO_HEIGHT(&vi)==720&&GST_VIDEO_INFO_FPS_N(&vi)==15&&GST_VIDEO_INFO_FPS_D(&vi)==1&&
      GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&gst_video_frame_map(&vf,&vi,b,GST_MAP_READ);
    if(ok){
      const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
      last=gst_segment_to_running_time(gst_sample_get_segment(s),GST_FORMAT_TIME,GST_BUFFER_PTS(b));
      if(!GST_CLOCK_TIME_IS_VALID(last))ok=FALSE;
      for(guint k=0;k<2;k++){
        gboolean on=y[360*stride+640+k*1280]>180;
        if(on&&!prev[k]){if(hits[k]>=3)ok=FALSE;else r->onset[k][hits[k]++]=last;}
        prev[k]=on;
      }
      gst_video_frame_unmap(&vf);
    }
    gst_sample_unref(s);if(!ok)return FALSE;r->frames++;
  }
  return FALSE;
}
static gboolean read_audio(GstAppSink *sink,Result *r){
  gboolean on=FALSE;guint hits=0,rows=0;guint64 first=GST_CLOCK_TIME_NONE;
  while(rows++<400){
    GstSample *s=gst_app_sink_try_pull_sample(sink,3*GST_SECOND);
    if(!s)return gst_app_sink_is_eos(sink)&&hits==3;
    GstBuffer *b=gst_sample_get_buffer(s);GstMapInfo m;
    if(!b||!GST_BUFFER_PTS_IS_VALID(b)||!gst_buffer_map(b,&m,GST_MAP_READ)){gst_sample_unref(s);return FALSE;}
    guint64 pts=gst_segment_to_running_time(gst_sample_get_segment(s),GST_FORMAT_TIME,GST_BUFFER_PTS(b));if(!GST_CLOCK_TIME_IS_VALID(first))first=pts;
    const GstStructure *st=gst_caps_get_structure(gst_sample_get_caps(s),0);gint rate=0,channels=0;
    gboolean ok=GST_CLOCK_TIME_IS_VALID(pts)&&m.size%2==0&&m.size>0&&
      gst_structure_get_int(st,"rate",&rate)&&rate==48000&&gst_structure_get_int(st,"channels",&channels)&&channels==1&&
      rt_distance(pts,first+gst_util_uint64_scale_int_round(r->samples,GST_SECOND,48000))<=GST_SECOND/48000+1;
    for(guint j=0;ok&&j<m.size/2;j++){
      gboolean v=(gint16)GST_READ_UINT16_LE(m.data+2*j)>6000;
      if(v&&!on){if(hits>=3)ok=FALSE;else r->onset[2][hits++]=pts+gst_util_uint64_scale(j,GST_SECOND,48000);}
      on=v;
    }
    r->samples+=m.size/2;gst_buffer_unmap(b,&m);gst_sample_unref(s);if(!ok)return FALSE;
  }
  return FALSE;
}
static gboolean run(guint arm,Result *r,const gchar *path){
  gboolean ok=FALSE;GError *err=NULL;GstElement *p=NULL,*src[3]={NULL},*vs=NULL,*as=NULL,*file=NULL;GstBus *bus=NULL;GstMessage *msg=NULL;
  GstBuffer *b=NULL,*mapped=NULL;GstCaps *ntp=NULL;StartGate gate={0};StartBatch batch={0};RtClock clock={0};
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
  p=gst_parse_launch(
    "mp4mux name=mux ! filesink name=out sync=false "
    "compositor name=m sink_0::xpos=0 sink_1::xpos=1280 ! video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! x264enc pass=qual quantizer=24 bitrate=15000 speed-preset=medium key-int-max=30 bframes=3 rc-lookahead=10 ! video/x-h264,profile=high ! h264parse ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=2000000000 ! mux.video_0 "
    "appsrc name=v0 format=time max-bytes=130000000 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! videorate ! m.sink_0 "
    "appsrc name=v1 format=time max-bytes=130000000 caps=\"video/x-raw,format=I420,width=1280,height=720,framerate=15/1\" ! videorate ! m.sink_1 "
    "appsrc name=a format=time max-bytes=1048576 caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! audioresample ! audio/x-raw,rate=48000,channels=1 ! audioconvert ! avenc_aac bitrate=192000 aac-coder=twoloop ! aacparse ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=8000000000 ! mux.audio_0",&err);
  CHECK(p&&!err);
  src[0]=gst_bin_get_by_name(GST_BIN(p),"v0");src[1]=gst_bin_get_by_name(GST_BIN(p),"v1");src[2]=gst_bin_get_by_name(GST_BIN(p),"a");
  file=gst_bin_get_by_name(GST_BIN(p),"out");
  CHECK(src[0]&&src[1]&&src[2]&&file);
  g_object_set(file,"location",path,NULL);
  ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  CHECK(ntp&&gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  if(arm){
    start_init(&gate,1,0);
    for(guint k=0;k<3;k++)for(guint i=0;i<6;i++){
      b=make(k,i,ntp);CHECK(b&&start_add(&gate,k,1,ts(k,i),&seg,b)==RT_OK);gst_clear_buffer(&b);
    }
    CHECK(start_activate(&gate,500*GST_MSECOND,TRUE,TRUE,&clock,&batch)==RT_OK);
    r->inferred=batch.inferred;CHECK(r->inferred==6);
    for(guint k=0;k<3;k++)for(guint i=0;i<6;i++){
      CHECK(batch.buf[k][i]&&GST_BUFFER_PTS(batch.buf[k][i])==ts(k,i));
      b=batch.buf[k][i];batch.buf[k][i]=NULL;
      GstFlowReturn flow=gst_app_src_push_buffer(GST_APP_SRC(src[k]),b);b=NULL;CHECK(flow==GST_FLOW_OK);
    }
    start_batch_clear(&batch);
  }
  for(guint i=arm?6:0;i<ACOUNT;i++)for(guint k=0;k<3;k++){
    if(k<2&&i>=VCOUNT)continue;
    b=make(k,i,ntp);CHECK(b);
    if(arm){CHECK(rt_buffer(&clock,k,1,&seg,b,&mapped)==RT_OK);gst_clear_buffer(&b);b=mapped;mapped=NULL;}
    GstFlowReturn flow=gst_app_src_push_buffer(GST_APP_SRC(src[k]),b);b=NULL;CHECK(flow==GST_FLOW_OK);
  }
  for(guint k=0;k<3;k++)CHECK(gst_app_src_end_of_stream(GST_APP_SRC(src[k]))==GST_FLOW_OK);
  bus=gst_element_get_bus(p);CHECK(bus);
  msg=gst_bus_timed_pop_filtered(bus,90*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  CHECK(msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS);
  gst_message_unref(msg);msg=NULL;gst_object_unref(bus);bus=NULL;
  gst_element_set_state(p,GST_STATE_NULL);
  for(guint k=0;k<3;k++){gst_object_unref(src[k]);src[k]=NULL;}
  gst_object_unref(file);file=NULL;gst_object_unref(p);p=NULL;
  GStatBuf info;
  gboolean stat_ok=g_stat(path,&info)==0;
  printf("C545D_REF_MP4_FILE,arm=%u,stat_ok=%d,bytes=%llu\n",arm,stat_ok,(unsigned long long)(stat_ok?info.st_size:0));
  CHECK(stat_ok&&info.st_size>30000);
  p=gst_parse_launch(
    "filesrc name=input ! qtdemux name=d "
    "d.video_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=8000000000 ! h264parse ! video/x-h264,profile=high ! avdec_h264 ! videoconvert ! video/x-raw,format=I420 ! appsink name=vs sync=false async=false max-buffers=100 "
    "d.audio_0 ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=8000000000 ! aacparse ! avdec_aac ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! appsink name=as sync=false async=false max-buffers=400",&err);
  CHECK(p&&!err);
  file=gst_bin_get_by_name(GST_BIN(p),"input");vs=gst_bin_get_by_name(GST_BIN(p),"vs");as=gst_bin_get_by_name(GST_BIN(p),"as");
  CHECK(file&&vs&&as);g_object_set(file,"location",path,NULL);
  CHECK(gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  CHECK(read_video(GST_APP_SINK(vs),r)&&read_audio(GST_APP_SINK(as),r));
  CHECK(r->frames>=89&&r->frames<=94&&r->samples>=287995-2048&&r->samples<=287995+2048);
  bus=gst_element_get_bus(p);CHECK(bus);
  msg=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);CHECK(msg&&GST_MESSAGE_TYPE(msg)==GST_MESSAGE_EOS);
  for(guint j=0;j<3;j++)for(guint k=0;k<3;k++){
    guint64 truth=(1+2*j)*GST_SECOND;
    guint64 target=truth+(arm?0:bias(k));
    guint64 error=rt_distance(r->onset[k][j],target);
    printf("C545D_REF_MP4_MARKER,arm=%u,track=%u,index=%u,observed_ns=%llu,truth_ns=%llu,error_ns=%llu\n",arm,k,j,(unsigned long long)r->onset[k][j],(unsigned long long)truth,(unsigned long long)error);
    CHECK(error<=(guint64)(k==2?45*GST_MSECOND:GST_SECOND/15+1));
  }
  if(arm)CHECK(r->frames>=89&&r->frames<=91);
  printf("C545D_REF_MP4_RESULT,arm=%u,frames=%u,samples=%llu,inferred=%u,complete=1\n",arm,r->frames,(unsigned long long)r->samples,r->inferred);
  ok=TRUE;
done:
  gst_clear_buffer(&b);gst_clear_buffer(&mapped);start_batch_clear(&batch);start_clear(&gate);
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  for(guint k=0;k<3;k++)if(src[k])gst_object_unref(src[k]);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(file)gst_object_unref(file);
  if(vs)gst_object_unref(vs);if(as)gst_object_unref(as);if(p)gst_object_unref(p);
  if(ntp)gst_caps_unref(ntp);if(err)g_error_free(err);return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);Result r[2]={0};
  GError *err=NULL;gchar *dir=g_dir_make_tmp("c545d-reference-mp4-XXXXXX",&err);
  if(!dir){if(err)g_error_free(err);return 3;}
  gchar *p0=g_build_filename(dir,"baseline.mp4",NULL),*p1=g_build_filename(dir,"corrected.mp4",NULL);
  gboolean baseline_ok=run(0,&r[0],p0),corrected_ok=run(1,&r[1],p1);
  if(g_file_test(p0,G_FILE_TEST_EXISTS)&&g_remove(p0)!=0)baseline_ok=FALSE;
  if(g_file_test(p1,G_FILE_TEST_EXISTS)&&g_remove(p1)!=0)corrected_ok=FALSE;
  if(g_rmdir(dir)!=0)baseline_ok=FALSE;
  g_free(p0);g_free(p1);g_free(dir);
  if(!baseline_ok||!corrected_ok)return 3;
  guint64 peak[2]={0,0};
  for(guint a=0;a<2;a++)for(guint j=0;j<3;j++)for(guint k=1;k<3;k++)peak[a]=MAX(peak[a],rt_distance(r[a].onset[0][j],r[a].onset[k][j]));
  printf("C545D_REF_MP4_COMPARE,baseline_peak_ns=%llu,corrected_peak_ns=%llu\n",(unsigned long long)peak[0],(unsigned long long)peak[1]);
  if(peak[0]<150*GST_MSECOND||peak[1]>GST_SECOND/15+1||peak[1]>=peak[0])return 3;
  puts("C545D_REF_MP4_PASS,arms=2,production_qualification_implied=0");return 0;
}
