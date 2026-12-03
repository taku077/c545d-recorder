/* Hosted-only actual GStreamer 1.28.8 gap replay. No camera, mux or recorder.
 * Compare the exact historical admission PTS against ten finite modes.
 * Separate graph EOS is an experiment, not authorization to restart a camera. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include <string.h>

#define IDS 106
#define MAX_OUT 330
typedef struct {
  guint count[IDS], total;
  guint64 first,last,max_gap;
  guint order_error;
  gint last_id;
  guint out_id[MAX_OUT], out_epoch[MAX_OUT];
  guint64 out_pts[MAX_OUT];
  guint out_eos[MAX_OUT], probe_id[MAX_OUT], probe_epoch[MAX_OUT];
  guint64 probe_pts[MAX_OUT];
  guint probe_total, eos_events, probe_invalid;
  guint segment_matches, segment_invalid, end_matches, grid_invalid;
  guint64 stop_abs[2], end_abs[2];
} Result;

static guint64 pts(guint side,guint id){
  guint pivot=side?42:38;
  guint64 base=side?28890028:9768580;
  return base+(guint64)MIN(id,pivot)*66666666+
    ((guint64)(id>pivot?id-pivot:0)*1000000000+(side?(id==43?15:0):14))/15;
}
static gboolean selected(guint side,guint id,gboolean gap){
  return !gap||id<=(side?68:69)||id>=90;
}
/* Observe the serialized downstream EOS at videorate's sink, before it
 * processes the event. Its src buffer probe records whether that event has
 * arrived. No buffer modification, retained reference or EOS injection. */
