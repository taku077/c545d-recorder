/* CI-only constant-size cadence admission. It checks the existing
 * full_epoch_plan suffix reference predicate, NOT SR repair, raw PTS
 * correction, physical clock domain or downstream publication.
 * One previous reference/duration per track; caller serializes.
 * Rejection is transactional. No inference after the admitted prefix. */
#ifndef C545D_INCREMENTAL_CADENCE_CI_H
#define C545D_INCREMENTAL_CADENCE_CI_H
#include "c545d_reference_retime_model_ci.h"
typedef struct {guint64 last_ref,last_duration,rows;gboolean ready;} CadenceCursor;
static gboolean cadence_seed(CadenceCursor *c,guint64 rows,guint64 ref,guint64 duration){
  if(c->ready||!rows||!ref||!GST_CLOCK_TIME_IS_VALID(ref)||!duration||!GST_CLOCK_TIME_IS_VALID(duration))return FALSE;
  CadenceCursor next={ref,duration,rows,TRUE};*c=next;return TRUE;
}
static gboolean cadence_next(CadenceCursor *c,guint64 ordinal,guint refs,guint64 lo,guint64 hi,guint64 duration){
  if(!c->ready||ordinal!=c->rows||c->rows==G_MAXUINT64||refs!=1||!lo||
     !GST_CLOCK_TIME_IS_VALID(lo)||lo!=hi||!duration||!GST_CLOCK_TIME_IS_VALID(duration)||
     lo<=c->last_ref||rt_distance(lo-c->last_ref,c->last_duration)>500000u)return FALSE;
  CadenceCursor next={lo,duration,c->rows+1,TRUE};*c=next;return TRUE;
}
static gboolean cadence_equal(const CadenceCursor *a,const CadenceCursor *b){
  return a->last_ref==b->last_ref&&a->last_duration==b->last_duration&&a->rows==b->rows&&a->ready==b->ready;
}
static gboolean cadence_selftest(void){
  CadenceCursor c={0},before={0};
  const guint64 d=40000000u,r=10000000000u;
  if(cadence_next(&c,0,1,r,r,d)||!cadence_seed(&c,1,r,d)||cadence_seed(&c,1,r,d))return FALSE;
  before=c;
  if(cadence_next(&c,1,0,r+d,r+d,d)||!cadence_equal(&c,&before)||
     cadence_next(&c,1,2,r+d,r+d,d)||!cadence_equal(&c,&before)||
     cadence_next(&c,1,1,r+d,r+d+1,d)||!cadence_equal(&c,&before)||
     cadence_next(&c,1,1,r,r,d)||!cadence_equal(&c,&before)||
     cadence_next(&c,1,1,r+d+500001u,r+d+500001u,d)||!cadence_equal(&c,&before)||
     cadence_next(&c,2,1,r+d,r+d,d)||!cadence_equal(&c,&before)||
     cadence_next(&c,1,1,r+d,r+d,0)||!cadence_equal(&c,&before)||
     cadence_next(&c,1,1,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,d)||!cadence_equal(&c,&before))return FALSE;
  if(!cadence_next(&c,1,1,r+d+500000u,r+d+500000u,d))return FALSE;
  /* 24h logical audio cadence, no wall-time recording or GstBuffers.
   * Constant state, >32-bit running timestamp, no finite row arrays. */
  for(guint64 i=2;i<2160000u;i++){
    guint64 t=c.last_ref+c.last_duration;
    if(!cadence_next(&c,i,1,t,t,d))return FALSE;
  }
  if(c.rows!=2160000u)return FALSE;
  g_print("C545D_INCREMENTAL_CADENCE_SELFTEST_PASS,logical_audio_rows=2160000,negative_cases=8,constant_state=1,physical_sync_proof=0,publication=0\n");
  return TRUE;
}
#endif
