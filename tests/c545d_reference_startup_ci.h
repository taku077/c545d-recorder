/* CI prototype: serialized startup transaction. No blocking streaming
 * callbacks, no downstream push, no production timeout/reconnect policy.
 * Only caller-verified continuous decoded tracks may use duration backfill. */
#ifndef C545D_REFERENCE_STARTUP_CI_H
#define C545D_REFERENCE_STARTUP_CI_H
#include "c545d_reference_retime_model_ci.h"
#define START_ROWS 128u
#define START_BYTES (G_GUINT64_CONSTANT(256)*1024*1024)
#define START_TIME (5*GST_SECOND)
#define START_TOL (5*GST_MSECOND)
typedef struct { GstBuffer *buf; GstSegment seg; guint64 ref,run,duration; } StartRow;
typedef struct {
  StartRow rows[RT_TRACKS][START_ROWS];
  guint n[RT_TRACKS];
  guint64 duration[RT_TRACKS],bytes,generation,started;
  gboolean closed;
} StartGate;
typedef struct { GstBuffer *buf[RT_TRACKS][START_ROWS]; guint n[RT_TRACKS],inferred; } StartBatch;
static void start_batch_clear(StartBatch *b){
  for(guint k=0;k<RT_TRACKS;k++)for(guint i=0;i<b->n[k];i++)gst_clear_buffer(&b->buf[k][i]);
  memset(b,0,sizeof(*b));
}
static void start_clear(StartGate *g){
  for(guint k=0;k<RT_TRACKS;k++)for(guint i=0;i<g->n[k];i++)gst_clear_buffer(&g->rows[k][i].buf);
  memset(g,0,sizeof(*g));g->closed=TRUE;
}
static void start_init(StartGate *g,guint64 generation,guint64 now){
  memset(g,0,sizeof(*g));g->generation=generation;g->started=now;
}
static gboolean start_time_ok(const StartGate *g,guint64 now){
  return !g->closed&&GST_CLOCK_TIME_IS_VALID(now)&&now>=g->started&&now-g->started<=START_TIME;
}
static RtResult start_ref(GstBuffer *b,guint64 *ref){
  gpointer it=NULL;GstMeta *m;guint n=0;*ref=GST_CLOCK_TIME_NONE;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
    if(r->reference&&gst_caps_get_size(r->reference)==1&&gst_structure_has_name(gst_caps_get_structure(r->reference,0),"timestamp/x-ntp")){
      n++;*ref=r->timestamp;
    }
  }
  if(n>1||(n==1&&!GST_CLOCK_TIME_IS_VALID(*ref)))return RT_DOMAIN;
  return RT_OK;
}
/* For synthetic fixtures only, caller may establish continuity independently
 * of receiver PTS via decoded identities and RTP evidence. Default unchanged. */
static RtResult start_add_checked(StartGate *g,guint k,guint64 generation,guint64 now,const GstSegment *seg,GstBuffer *b,gboolean identity_verified){
  if(g->closed||generation!=g->generation||k>=RT_TRACKS)return RT_DISCONT;
  if(!start_time_ok(g,now))return RT_GAP;
  if(!b||!seg||seg->format!=GST_FORMAT_TIME||seg->rate!=1.0||seg->applied_rate!=1.0)return RT_SEGMENT;
  if(GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
     (g->n[k]&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)))return RT_DISCONT;
  if(GST_BUFFER_DTS_IS_VALID(b)&&GST_BUFFER_DTS(b)!=GST_BUFFER_PTS(b))return RT_BUFFER;
  guint64 duration=GST_BUFFER_DURATION(b),run=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)),ref;
  if(!GST_CLOCK_TIME_IS_VALID(run)||!GST_CLOCK_TIME_IS_VALID(duration)||!duration||duration>GST_SECOND)return RT_SEGMENT;
  if(g->n[k]>=START_ROWS||duration>START_TIME-g->duration[k]||gst_buffer_get_size(b)>START_BYTES-g->bytes)return RT_RANGE;
  if(g->n[k]){
    StartRow *prev=&g->rows[k][g->n[k]-1];
    if(seg->start!=prev->seg.start||seg->stop!=prev->seg.stop||seg->base!=prev->seg.base||seg->offset!=prev->seg.offset||seg->time!=prev->seg.time)return RT_SEGMENT;
    if(!identity_verified&&(run<=prev->run||rt_distance(run-prev->run,prev->duration)>START_TOL))return RT_GAP;
  }
  RtResult rc=start_ref(b,&ref);if(rc!=RT_OK)return rc;
  StartRow *r=&g->rows[k][g->n[k]++];
  r->buf=gst_buffer_ref(b);r->seg=*seg;r->run=run;r->duration=duration;r->ref=ref;
  g->duration[k]+=duration;g->bytes+=gst_buffer_get_size(b);return RT_OK;
}
static RtResult start_add(StartGate *g,guint k,guint64 generation,guint64 now,const GstSegment *seg,GstBuffer *b){
  return start_add_checked(g,k,generation,now,seg,b,FALSE);
}
/* Diagnose the exact existing RT_RANGE predicate without altering its
 * threshold, timestamps, ownership, or transaction result. */