typedef struct { Result *r; guint epoch; gboolean eos_seen; guint64 origin; guint64 stop; } Probe;
static GstPadProbeReturn observe_eos(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad; Probe *p=data;
  GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
  if(e&&GST_EVENT_TYPE(e)==GST_EVENT_SEGMENT&&GST_CLOCK_TIME_IS_VALID(p->stop)){
    const GstSegment *seg=NULL;gst_event_parse_segment(e,&seg);
    if(seg&&seg->format==GST_FORMAT_TIME&&seg->stop==p->stop&&seg->rate==1.0&&seg->start==0)p->r->segment_matches++;
    else p->r->segment_invalid++;
  }
  if(e&&GST_EVENT_TYPE(e)==GST_EVENT_EOS){p->eos_seen=TRUE;p->r->eos_events++;}
  return GST_PAD_PROBE_OK;
}
static GstPadProbeReturn observe_buffer(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad; Probe *p=data; Result *r=p->r;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info); guint8 id=0;
  if(!b||r->probe_total>=MAX_OUT||!GST_BUFFER_PTS_IS_VALID(b)||
     GST_BUFFER_PTS(b)>=GST_CLOCK_TIME_NONE-p->origin||
     gst_buffer_extract(b,0,&id,1)!=1){r->probe_invalid++;return GST_PAD_PROBE_OK;}
  guint n=r->probe_total++;
  r->probe_id[n]=id;r->probe_epoch[n]=p->epoch;
  r->probe_pts[n]=GST_BUFFER_PTS(b)+p->origin;r->out_eos[n]=p->eos_seen?1u:0u;
  return GST_PAD_PROBE_OK;
}
static gboolean collect(guint side,gboolean gap,guint64 cap,gboolean drop_only,
    guint lo,guint hi,gboolean rebase,guint64 closing_cap,gboolean bounded,Result *r){
  guint64 origin=rebase?pts(side,lo):0;
  guint n_input=0;for(guint i=lo;i<hi;i++)if(selected(side,i,gap))n_input++;
  guint64 first_pts=pts(side,lo)-origin;
  guint64 stop=bounded?first_pts+gst_util_uint64_scale(n_input,GST_SECOND,15):GST_CLOCK_TIME_NONE;
  GstSegment segment;gst_segment_init(&segment,GST_FORMAT_TIME);segment.stop=stop;
  guint epoch=lo?1u:0u, count=0;guint64 last_end=0;
  GError *error=NULL;
  gchar *description=g_strdup_printf(
    "appsrc name=s format=time block=false handle-segment-change=%s caps=\"video/x-raw,format=GRAY8,width=16,height=16,framerate=15/1\" ! "
    "videorate name=vr skip-to-first=true max-duplication-time=%" G_GUINT64_FORMAT
    " max-closing-segment-duplication-duration=%" G_GUINT64_FORMAT " drop-only=%s ! "
    "appsink name=k sync=false async=false",bounded?"true":"false",cap,closing_cap,drop_only?"true":"false");
  GstElement *p=gst_parse_launch(description,&error);
  g_free(description);
  GstElement *s=NULL,*k=NULL,*vr=NULL;
  GstPad *vr_sink=NULL,*vr_src=NULL;
  gulong sink_probe=0,src_probe=0;
  Probe probe={r,epoch,FALSE,origin,stop};
  GstCaps *sample_caps=NULL;
  gboolean ok=FALSE;
  if(!p||error)goto done;
  s=gst_bin_get_by_name(GST_BIN(p),"s");
  k=gst_bin_get_by_name(GST_BIN(p),"k");
  vr=gst_bin_get_by_name(GST_BIN(p),"vr");
  if(!s||!k||!vr)goto done;
  if(bounded){sample_caps=gst_app_src_get_caps(GST_APP_SRC(s));if(!sample_caps)goto done;}
  vr_sink=gst_element_get_static_pad(vr,"sink");vr_src=gst_element_get_static_pad(vr,"src");
  if(!vr_sink||!vr_src)goto done;
  sink_probe=gst_pad_add_probe(vr_sink,GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,observe_eos,&probe,NULL);
  src_probe=gst_pad_add_probe(vr_src,GST_PAD_PROBE_TYPE_BUFFER,observe_buffer,&probe,NULL);
  if(!sink_probe||!src_probe||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=lo;i<hi;i++)if(selected(side,i,gap)){
    guint8 bytes[256];
    memset(bytes,(int)i,sizeof bytes);
    GstBuffer *b=gst_buffer_new_allocate(NULL,sizeof bytes,NULL);
    if(!b)goto done;
    if(gst_buffer_fill(b,0,bytes,sizeof bytes)!=sizeof bytes){gst_buffer_unref(b);goto done;}
    GST_BUFFER_PTS(b)=pts(side,i)-origin;
    GST_BUFFER_DURATION(b)=66666666;
    if(bounded){
      GstSample *sample=gst_sample_new(b,sample_caps,&segment,NULL);gst_buffer_unref(b);
      if(!sample)goto done;
      GstFlowReturn flow=gst_app_src_push_sample(GST_APP_SRC(s),sample);gst_sample_unref(sample);
      if(flow!=GST_FLOW_OK)goto done;
    }else if(gst_app_src_push_buffer(GST_APP_SRC(s),b)!=GST_FLOW_OK)goto done;
  }
  if(gst_app_src_end_of_stream(GST_APP_SRC(s))!=GST_FLOW_OK)goto done;
  for(;;){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(k),2*GST_SECOND);
    if(!sample){
      if(!gst_app_sink_is_eos(GST_APP_SINK(k)))goto done;
      break;
    }
    GstBuffer *b=gst_sample_get_buffer(sample);
    guint8 bytes[256];
    guint64 ts=b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE;
    gboolean valid=b&&gst_buffer_get_size(b)==sizeof bytes&&
      gst_buffer_extract(b,0,bytes,sizeof bytes)==sizeof bytes&&
      GST_CLOCK_TIME_IS_VALID(ts)&&ts<GST_CLOCK_TIME_NONE-origin&&r->total<MAX_OUT;
    if(valid)ts+=origin; /* report in original absolute coordinate only */
    if(valid){
      guint id=bytes[0];
      valid=id<IDS&&id>=lo&&id<hi&&selected(side,id,gap);
      for(guint j=1;j<sizeof bytes&&valid;j++)valid=bytes[j]==id;
      if(valid){
        if(bounded){
          guint64 rel=ts-origin,dur=GST_BUFFER_DURATION(b);
          guint64 expected=first_pts+gst_util_uint64_scale(count,GST_SECOND,15);
          guint64 next=first_pts+gst_util_uint64_scale(count+1,GST_SECOND,15);
          if(!GST_CLOCK_TIME_IS_VALID(dur)||dur==0||dur>=GST_CLOCK_TIME_NONE-ts||rel!=expected||dur!=next-expected||rel>=stop||dur>stop-rel)r->grid_invalid++;
          else last_end=rel+dur;
          count++;
        }
        if(r->total){
          if(ts<=r->last||r->last_id>(gint)id)r->order_error++;
          else if(ts-r->last>r->max_gap)r->max_gap=ts-r->last;
        }else r->first=ts;
        r->out_id[r->total]=id;r->out_pts[r->total]=ts;r->out_epoch[r->total]=lo?1u:0u;
        r->last=ts;r->last_id=(gint)id;r->count[id]++;r->total++;
      }
    }
    gst_sample_unref(sample);
    if(!valid)goto done;
  }
  if(bounded){
    r->stop_abs[epoch]=stop+origin;r->end_abs[epoch]=last_end+origin;
    if(last_end==stop&&count==n_input)r->end_matches++;
  }
  ok=TRUE;
