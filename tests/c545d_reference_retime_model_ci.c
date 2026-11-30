/* CI-only deterministic native tests; no camera or production pipeline. */
#include "c545d_reference_retime_model_ci.h"
#include <stdio.h>
#include <string.h>
#define BASE (G_GUINT64_CONSTANT(3900000000)*GST_SECOND)
#define RUN (3*GST_SECOND)
#define CHECK(x) do{if(!(x)){printf("C545D_RETIME_FAIL,line=%d\n",__LINE__);return FALSE;}}while(0)
static void segments(GstSegment s[3]){
  for(guint i=0;i<3;i++){
    gst_segment_init(&s[i],GST_FORMAT_TIME);
    s[i].start=(i+1)*GST_SECOND;
    s[i].base=i*100*GST_MSECOND;
    s[i].offset=i*10*GST_MSECOND;
  }
}
static gboolean run(void){
  GstSegment s[3];segments(s);
  RtClock c={0};
  guint64 ref[3]={BASE,BASE+20*GST_MSECOND,BASE-10*GST_MSECOND};
  guint64 r[3]={RUN,RUN+120*GST_MSECOND,RUN+50*GST_MSECOND};
  CHECK(rt_begin(&c,1,ref,r,FALSE)==RT_DOMAIN&&!c.ready);
  guint64 absent[3]={BASE,GST_CLOCK_TIME_NONE,BASE};
  CHECK(rt_begin(&c,1,absent,r,TRUE)==RT_WAIT&&!c.ready);
  CHECK(rt_begin(&c,1,ref,r,TRUE)==RT_OK);
  guint64 max_error=0;
  /* 24h of deterministic opposing drift, 1s steps. The actual frame/sample
   * cadence and buffer content are tested separately below. */
  for(guint i=0;i<=86400;i++)for(guint k=0;k<3;k++){
    guint64 dt=(guint64)i*GST_SECOND;
    guint64 t=ref[k]+dt,old=r[k]+dt+(k==1?(guint64)i*10000:0);
    if(k==2)old-=(guint64)i*5000;
    guint64 input=gst_segment_position_from_running_time(&s[k],GST_FORMAT_TIME,old),output=GST_CLOCK_TIME_NONE,target;
    CHECK(rt_map(&c,k,1,&s[k],input,t,FALSE,&output)==RT_OK);
    CHECK(rt_translate(RUN,BASE,t,&target));
    guint64 corrected=gst_segment_to_running_time(&s[k],GST_FORMAT_TIME,output);
    max_error=MAX(max_error,rt_distance(corrected,target));
  }
  CHECK(max_error==0);
  printf("C545D_RETIME_DRIFT,tracks=3,simulated_seconds=86400,observations=259203,peak_error_ns=%llu\n",(unsigned long long)max_error);
  RtClock before=c;guint64 out=123,old=gst_segment_position_from_running_time(&s[0],GST_FORMAT_TIME,c.last_run[0]+GST_SECOND);
  CHECK(rt_map(&c,0,1,&s[0],old,GST_CLOCK_TIME_NONE,FALSE,&out)==RT_WAIT);
  CHECK(rt_map(&c,0,2,&s[0],old,c.last_ref[0]+GST_SECOND,FALSE,&out)==RT_DISCONT);
  CHECK(rt_map(&c,0,1,&s[0],old,c.last_ref[0]+GST_SECOND,TRUE,&out)==RT_DISCONT);
  CHECK(rt_map(&c,0,1,&s[0],old,c.last_ref[0],FALSE,&out)==RT_ORDER);
  guint64 gap_pts=gst_segment_position_from_running_time(&s[0],GST_FORMAT_TIME,c.last_run[0]+3*GST_SECOND);
  CHECK(rt_map(&c,0,1,&s[0],gap_pts,c.last_ref[0]+3*GST_SECOND,FALSE,&out)==RT_GAP);
  CHECK(rt_map(&c,0,1,&s[0],old,c.last_ref[0]+20*GST_SECOND,FALSE,&out)==RT_RANGE);
  GstSegment bad=s[0];bad.rate=2.0;
  CHECK(rt_map(&c,0,1,&bad,old,c.last_ref[0]+GST_SECOND,FALSE,&out)==RT_SEGMENT);
  CHECK(!memcmp(&c,&before,sizeof(c))&&out==123);
  CHECK(rt_begin(&c,1,ref,r,TRUE)==RT_DISCONT);
  CHECK(rt_begin(&c,2,ref,r,TRUE)==RT_OK&&c.seen==0);
  /* Actual GstBuffer copy test at 15fps/40ms cadence, with distinct segments. */
  GstCaps *ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  for(guint k=0;k<3;k++)for(guint i=0;i<30;i++){
    guint64 dt=k==2?(guint64)i*40*GST_MSECOND:gst_util_uint64_scale(i,GST_SECOND,15);
    guint64 duration=k==2?40*GST_MSECOND:gst_util_uint64_scale(i+1,GST_SECOND,15)-dt;
    guint64 input=gst_segment_position_from_running_time(&s[k],GST_FORMAT_TIME,r[k]+dt);
    GstBuffer *b=gst_buffer_new_allocate(NULL,64,NULL),*result=NULL;
    CHECK(b&&gst_buffer_memset(b,0,0x5a,64)==64);
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=input;GST_BUFFER_DURATION(b)=duration;
    CHECK(gst_buffer_add_reference_timestamp_meta(b,ntp,ref[k]+dt,duration));
    CHECK(rt_buffer(&c,k,2,&s[k],b,&result)==RT_OK&&result&&result!=b);
    guint64 target;CHECK(rt_translate(RUN,BASE,ref[k]+dt,&target));
    CHECK(gst_segment_to_running_time(&s[k],GST_FORMAT_TIME,GST_BUFFER_PTS(result))==target);
    CHECK(GST_BUFFER_PTS(b)==input&&GST_BUFFER_DTS(b)==input&&GST_BUFFER_DURATION(result)==duration);
    CHECK(gst_buffer_get_size(result)==64&&gst_buffer_peek_memory(result,0)==gst_buffer_peek_memory(b,0));
    GstReferenceTimestampMeta *m=gst_buffer_get_reference_timestamp_meta(result,ntp);
    CHECK(m&&m->timestamp==ref[k]+dt);
    gst_buffer_unref(result);gst_buffer_unref(b);
  }
  gst_caps_unref(ntp);
  puts("C545D_RETIME_BUFFER_PASS,tracks=3,buffers=90,shared_payload=1");
  puts("C545D_RETIME_MODEL_PASS,production_qualification_implied=0");
  return TRUE;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);return run()?0:3;
}