typedef enum {
  START_RANGE_NONE=0,START_RANGE_BEGIN_TRANSLATE,START_RANGE_BEGIN_CORRECTION,
  START_RANGE_MAP_TRANSLATE,START_RANGE_MAP_CORRECTION,START_RANGE_PREFIX,START_RANGE_ADVANCE
} StartRangeReason;
typedef struct {StartRangeReason reason;guint track,row;guint64 origin,ref_delta,correction;} StartRange;
static void start_range_project(StartRange *d,gboolean begin,guint k,guint row,guint64 origin,guint64 ref0,guint64 ref,guint64 old_run){
  if(!d)return;
  guint64 mapped=GST_CLOCK_TIME_NONE;
  d->track=k;d->row=row;d->origin=origin;d->ref_delta=rt_distance(ref0,ref);
  if(!rt_translate(origin,ref0,ref,&mapped)){
    d->reason=begin?START_RANGE_BEGIN_TRANSLATE:START_RANGE_MAP_TRANSLATE;
    d->correction=GST_CLOCK_TIME_NONE;
  }else if(rt_distance(mapped,old_run)>RT_MAX_CORRECTION){
    d->reason=begin?START_RANGE_BEGIN_CORRECTION:START_RANGE_MAP_CORRECTION;
    d->correction=rt_distance(mapped,old_run);
  }
}
static void start_range_log(const StartRange *d){
  if(d&&d->reason!=START_RANGE_NONE)
    g_printerr("C545D_START_RANGE_REASON,reason=%u,track=%u,row=%u,origin_ns=%" G_GUINT64_FORMAT ",ref_delta_ns=%" G_GUINT64_FORMAT ",correction_ns=%" G_GUINT64_FORMAT ",limit_ns=%" G_GUINT64_FORMAT ",publication=0\n",
      (guint)d->reason,d->track,d->row,d->origin,d->ref_delta,d->correction,(guint64)RT_MAX_CORRECTION);
}
/* All-or-nothing output. Inferred reference values never written as metadata.
 * Caller must prove continuity/domain; duration-only inference is provisional. */
static RtResult start_activate_detailed(StartGate *g,guint64 now,gboolean trusted_domain,gboolean continuous,RtClock *clock,StartBatch *out,StartRange *detail){
  if(detail)*detail=(StartRange){0};
  if(!start_time_ok(g,now))return RT_GAP;
  if(!trusted_domain||!continuous)return RT_DOMAIN;
  for(guint k=0;k<RT_TRACKS;k++)if(out->n[k])return RT_BUFFER;
  guint64 refs[RT_TRACKS],runs[RT_TRACKS];guint anchor[RT_TRACKS];
  for(guint k=0;k<RT_TRACKS;k++){
    guint i=0;while(i<g->n[k]&&!GST_CLOCK_TIME_IS_VALID(g->rows[k][i].ref))i++;
    if(i==g->n[k])return RT_WAIT;
    anchor[k]=i;refs[k]=g->rows[k][i].ref;runs[k]=g->rows[k][i].run;
  }
  RtClock next=*clock;
  RtResult rc=rt_begin(&next,g->generation,refs,runs,TRUE);
  if(rc!=RT_OK){
    if(rc==RT_RANGE&&detail)for(guint k=0;k<RT_TRACKS;k++){
      start_range_project(detail,TRUE,k,anchor[k],runs[0],refs[0],refs[k],runs[k]);
      if(detail->reason!=START_RANGE_NONE)break;
    }
    return rc;
  }
  StartBatch tmp={0};
  for(guint k=0;k<RT_TRACKS;k++){
    guint64 prefix=0;for(guint i=0;i<anchor[k];i++)prefix+=g->rows[k][i].duration;
    if(prefix>refs[k]){
      if(detail)*detail=(StartRange){START_RANGE_PREFIX,k,anchor[k],refs[k],prefix,GST_CLOCK_TIME_NONE};
      rc=RT_RANGE;goto fail;
    }
    guint64 expected=refs[k]-prefix;
    for(guint i=0;i<g->n[k];i++){
      StartRow *r=&g->rows[k][i];guint64 ref=r->ref,pts;
      if(!GST_CLOCK_TIME_IS_VALID(ref)){
        if(i>=anchor[k]){rc=RT_WAIT;goto fail;}
        ref=expected;tmp.inferred++;
      }else if(rt_distance(ref,expected)>START_TOL){rc=RT_GAP;goto fail;}
      rc=rt_map(&next,k,g->generation,&r->seg,GST_BUFFER_PTS(r->buf),ref,FALSE,&pts);
      if(rc!=RT_OK){
        if(rc==RT_RANGE)start_range_project(detail,FALSE,k,i,next.run_anchor,next.ref_anchor,ref,r->run);
        goto fail;
      }
      GstBuffer *b=gst_buffer_copy(r->buf);if(!b){rc=RT_BUFFER;goto fail;}
      GST_BUFFER_PTS(b)=pts;if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=pts;
      tmp.buf[k][tmp.n[k]++]=b;
      if(r->duration>=GST_CLOCK_TIME_NONE-ref){
        if(detail)*detail=(StartRange){START_RANGE_ADVANCE,k,i,ref,r->duration,GST_CLOCK_TIME_NONE};
        rc=RT_RANGE;goto fail;
      }
      expected=ref+r->duration;
    }
  }
  *clock=next;*out=tmp;start_clear(g);return RT_OK;
fail:
  start_batch_clear(&tmp);return rc;
}
static RtResult start_activate(StartGate *g,guint64 now,gboolean trusted_domain,gboolean continuous,RtClock *clock,StartBatch *out){
  StartRange detail={0};
  RtResult rc=start_activate_detailed(g,now,trusted_domain,continuous,clock,out,&detail);
  if(rc==RT_RANGE)start_range_log(&detail);
  return rc;
}
#endif