done:
  if(p){
    if(gst_element_set_state(p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
       gst_element_get_state(p,NULL,NULL,2*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)ok=FALSE;
  }
  if(sink_probe)gst_pad_remove_probe(vr_sink,sink_probe);
  if(src_probe)gst_pad_remove_probe(vr_src,src_probe);
  if(vr_sink)gst_object_unref(vr_sink);
  if(vr_src)gst_object_unref(vr_src);
  if(sample_caps)gst_caps_unref(sample_caps);
  if(vr)gst_object_unref(vr);
  if(s)gst_object_unref(s);
  if(k)gst_object_unref(k);
  if(p)gst_object_unref(p);
  if(error)g_error_free(error);
  return ok;
}
static gboolean trial(guint side,guint mode,Result *r){
  gboolean gap=mode!=0;
  guint64 cap=mode==2?0:300*GST_MSECOND;
  if(mode>=4){
    /* Independent epochs. Modes5/7 rebase each to its first PTS (restore
     * absolute coordinate only for readback); modes6/7 restrict closing
     * duration. These are experiments, not changes to actual recorder. */
    gboolean rebase=mode==5||mode==7||mode==9;
    gboolean bounded=mode>=8;
    guint64 close_cap=mode==6||mode==7?1:GST_SECOND;
    return collect(side,TRUE,cap,FALSE,0,90,rebase,close_cap,bounded,r)&&
           collect(side,TRUE,cap,FALSE,90,IDS,rebase,close_cap,bounded,r);
  }
  return collect(side,gap,cap,mode==3,0,IDS,FALSE,GST_SECOND,FALSE,r);
}

/* Follow-up: actual one-graph segment transition, no EOS between spans.
 * Each mode independently toggles old/new finite stops. Even finite/finite
 * is a known fixture, not an implementation of a live unknown cutoff.
 * A segment start/base/time equal to its absolute first PTS preserves
 * running time at unit rate; prove that from the actual appsink segment. */
typedef struct {
  guint count[IDS], total, invalid, eos, segments, gap_preserved;
  guint64 end[2], max_gap;
  guint guard_drops,guard_invalid,guard_seen,guard_eos;
  guint64 guard_input_end,guard_prior_end;
} Transition;
/* CI-only synthetic ID proof. Real images cannot be identified by equality
 * of pixels; production needs trustworthy admission provenance and common
 * A/V cutoff. Only a serialized EOS, same epoch, full prior coverage and
 * contiguous repeated final ID permit a drop. All other outputs pass. */
typedef struct {
  gboolean eos,have_in,have_out,valid;
  guint in_id,out_id,drops,invalid,seen,eos_count;
  guint64 in_end,out_end;
} TailGuard;
static gboolean guard_fields(GstBuffer *b,guint *id,guint64 *ts,guint64 *end){
  guint8 bytes[256];
  if(!b||gst_buffer_get_size(b)!=sizeof bytes||
     gst_buffer_extract(b,0,bytes,sizeof bytes)!=sizeof bytes||
     !GST_BUFFER_PTS_IS_VALID(b)||!GST_BUFFER_DURATION_IS_VALID(b)||
     !GST_BUFFER_DURATION(b)||GST_BUFFER_DURATION(b)>=GST_CLOCK_TIME_NONE-GST_BUFFER_PTS(b))return FALSE;
  for(guint i=1;i<sizeof bytes;i++)if(bytes[i]!=bytes[0])return FALSE;
  *id=bytes[0];*ts=GST_BUFFER_PTS(b);*end=*ts+GST_BUFFER_DURATION(b);return *id<IDS;
}
static GstPadProbeReturn guard_input(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;TailGuard *g=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM){
    GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
    if(e&&GST_EVENT_TYPE(e)==GST_EVENT_SEGMENT){
      g->have_in=FALSE;g->eos=FALSE; /* out history belongs to src segment */
    }
    if(e&&GST_EVENT_TYPE(e)==GST_EVENT_EOS){g->eos=TRUE;g->eos_count++;}
  }else{
    guint id;guint64 ts,end;
    if(!guard_fields(GST_PAD_PROBE_INFO_BUFFER(info),&id,&ts,&end)||g->eos||
       (g->have_in&&id<=g->in_id)){g->valid=FALSE;g->invalid++;}
    else{g->have_in=TRUE;g->in_id=id;g->in_end=end;}
  }
  return GST_PAD_PROBE_OK;
}
static GstPadProbeReturn guard_output(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;TailGuard *g=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM){
    GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
    if(e&&GST_EVENT_TYPE(e)==GST_EVENT_SEGMENT)g->have_out=FALSE;
    return GST_PAD_PROBE_OK;
  }
  guint id;guint64 ts,end;
  if(!guard_fields(GST_PAD_PROBE_INFO_BUFFER(info),&id,&ts,&end)){
    g->valid=FALSE;g->invalid++;return GST_PAD_PROBE_OK;
  }
  g->seen++;
  if(g->valid&&g->eos&&g->eos_count==1&&g->have_in&&g->have_out&&
     id==g->in_id&&id==g->out_id&&ts==g->out_end&&g->out_end>=g->in_end&&
     g->drops==0){g->drops++;return GST_PAD_PROBE_DROP;}
  g->have_out=TRUE;g->out_id=id;g->out_end=end;
  return GST_PAD_PROBE_OK;
}
static gboolean transition_trial(guint side,guint mode,Transition *out){
  GstElement *p=NULL,*s=NULL,*k=NULL;
  GstCaps *caps=NULL;
  GstElement *vr=NULL;GstPad *sinkpad=NULL,*srcpad=NULL;gulong in_probe=0,out_probe=0;
  TailGuard guard={0};guard.valid=TRUE;
  gboolean guarded=mode>=4;
  GError *error=NULL;
  gboolean ok=FALSE;
  const guint n[2]={side?69u:70u,16u};
  const guint lo[2]={0,90};
  GstSegment seg[2];
  for(guint e=0;e<2;e++){
    gst_segment_init(&seg[e],GST_FORMAT_TIME);
    seg[e].start=seg[e].time=seg[e].base=seg[e].position=pts(side,lo[e]);
    if(!guarded&&(mode&(1u<<e)))seg[e].stop=seg[e].start+gst_util_uint64_scale(n[e],GST_SECOND,15);
  }
  p=gst_parse_launch("appsrc name=s format=time block=false handle-segment-change=true caps=\"video/x-raw,format=GRAY8,width=16,height=16,framerate=15/1\" ! videorate name=vr skip-to-first=true max-duplication-time=300000000 ! appsink name=k sync=false async=false",&error);
  if(!p||error)goto done;
  s=gst_bin_get_by_name(GST_BIN(p),"s");k=gst_bin_get_by_name(GST_BIN(p),"k");
  if(!s||!k)goto done;
  if(guarded){
    vr=gst_bin_get_by_name(GST_BIN(p),"vr");if(!vr)goto done;
    sinkpad=gst_element_get_static_pad(vr,"sink");srcpad=gst_element_get_static_pad(vr,"src");
    if(!sinkpad||!srcpad)goto done;
    in_probe=gst_pad_add_probe(sinkpad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,guard_input,&guard,NULL);
    out_probe=gst_pad_add_probe(srcpad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,guard_output,&guard,NULL);
    if(!in_probe||!out_probe)goto done;
  }
  caps=gst_app_src_get_caps(GST_APP_SRC(s));
  if(!caps||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint e=0;e<2;e++)for(guint j=0;j<n[e];j++){
    guint id=lo[e]+j;guint8 bytes[256];memset(bytes,(int)id,sizeof bytes);
    GstBuffer *b=gst_buffer_new_allocate(NULL,sizeof bytes,NULL);
    if(!b)goto done;
    if(gst_buffer_fill(b,0,bytes,sizeof bytes)!=sizeof bytes){gst_buffer_unref(b);goto done;}
    GST_BUFFER_PTS(b)=pts(side,id);GST_BUFFER_DURATION(b)=66666666;
    /* Negative controls: last frame not yet eagerly emitted, or prior
     * output does not cover full admitted final duration. */
    if(id==105&&mode==5)GST_BUFFER_PTS(b)--;
    if(id==105&&mode==6)GST_BUFFER_DURATION(b)++;
    GstSample *sample=gst_sample_new(b,caps,&seg[e],NULL);gst_buffer_unref(b);
    if(!sample)goto done;
    GstFlowReturn flow=gst_app_src_push_sample(GST_APP_SRC(s),sample);gst_sample_unref(sample);
    if(flow!=GST_FLOW_OK)goto done;
  }
  if(gst_app_src_end_of_stream(GST_APP_SRC(s))!=GST_FLOW_OK)goto done;
  guint64 prev=0;gint prev_id=-1,prev_epoch=-1;guint per[2]={0};
  for(;;){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(k),2*GST_SECOND);
    if(!sample){if(!gst_app_sink_is_eos(GST_APP_SINK(k)))goto done;out->eos=1;break;}
    GstBuffer *b=gst_sample_get_buffer(sample);
    const GstSegment *actual=gst_sample_get_segment(sample);
    guint8 bytes[256];
    gboolean valid=b&&actual&&gst_buffer_get_size(b)==sizeof bytes&&
      gst_buffer_extract(b,0,bytes,sizeof bytes)==sizeof bytes&&out->total<MAX_OUT;
    if(!valid){gst_sample_unref(sample);goto done;}
    guint id=bytes[0],e=id>=90?1u:0u;
    guint64 ts=GST_BUFFER_PTS(b),d=GST_BUFFER_DURATION(b);
    for(guint j=1;j<sizeof bytes;j++)if(bytes[j]!=id)valid=FALSE;
    if(id>=IDS||!selected(side,id,TRUE)||!valid){gst_sample_unref(sample);goto done;}
    guint64 rt=gst_segment_to_running_time(actual,GST_FORMAT_TIME,ts);
    if(actual->format!=GST_FORMAT_TIME||actual->rate!=1.0||actual->applied_rate!=1.0||
       actual->start!=seg[e].start||actual->base!=seg[e].base||actual->time!=seg[e].time||
       actual->stop!=seg[e].stop||rt!=ts||!GST_CLOCK_TIME_IS_VALID(rt)||
       !GST_CLOCK_TIME_IS_VALID(d)||!d||d>=GST_CLOCK_TIME_NONE-ts)out->invalid++;
    else{
      guint64 expect=seg[e].start+gst_util_uint64_scale(per[e],GST_SECOND,15);
      guint64 next=seg[e].start+gst_util_uint64_scale(per[e]+1,GST_SECOND,15);
      if(ts!=expect||d!=next-expect||
         (GST_CLOCK_TIME_IS_VALID(seg[e].stop)&&(ts>=seg[e].stop||d>seg[e].stop-ts)))out->invalid++;
      out->end[e]=ts+d;
    }
    if(prev_epoch!=(gint)e){out->segments++;if(prev_epoch>(gint)e)out->invalid++;prev_epoch=(gint)e;}
    if(out->total){
      if(ts<=prev||prev_id>(gint)id)out->invalid++;
      else if(ts-prev>out->max_gap)out->max_gap=ts-prev;
    }
    prev=ts;prev_id=(gint)id;out->count[id]++;out->total++;per[e]++;
    gst_sample_unref(sample);
  }
  out->gap_preserved=out->max_gap>300*GST_MSECOND;
  ok=TRUE;
