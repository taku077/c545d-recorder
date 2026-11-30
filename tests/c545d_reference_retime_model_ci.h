/* CI prototype only. Caller must establish a trusted common sender clock
 * domain and stage startup across ALL tracks. No production fallback policy.
 * All calls serialized by caller; rejection leaves the state unchanged. */
#ifndef C545D_REFERENCE_RETIME_MODEL_CI_H
#define C545D_REFERENCE_RETIME_MODEL_CI_H
#include <gst/gst.h>
#define RT_TRACKS 3u
#define RT_MAX_CORRECTION (2*GST_SECOND)
#define RT_MAX_STEP (2*GST_SECOND)
typedef enum {RT_OK,RT_WAIT,RT_DOMAIN,RT_SEGMENT,RT_RANGE,RT_DISCONT,RT_ORDER,RT_GAP,RT_BUFFER} RtResult;
typedef struct {
  guint64 ref_anchor,run_anchor,generation;
  guint64 last_ref[RT_TRACKS],last_run[RT_TRACKS];
  guint seen;
  gboolean ready;
} RtClock;
static guint64 rt_distance(guint64 a,guint64 b){return a>=b?a-b:b-a;}
static gboolean rt_translate(guint64 origin,guint64 ref0,guint64 ref,guint64 *out){
  if(!GST_CLOCK_TIME_IS_VALID(origin)||!GST_CLOCK_TIME_IS_VALID(ref0)||!GST_CLOCK_TIME_IS_VALID(ref))return FALSE;
  if(ref>=ref0){
    guint64 d=ref-ref0;
    if(d>=GST_CLOCK_TIME_NONE-origin)return FALSE;
    *out=origin+d;
  }else{
    guint64 d=ref0-ref;
    if(d>origin)return FALSE;
    *out=origin-d;
  }
  return TRUE;
}
/* All three initial references must be provided by the same generation.
 * Use track0 as the one common anchor, never anchor each track separately.
 * This only bounds the initial inconsistency; it cannot prove clock domain. */
static RtResult rt_begin(RtClock *c,guint64 generation,const guint64 ref[RT_TRACKS],const guint64 run[RT_TRACKS],gboolean trusted_domain){
  if(!trusted_domain)return RT_DOMAIN;
  if(c->ready&&generation<=c->generation)return RT_DISCONT;
  for(guint i=0;i<RT_TRACKS;i++)
    if(!GST_CLOCK_TIME_IS_VALID(ref[i])||!GST_CLOCK_TIME_IS_VALID(run[i]))return RT_WAIT;
  for(guint i=0;i<RT_TRACKS;i++){
    guint64 t;
    if(!rt_translate(run[0],ref[0],ref[i],&t)||rt_distance(t,run[i])>RT_MAX_CORRECTION)return RT_RANGE;
  }
  RtClock next={0};
  next.ready=TRUE;next.generation=generation;next.ref_anchor=ref[0];next.run_anchor=run[0];
  *c=next;return RT_OK;
}
static RtResult rt_map(RtClock *c,guint track,guint64 generation,const GstSegment *seg,guint64 pts,guint64 ref,gboolean discontinuity,guint64 *out_pts){
  if(!c->ready)return RT_WAIT;
  if(track>=RT_TRACKS||generation!=c->generation||discontinuity)return RT_DISCONT;
  if(!GST_CLOCK_TIME_IS_VALID(ref))return RT_WAIT;
  if(!seg||seg->format!=GST_FORMAT_TIME||seg->rate!=1.0||seg->applied_rate!=1.0)return RT_SEGMENT;
  guint64 old_run=gst_segment_to_running_time(seg,GST_FORMAT_TIME,pts),new_run;
  if(!GST_CLOCK_TIME_IS_VALID(old_run))return RT_SEGMENT;
  if(!rt_translate(c->run_anchor,c->ref_anchor,ref,&new_run)||rt_distance(old_run,new_run)>RT_MAX_CORRECTION)return RT_RANGE;
  if(c->seen&(1u<<track)){
    if(ref<=c->last_ref[track]||new_run<=c->last_run[track])return RT_ORDER;
    if(ref-c->last_ref[track]>RT_MAX_STEP)return RT_GAP;
  }
  guint64 candidate=gst_segment_position_from_running_time(seg,GST_FORMAT_TIME,new_run);
  if(!GST_CLOCK_TIME_IS_VALID(candidate)||gst_segment_to_running_time(seg,GST_FORMAT_TIME,candidate)!=new_run)return RT_SEGMENT;
  c->last_ref[track]=ref;c->last_run[track]=new_run;c->seen|=1u<<track;
  *out_pts=candidate;return RT_OK;
}
/* Raw decoded buffers only. Copy header/metadata, share payload; never edit
 * original, never assume compressed DTS can be changed safely. */
static RtResult rt_buffer(RtClock *c,guint track,guint64 generation,const GstSegment *seg,GstBuffer *in,GstBuffer **out){
  if(!in||!out||*out)return RT_BUFFER;
  if(GST_BUFFER_DTS_IS_VALID(in)&&GST_BUFFER_DTS(in)!=GST_BUFFER_PTS(in))return RT_BUFFER;
  gpointer state=NULL;GstMeta *meta;guint count=0;guint64 ref=GST_CLOCK_TIME_NONE;
  while((meta=gst_buffer_iterate_meta_filtered(in,&state,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *m=(GstReferenceTimestampMeta*)meta;
    if(m->reference&&gst_caps_get_size(m->reference)==1&&gst_structure_has_name(gst_caps_get_structure(m->reference,0),"timestamp/x-ntp")){
      count++;ref=m->timestamp;
    }
  }
  if(count>1)return RT_DOMAIN;
  RtClock next=*c;guint64 pts;
  RtResult rc=rt_map(&next,track,generation,seg,GST_BUFFER_PTS(in),ref,GST_BUFFER_FLAG_IS_SET(in,GST_BUFFER_FLAG_DISCONT),&pts);
  if(rc!=RT_OK)return rc;
  GstBuffer *b=gst_buffer_copy(in);
  if(!b)return RT_BUFFER;
  GST_BUFFER_PTS(b)=pts;
  if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=pts;
  *out=b;*c=next;return RT_OK;
}
#endif
