#include <string.h>
#include "c545d_reference_normalize_ci.h"
#include <stdio.h>
#define BASE (G_GUINT64_CONSTANT(3900000000)*GST_SECOND)
#define CHECK(x) do{if(!(x)){printf("C545D_START_FAIL,line=%d\n",__LINE__);goto done;}}while(0)
static guint destroyed;
static void dead(gpointer p,GstMiniObject *o){(void)p;(void)o;destroyed++;}
static GstBuffer *make(guint64 run,guint64 duration,guint64 ref,gboolean first){
  GstBuffer *b=gst_buffer_new_allocate(NULL,64,NULL);
  GST_BUFFER_PTS(b)=run;GST_BUFFER_DURATION(b)=duration;
  if(first)GST_BUFFER_FLAG_SET(b,GST_BUFFER_FLAG_DISCONT);
  if(GST_CLOCK_TIME_IS_VALID(ref)){
    GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
    gst_buffer_add_reference_timestamp_meta(b,caps,ref,duration);gst_caps_unref(caps);
  }
  return b;
}
static gboolean run(void){
  gboolean ok=FALSE;StartGate g={0};StartBatch out={0};RtClock clock={0};
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
  GstBuffer *b=NULL;
  start_init(&g,1,0);
  for(guint k=0;k<3;k++)for(guint i=0;i<6;i++){
    guint64 dt=k==2?(guint64)i*40*GST_MSECOND:gst_util_uint64_scale(i,GST_SECOND,15);
    guint64 duration=k==2?40*GST_MSECOND:gst_util_uint64_scale(i+1,GST_SECOND,15)-dt;
    guint64 ref=BASE+k*10*GST_MSECOND+dt;
    b=make(3*GST_SECOND+k*50*GST_MSECOND+dt,duration,i<k+1?GST_CLOCK_TIME_NONE:ref,i==0);
    gst_mini_object_weak_ref(GST_MINI_OBJECT(b),dead,NULL);
    CHECK(start_add(&g,k,1,i*GST_MSECOND,&seg,b)==RT_OK);
    gst_clear_buffer(&b);
    if(k<2)CHECK(start_activate(&g,10*GST_MSECOND,TRUE,TRUE,&clock,&out)==RT_WAIT&&!clock.ready);
  }
  CHECK(start_activate(&g,10*GST_MSECOND,FALSE,TRUE,&clock,&out)==RT_DOMAIN&&!clock.ready);
  CHECK(start_activate(&g,10*GST_MSECOND,TRUE,FALSE,&clock,&out)==RT_DOMAIN&&!clock.ready);
  CHECK(start_activate(&g,10*GST_MSECOND,TRUE,TRUE,&clock,&out)==RT_OK&&g.closed&&clock.ready&&out.inferred==6);
  CHECK(destroyed==18);
  for(guint k=0;k<3;k++){
    CHECK(out.n[k]==6);
    for(guint i=0;i<6;i++){
      guint64 dt=k==2?(guint64)i*40*GST_MSECOND:gst_util_uint64_scale(i,GST_SECOND,15);
      CHECK(GST_BUFFER_PTS(out.buf[k][i])==3*GST_SECOND+k*10*GST_MSECOND+dt);
      guint64 ref;CHECK(start_ref(out.buf[k][i],&ref)==RT_OK);
      CHECK(GST_CLOCK_TIME_IS_VALID(ref)==(i>=k+1));
    }
  }
  start_batch_clear(&out);
  start_init(&g,2,0);
  b=make(3*GST_SECOND,40*GST_MSECOND,BASE,TRUE);
  CHECK(start_add(&g,0,1,0,&seg,b)==RT_DISCONT);
  CHECK(start_add(&g,0,2,START_TIME+1,&seg,b)==RT_GAP);
  CHECK(start_add(&g,0,2,0,&seg,b)==RT_OK);
  CHECK(start_add(&g,0,2,0,&seg,b)==RT_DISCONT);
  gst_clear_buffer(&b);
  b=make(3*GST_SECOND+80*GST_MSECOND,40*GST_MSECOND,BASE+80*GST_MSECOND,FALSE);
  CHECK(start_add(&g,0,2,0,&seg,b)==RT_GAP);
  gst_clear_buffer(&b);
  CHECK(start_activate(&g,START_TIME+1,TRUE,TRUE,&clock,&out)==RT_GAP&&clock.generation==1);
  start_clear(&g);
  /* Verify capacity rejection without allocating large payloads. */
  start_init(&g,2,0);g.bytes=START_BYTES;
  b=make(3*GST_SECOND,40*GST_MSECOND,BASE,TRUE);
  CHECK(start_add(&g,0,2,0,&seg,b)==RT_RANGE&&g.n[0]==0);
  gst_clear_buffer(&b);start_clear(&g);
  /* Transaction rollback after one track has been mapped: missing reference
   * after acquisition in track1 must leave no output and no new clock. */
  start_init(&g,2,0);
  for(guint k=0;k<3;k++)for(guint i=0;i<2;i++){
    b=make(3*GST_SECOND+i*40*GST_MSECOND,40*GST_MSECOND,k==1&&i==1?GST_CLOCK_TIME_NONE:BASE+i*40*GST_MSECOND,i==0);
    CHECK(start_add(&g,k,2,0,&seg,b)==RT_OK);gst_clear_buffer(&b);
  }
  CHECK(start_activate(&g,0,TRUE,TRUE,&clock,&out)==RT_WAIT&&clock.generation==1&&!out.n[0]&&!out.n[1]&&!out.n[2]&&!g.closed);
  start_clear(&g);
  /* The live startup reports RT_RANGE for multiple distinct predicates.
   * Exercise four exact branches and retain the same atomic rollback. */
  for(guint fault=0;fault<4;fault++){
    start_init(&g,3,0);
    RtClock empty_clock={0},before_clock=empty_clock;
    StartRange detail={0};
    guint64 left_run=fault==3?3*GST_SECOND:0;
    b=make(left_run,40*GST_MSECOND,BASE,TRUE);
    CHECK(start_add(&g,0,3,0,&seg,b)==RT_OK);gst_clear_buffer(&b);
    if(fault==0||fault==1){
      b=make(fault==1?3*GST_SECOND:0,40*GST_MSECOND,fault==0?BASE-40*GST_MSECOND:BASE,TRUE);
      CHECK(start_add(&g,1,3,0,&seg,b)==RT_OK);gst_clear_buffer(&b);
    }else{
      b=make(0,40*GST_MSECOND,GST_CLOCK_TIME_NONE,TRUE);
      CHECK(start_add(&g,1,3,0,&seg,b)==RT_OK);gst_clear_buffer(&b);
      b=make(left_run+40*GST_MSECOND,40*GST_MSECOND,BASE+(fault==3?40*GST_MSECOND:0),FALSE);
      CHECK(start_add_checked(&g,1,3,0,&seg,b,TRUE)==RT_OK);gst_clear_buffer(&b);
    }
    b=make(left_run,40*GST_MSECOND,BASE,TRUE);
    CHECK(start_add(&g,2,3,0,&seg,b)==RT_OK);gst_clear_buffer(&b);
    const StartRangeReason expected[]={START_RANGE_BEGIN_TRANSLATE,START_RANGE_BEGIN_CORRECTION,START_RANGE_MAP_TRANSLATE,START_RANGE_MAP_CORRECTION};
    CHECK(start_activate_detailed(&g,0,TRUE,TRUE,&empty_clock,&out,&detail)==RT_RANGE);
    CHECK(detail.reason==expected[fault]&&detail.track==1&&detail.row==0);
    CHECK(detail.correction==((fault==0||fault==2)?GST_CLOCK_TIME_NONE:3*GST_SECOND));
    CHECK(!memcmp(&empty_clock,&before_clock,sizeof(empty_clock))&&!out.n[0]&&!out.n[1]&&!out.n[2]&&!g.closed);
    start_range_log(&detail);
    start_clear(&g);
  }
  puts("C545D_START_RANGE_SELFTEST_PASS,cases=4,rollback=4,limit_unchanged=1,publication=0");
  /* Exercise the new explicit continuity-evidence branch, not just the
   * original startup API. The fixture supplies known consecutive content. */
  guint64 input_pts[3]={3*GST_SECOND,3*GST_SECOND-20*GST_MSECOND,3*GST_SECOND+200*GST_MSECOND};
  start_init(&g,2,0);
  for(guint k=0;k<3;k++)for(guint i=0;i<3;i++){
    guint64 ref=BASE+i*40*GST_MSECOND;
    b=make(input_pts[i],40*GST_MSECOND,i==0?GST_CLOCK_TIME_NONE:ref,i==0);
    if(i>0)CHECK(start_add(&g,k,2,0,&seg,b)==RT_GAP&&g.n[k]==i);
    CHECK(start_add_checked(&g,k,2,0,&seg,b,TRUE)==RT_OK);
    gst_clear_buffer(&b);
  }
  CHECK(start_activate(&g,0,TRUE,TRUE,&clock,&out)==RT_OK&&out.inferred==3&&clock.generation==2);
  for(guint k=0;k<3;k++){
    CHECK(out.n[k]==3);
    for(guint i=0;i<3;i++)
      CHECK(GST_BUFFER_PTS(out.buf[k][i])==input_pts[1]-40*GST_MSECOND+i*40*GST_MSECOND);
  }
  start_batch_clear(&out);
  RtClock saved=clock;
  /* Verified identity cannot override a discontinuity, timeout, segment
   * change, ambiguous reference, or inconsistent reference cadence. */
  start_init(&g,3,0);
  for(guint k=0;k<3;k++)for(guint i=0;i<2;i++){
    guint64 ref=BASE+i*40*GST_MSECOND+(k==1&&i==1?20*GST_MSECOND:0);
    b=make(3*GST_SECOND+i*40*GST_MSECOND,40*GST_MSECOND,ref,i==0);
    CHECK(start_add_checked(&g,k,3,0,&seg,b,TRUE)==RT_OK);
    gst_clear_buffer(&b);
  }
  CHECK(start_activate(&g,0,TRUE,TRUE,&clock,&out)==RT_GAP&&!memcmp(&clock,&saved,sizeof(clock))&&!out.n[0]&&!out.n[1]&&!out.n[2]);
  b=make(3*GST_SECOND+80*GST_MSECOND,40*GST_MSECOND,BASE+80*GST_MSECOND,TRUE);
  CHECK(start_add_checked(&g,0,3,0,&seg,b,TRUE)==RT_DISCONT);
  CHECK(start_add_checked(&g,0,3,START_TIME+1,&seg,b,TRUE)==RT_GAP);
  GST_BUFFER_FLAG_UNSET(b,GST_BUFFER_FLAG_DISCONT);
  GstSegment altered=seg;altered.base=GST_MSECOND;
  CHECK(start_add_checked(&g,0,3,0,&altered,b,TRUE)==RT_SEGMENT);
  GstCaps *extra=gst_caps_new_empty_simple("timestamp/x-ntp");
  CHECK(gst_buffer_add_reference_timestamp_meta(b,extra,BASE+81*GST_MSECOND,40*GST_MSECOND));
  gst_caps_unref(extra);
  CHECK(start_add_checked(&g,0,3,0,&seg,b,TRUE)==RT_DOMAIN&&g.n[0]==2);
  gst_clear_buffer(&b);start_clear(&g);
  puts("C545D_START_IDENTITY_PASS,tracks=3,buffers=9,inferred=3,default_rejections=6,reference_rollback=1,discont=1,timeout=1,segment=1,ambiguous=1,production_qualification_implied=0");
  /* Incoming segment starts at 5s, base 200ms. Corrected running time
   * may be before its start, but is valid in the separate output segment. */
  GstSegment incoming,output_seg;
  gst_segment_init(&incoming,GST_FORMAT_TIME);
  gst_segment_init(&output_seg,GST_FORMAT_TIME);
  incoming.start=5*GST_SECOND;incoming.base=200*GST_MSECOND;
  b=make(5*GST_SECOND+40*GST_MSECOND,40*GST_MSECOND,BASE,FALSE);
  GstBuffer *norm=NULL;
  CHECK(normalize_raw(&incoming,b,&norm)==RT_OK&&norm&&GST_BUFFER_PTS(norm)==240*GST_MSECOND);
  CHECK(GST_BUFFER_PTS(b)==5*GST_SECOND+40*GST_MSECOND&&gst_buffer_peek_memory(b,0)==gst_buffer_peek_memory(norm,0));
  guint64 nref;CHECK(start_ref(norm,&nref)==RT_OK&&nref==BASE);
  RtClock local={0};guint64 rr[3]={BASE,BASE,BASE},runs[3]={100*GST_MSECOND,100*GST_MSECOND,100*GST_MSECOND},mapped_pts=0;
  CHECK(rt_begin(&local,1,rr,runs,TRUE)==RT_OK);
  CHECK(rt_map(&local,0,1,&incoming,GST_BUFFER_PTS(b),BASE,FALSE,&mapped_pts)==RT_SEGMENT);
  CHECK(rt_map(&local,0,1,&output_seg,GST_BUFFER_PTS(norm),BASE,FALSE,&mapped_pts)==RT_OK&&mapped_pts==100*GST_MSECOND);
  gst_buffer_unref(norm);gst_clear_buffer(&b);
  puts("C545D_START_NORMALIZE_PASS,source_segment_reject=1,output_segment_accept=1,shared_payload=1");
  /* Exact duplicates are canonicalized only on a new raw header.
   * A one-ns discrepancy, different domain or duration still fails. */
  GstCaps *ncap=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstCaps *other=gst_caps_new_simple("timestamp/x-ntp","host",G_TYPE_STRING,"fixture.invalid",NULL);
  NtpAudit audit;
  b=make(3*GST_SECOND,40*GST_MSECOND,BASE,FALSE);
  CHECK(gst_buffer_add_reference_timestamp_meta(b,ncap,BASE,40*GST_MSECOND));
  CHECK(gst_buffer_add_reference_timestamp_meta(b,ncap,BASE,40*GST_MSECOND));
  CHECK(audit_ntp(b,&audit)==RT_OK&&audit.count==3&&audit.span==0);
  norm=NULL;
  CHECK(normalize_raw(&seg,b,&norm)==RT_OK&&norm);
  CHECK(audit_ntp(norm,&audit)==RT_OK&&audit.count==1);
  CHECK(audit_ntp(b,&audit)==RT_OK&&audit.count==3);
  CHECK(start_ref(norm,&nref)==RT_OK&&nref==BASE&&gst_buffer_peek_memory(b,0)==gst_buffer_peek_memory(norm,0));
  gst_clear_buffer(&norm);
  CHECK(gst_buffer_add_reference_timestamp_meta(b,ncap,BASE+1,40*GST_MSECOND));
  CHECK(audit_ntp(b,&audit)==RT_DOMAIN&&audit.span==1);
  CHECK(normalize_raw(&seg,b,&norm)==RT_DOMAIN&&!norm);
  gst_clear_buffer(&b);
  b=make(3*GST_SECOND,40*GST_MSECOND,BASE,FALSE);
  CHECK(gst_buffer_add_reference_timestamp_meta(b,other,BASE,40*GST_MSECOND));
  CHECK(audit_ntp(b,&audit)==RT_DOMAIN&&audit.caps_diff==1);
  CHECK(normalize_raw(&seg,b,&norm)==RT_DOMAIN&&!norm);
  gst_clear_buffer(&b);
  b=make(3*GST_SECOND,40*GST_MSECOND,BASE,FALSE);
  CHECK(gst_buffer_add_reference_timestamp_meta(b,ncap,BASE,20*GST_MSECOND));
  CHECK(audit_ntp(b,&audit)==RT_DOMAIN&&audit.duration_diff==1);
  CHECK(normalize_raw(&seg,b,&norm)==RT_DOMAIN&&!norm);
  gst_clear_buffer(&b);gst_caps_unref(ncap);gst_caps_unref(other);
  puts("C545D_START_NTP_PASS,exact_copies=3,canonical=1,source_unchanged=1,conflicting_time=1,conflicting_caps=1,conflicting_duration=1");
  puts("C545D_START_PASS,buffers=18,inferred=6,rollback=1,timeout=1,byte_bound=1,discont=1,generation=1,production_qualification_implied=0");
  ok=TRUE;
done:
  gst_clear_buffer(&b);start_batch_clear(&out);start_clear(&g);return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);return run()?0:3;
}