done:
  if(p&&(gst_element_set_state(p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
         gst_element_get_state(p,NULL,NULL,2*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS))ok=FALSE;
  if(in_probe)gst_pad_remove_probe(sinkpad,in_probe);
  if(out_probe)gst_pad_remove_probe(srcpad,out_probe);
  if(sinkpad)gst_object_unref(sinkpad);
  if(srcpad)gst_object_unref(srcpad);
  if(vr)gst_object_unref(vr);
  if(guarded){
    out->guard_drops=guard.drops;out->guard_invalid=guard.invalid;out->guard_seen=guard.seen;
    out->guard_eos=guard.eos_count;out->guard_input_end=guard.in_end;out->guard_prior_end=guard.out_end;
  }
  if(caps)gst_caps_unref(caps);
  if(s)gst_object_unref(s);
  if(k)gst_object_unref(k);
  if(p)gst_object_unref(p);
  if(error)g_error_free(error);
  return ok;
}
static gboolean transition_matrix(gboolean upstream_fixed){
  guint masks[2]={0};guint complete=0;
  for(guint side=0;side<2;side++)for(guint mode=0;mode<4;mode++){
    Transition first={0};gboolean stable=TRUE;
    for(guint repeat=0;repeat<10;repeat++){
      Transition t={0};
      if(!transition_trial(side,mode,&t)){stable=FALSE;break;}
      if(!repeat)first=t;
      else if(memcmp(first.count,t.count,sizeof t.count)||first.total!=t.total||
              first.invalid!=t.invalid||first.eos!=t.eos||first.segments!=t.segments||
              first.gap_preserved!=t.gap_preserved||first.max_gap!=t.max_gap||
              memcmp(first.end,t.end,sizeof t.end)){stable=FALSE;break;}
    }
    guint missing=0,dup=0;
    for(guint id=0;id<IDS;id++)if(selected(side,id,TRUE)){
      if(!first.count[id])missing++;else dup+=first.count[id]-1;
    }
    guint64 expect0=pts(side,0)+gst_util_uint64_scale(side?69u:70u,GST_SECOND,15);
    guint64 expect1=pts(side,90)+gst_util_uint64_scale(16,GST_SECOND,15);
    gboolean pass=stable&&first.eos&&first.segments==2&&!first.invalid&&!missing&&!dup&&
      first.gap_preserved&&first.end[0]==expect0&&first.end[1]==expect1;
    if(stable)complete+=10;
    if(pass)masks[side]|=1u<<mode;
    fprintf(stderr,"C545D_GAP_TRANSITION,side=%u,mode=%u,stable=%u,total=%u,missing=%u,duplicates=%u,invalid=%u,segments=%u,eos=%u,gap=%u,end0=%" G_GUINT64_FORMAT ",end1=%" G_GUINT64_FORMAT ",pass=%u,publication=0\n",side,mode,stable?1u:0u,first.total,missing,dup,first.invalid,first.segments,first.eos,first.gap_preserved,first.end[0],first.end[1],pass?1u:0u);
  }
  fprintf(stderr,"C545D_GAP_TRANSITION_COMPLETE,trials_completed=%u,left_mask=%u,right_mask=%u,common_mask=%u,publication=0\n",complete,masks[0],masks[1],masks[0]&masks[1]);
  /* Legacy callers still treat this as exploratory. For a candidate that
   * claims the fixed EOS behavior, require every known-good transition. */
  guint required=upstream_fixed?15u:12u;
  return complete==80&&(masks[0]&required)==required&&(masks[1]&required)==required;
}

static gboolean guard_matrix(gboolean upstream_fixed){
  guint complete=0,passed=0;
  for(guint side=0;side<2;side++)for(guint mode=4;mode<=6;mode++){
    guint pass_count=0,complete_count=0;Transition first={0};
    for(guint repeat=0;repeat<10;repeat++){
      Transition t={0};if(!transition_trial(side,mode,&t))continue;
      complete_count++;complete++;if(!repeat)first=t;
      guint missing=0,dup=0;
      for(guint id=0;id<IDS;id++)if(selected(side,id,TRUE)){
        if(!t.count[id])missing++;else dup+=t.count[id]-1;
      }
      guint64 expect0=pts(side,0)+gst_util_uint64_scale(side?69u:70u,GST_SECOND,15);
      guint64 expect1=pts(side,90)+gst_util_uint64_scale(16,GST_SECOND,15);
      gboolean common=t.eos&&t.segments==2&&!t.invalid&&!missing&&t.gap_preserved&&
        !t.guard_invalid&&t.guard_eos==1&&t.guard_seen==t.total+t.guard_drops&&
        t.end[0]==expect0&&t.end[1]>=t.guard_input_end;
      gboolean pass=common&&(mode==4?(t.guard_drops==(upstream_fixed?0u:1u)&&!dup&&t.end[1]==expect1):
        mode==5?(t.guard_drops==0&&!dup&&t.end[1]==expect1):
        (t.guard_drops==0&&dup==1&&t.end[1]==expect1+66666667));
      if(pass){pass_count++;passed++;}
    }
    fprintf(stderr,"C545D_GAP_GUARD,side=%u,mode=%u,completed=%u,passed=%u,first_drops=%u,first_invalid=%u,first_seen=%u,first_output=%u,first_input_end=%" G_GUINT64_FORMAT ",first_output_end=%" G_GUINT64_FORMAT ",publication=0\n",side,mode,complete_count,pass_count,first.guard_drops,first.guard_invalid,first.guard_seen,first.total,first.guard_input_end,first.end[1]);
  }
  fprintf(stderr,"C545D_GAP_GUARD_COMPLETE,completed=%u,passed=%u,publication=0\n",complete,passed);
  return complete==60&&passed==60;
}
int main(int argc,char **argv){
  guint major,minor,micro,nano;
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);
  gst_version(&major,&minor,&micro,&nano);
#ifdef C545D_UPSTREAM_COMPARE
  /* Explicitly load in THIS test process, rather than trusting a scanner cache. */
  GError *load_error=NULL;
  GstPlugin *loaded=gst_plugin_load_file(argv[1],&load_error);
  if(!loaded||!gst_plugin_is_loaded(loaded)){
    fprintf(stderr,"C545D_GAP_LOAD_FAILED,%s\n",load_error?load_error->message:"not loaded");
    if(load_error)g_error_free(load_error);
    if(loaded)gst_object_unref(loaded);
    gst_deinit();return 3;
  }
  gst_object_unref(loaded);
#endif
  GstElementFactory *factory=gst_element_factory_find("videorate");
  GstPlugin *plugin=factory?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory)):NULL;
  gchar *path=plugin?g_canonicalize_filename(gst_plugin_get_filename(plugin),NULL):NULL;
  gchar *expected=g_canonicalize_filename(argv[1],NULL);
#ifdef C545D_STOCK_SDK_MICRO
  /* Separate official stock SDK comparison only. Accept the exact core
   * release and the matching plugin release with optional numeric packaging
   * revision. Never relax the existing frozen-patched baseline identity. */
  gboolean core_ok=major==1&&minor==28&&micro==C545D_STOCK_SDK_MICRO;
  gchar *prefix=g_strdup_printf("1.28.%u",(guint)C545D_STOCK_SDK_MICRO);
  const gchar *version=plugin?gst_plugin_get_version(plugin):NULL;
  gboolean version_ok=version&&g_str_has_prefix(version,prefix);
  if(version_ok){
    const gchar *suffix=version+strlen(prefix);
    if(*suffix){
      version_ok=*suffix=='.'&&g_ascii_isdigit(suffix[1]);
      for(const gchar *q=suffix+1;version_ok&&*q;q++)if(!g_ascii_isdigit(*q))version_ok=FALSE;
    }
  }
  g_free(prefix);
#else
  gboolean core_ok=major==1&&minor==28&&micro==8;
  gboolean version_ok=plugin&&!g_strcmp0(gst_plugin_get_version(plugin),"1.28.8.1");
#endif
  gboolean path_ok=path&&!g_ascii_strcasecmp(path,expected);
  gboolean ok=core_ok&&version_ok&&path_ok;
#ifdef C545D_UPSTREAM_COMPARE
  gboolean loaded_ok=plugin&&gst_plugin_is_loaded(plugin);
  fprintf(stderr,"C545D_GAP_PROCESS_LOAD,loaded=%u,path_match=%u,publication=0\n",loaded_ok?1u:0u,path_ok?1u:0u);
  ok=ok&&loaded_ok;
#endif
  fprintf(stderr,"C545D_GAP_PLUGIN,core=%u.%u.%u,plugin=%s,core_ok=%u,version_ok=%u,path_match=%u\n",
    major,minor,micro,plugin?gst_plugin_get_version(plugin):"none",
    core_ok?1u:0u,version_ok?1u:0u,path_ok?1u:0u);
  fprintf(stderr,"C545D_GAP_PLUGIN_PATH,actual=%s,expected=%s\n",path?path:"none",expected);
  g_free(path);g_free(expected);
  if(plugin)gst_object_unref(plugin);
  if(factory)gst_object_unref(factory);
  if(!ok){gst_deinit();return 3;}
  guint candidate_mask[2]={0};gboolean baseline_ok=TRUE;
#ifdef C545D_UPSTREAM_COMPARE
  guint normal_pass=0, gap_preserve=0;
  const gchar *expected_mode=g_getenv("C545D_UPSTREAM_EXPECT");
  if(g_strcmp0(expected_mode,"stock")&&g_strcmp0(expected_mode,"candidate")){gst_deinit();return 2;}
  gboolean upstream_fixed=!g_strcmp0(expected_mode,"candidate");
#endif
  for(guint side=0;side<2;side++)for(guint mode=0;mode<10;mode++){
    Result first={0};
    for(guint repeat=0;repeat<10;repeat++){
      Result r={0};
      if(!trial(side,mode,&r)||!r.total||r.order_error){gst_deinit();return 4;}
      if(r.probe_invalid||r.probe_total!=r.total||r.eos_events!=(mode>=4?2u:1u)||
         memcmp(r.probe_id,r.out_id,sizeof r.out_id)||
         memcmp(r.probe_pts,r.out_pts,sizeof r.out_pts)||
         memcmp(r.probe_epoch,r.out_epoch,sizeof r.out_epoch)){
        fprintf(stderr,"C545D_GAP_PROBE_INVALID,side=%u,mode=%u,repeat=%u,probe=%u,output=%u,eos=%u,invalid=%u\n",side,mode,repeat,r.probe_total,r.total,r.eos_events,r.probe_invalid);
        gst_deinit();return 8;
      }
      if(repeat==0)first=r;
      else if(memcmp(first.count,r.count,sizeof r.count)||first.total!=r.total||
              first.first!=r.first||first.last!=r.last||first.max_gap!=r.max_gap||
              memcmp(first.out_id,r.out_id,sizeof r.out_id)||
              memcmp(first.out_pts,r.out_pts,sizeof r.out_pts)||
              memcmp(first.out_epoch,r.out_epoch,sizeof r.out_epoch)||
              memcmp(first.out_eos,r.out_eos,sizeof r.out_eos)||
              first.segment_matches!=r.segment_matches||first.segment_invalid!=r.segment_invalid||
              first.end_matches!=r.end_matches||first.grid_invalid!=r.grid_invalid||
              memcmp(first.stop_abs,r.stop_abs,sizeof r.stop_abs)||memcmp(first.end_abs,r.end_abs,sizeof r.end_abs)){gst_deinit();return 5;}
    }
    guint missing=0,duplicates=0,missing_id=IDS;
    for(guint i=0;i<IDS;i++)if(selected(side,i,mode!=0)){
      if(!first.count[i]){missing++;missing_id=i;}
      else duplicates+=first.count[i]-1;
    }
    fprintf(stderr,"C545D_GAP_REPLAY,side=%u,mode=%u,repeat=10,output=%u,missing=%u,last_missing_id=%u,duplicates=%u,max_gap_ns=%" G_GUINT64_FORMAT ",publication=0\n",
      side,mode,first.total,missing,missing_id,duplicates,first.max_gap);
    guint after_eos=0;
    for(guint j=0;j<first.total;j++)after_eos+=first.out_eos[j];
    fprintf(stderr,"C545D_GAP_EOS_PROBE,side=%u,mode=%u,events=%u,pre=%u,post=%u,matched=1,publication=0\n",side,mode,first.eos_events,first.total-after_eos,after_eos);
    /* Record every occurrence of repeated IDs and their actual output PTS
     * and epoch. A duplicate need not have occurred during EOS. */
    if(mode>=4){
      for(guint j=0;j<first.total;j++)if(first.count[first.out_id[j]]>1)
        fprintf(stderr,"C545D_GAP_DUP_DETAIL,side=%u,mode=%u,epoch=%u,row=%u,id=%u,pts_ns=%" G_GUINT64_FORMAT ",after_sink_eos=%u,publication=0\n",
          side,mode,first.out_epoch[j],j,first.out_id[j],first.out_pts[j],first.out_eos[j]);
      for(guint id=0;id<IDS;id++)if(selected(side,id,TRUE)&&!first.count[id])
        fprintf(stderr,"C545D_GAP_MISSING_DETAIL,side=%u,mode=%u,id=%u,publication=0\n",side,mode,id);
      gboolean boundary_ok=mode<8||(first.segment_matches==2&&!first.segment_invalid&&first.end_matches==2&&!first.grid_invalid);
      if(mode>=8)fprintf(stderr,"C545D_GAP_BOUNDED,side=%u,mode=%u,segments=%u,invalid_segments=%u,end_matches=%u,grid_invalid=%u,stop0=%" G_GUINT64_FORMAT ",end0=%" G_GUINT64_FORMAT ",stop1=%" G_GUINT64_FORMAT ",end1=%" G_GUINT64_FORMAT ",publication=0\n",side,mode,first.segment_matches,first.segment_invalid,first.end_matches,first.grid_invalid,first.stop_abs[0],first.end_abs[0],first.stop_abs[1],first.end_abs[1]);
      if(!missing&&!duplicates&&first.max_gap>300*GST_MSECOND&&boundary_ok)candidate_mask[side]|=1u<<mode;
    }
    #ifdef C545D_UPSTREAM_COMPARE
    if(mode==0&&!missing&&!duplicates)normal_pass|=1u<<side;
    if(mode==1&&!missing&&!duplicates&&first.max_gap>300*GST_MSECOND)gap_preserve|=1u<<side;
    #endif
    if((mode==0&&(missing||duplicates))||
       (mode==1&&(missing!=1||missing_id!=(side?68u:69u)||duplicates))||
       (mode==2&&(missing||duplicates!=(side?21u:20u))))baseline_ok=FALSE;
  }
  guint common=candidate_mask[0]&candidate_mask[1];
  fprintf(stderr,"C545D_GAP_COMPARISON_COMPLETE,trials=200,baseline_ok=%u,left_mask=%u,right_mask=%u,common_mask=%u,publication=0\n",
    baseline_ok?1u:0u,candidate_mask[0],candidate_mask[1],common);
  #ifdef C545D_UPSTREAM_COMPARE
  /* The legacy oracle intentionally requires stock bugs in modes1/2 and
   * guard mode4. Report it unchanged; do not require fixed code to reproduce
   * a bug. Independent normal-mode gate remains mandatory. */
  gboolean transition_ok=transition_matrix(upstream_fixed);
  gboolean guard_ok=guard_matrix(upstream_fixed);
  guint required=upstream_fixed?1008u:768u;
  gboolean eos_ok=(common&required)==required;
  fprintf(stderr,"C545D_UPSTREAM_EOS_INVARIANTS,mode=%s,transition=%u,guard=%u,split=%u,publication=0\n",expected_mode,transition_ok?1u:0u,guard_ok?1u:0u,eos_ok?1u:0u);
  fprintf(stderr,"C545D_UPSTREAM_GAP_COMPARE_COMPLETE,trials=200,normal_mask=%u,gap_preserve_mask=%u,legacy_baseline_ok=%u,common_mask=%u,publication=0\n",normal_pass,gap_preserve,baseline_ok?1u:0u,common);
  gst_deinit();
  return normal_pass==3&&transition_ok&&guard_ok&&eos_ok?0:9;
  #else
  if(baseline_ok&&common){transition_matrix(FALSE);guard_matrix(FALSE);}
  gst_deinit();
  if(!baseline_ok)return 7;
  if(!common)return 6; /* finite negative result; keep ordinary regressions */
  puts("C545D_GAP_WINDOWS_REPLAY_PASS,trials=200,publication=0");
  return 0;
  #endif
}
