/* CI-only real TCP/MP4 mechanics probe, not the production sync gate.
 * Reuse both graph builders, one input lifetime, one serialized writer.
 * Input running-time is preserved relative to each file's common origin;
 * audio NTP continuity and exact identities are checked independently.
 * No physical or cross-camera sync qualification, no legacy epoch change. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_native_admission_ci.h"
#include "c545d_audio_identity_ci.h"
#include "c545d_native_sr_latch_shared_ci.h"
#include "c545d_native_au_proof_ci.h"
#include "c545d_native_start_drain_ci.h"
#include "c545d_same_input_handoff_ci.h"
#include "../native/recorder/c545d_session.h"
#include <gst/app/gstappsink.h>
#include <glib/gstdio.h>
#include <stdio.h>
#define HOLD (240*GST_MSECOND)
#define BLOCK (40*GST_MSECOND)
#define CATCHUP_MAX_AUDIO 160u /* fixture census budget, not a production limit */
typedef struct {
  GstElement *p; GstBus *bus; GstAppSrc *src[3];
  guint count[3],audio_target,opened,closed; gboolean eos;
  guint64 origin;
  C545dEpochGate epoch; /* CI-only ownership accounting, not legacy session */
  gboolean null_verified;
} Output;
typedef struct {
  GstElement *p; GstBus *bus; GstAppSink *sink[3];
  GstCaps *caps[3]; GstSegment seg[3]; gboolean known[3];
  guint64 last[3], audio_ref; gint audio_id;
  gboolean ntp; RtClock clock; guint64 refs[3],dur[3],mapped[3]; guint map_count[3];
  GstElement *rtsp[2]; SrState sr[2]; Attr attr[2]; MetaProbe probes[2][4]; gboolean sr_initialized;
  Trace *tr[2]; AuTrace *au[2];
} Input;
/* Same proven parser latch as the original recovery worker. Keep all
 * RTP/SR observation state across the output boundary; stop input before
 * disconnecting callbacks or freeing the bounded rings. */
static gboolean attach_latch(Input *in){
  in->sr_initialized=TRUE;
  for(guint k=0;k<2;k++){
    g_mutex_init(&in->sr[k].lock);g_mutex_init(&in->attr[k].lock);
    in->attr[k].sr=&in->sr[k];
  }
  for(guint k=0;k<2;k++){
    in->sr[k].new_manager=g_signal_connect(in->rtsp[k],"new-manager",G_CALLBACK(sr_manager),&in->sr[k]);
    if(!in->sr[k].new_manager)return FALSE;
    for(guint j=0;j<4;j++)in->probes[k][j].attr=&in->attr[k];
    if(!meta_attach(&in->probes[k][0],in->p,k?"vd1":"vd0","sink",k,0)||
       !meta_attach(&in->probes[k][1],in->p,k?"vd1":"vd0","src",k,1)||
       !meta_attach(&in->probes[k][2],in->p,k?"vp1":"vp0","src",k,2)||
       !meta_attach(&in->probes[k][3],in->p,k?"vc1":"vc0","src",k,3))return FALSE;
  }
  return TRUE;
}
static gboolean detach_latch(Input *in){
  if(!in->sr_initialized)return TRUE;
  gboolean ok=TRUE;
  for(guint k=0;k<2;k++){
    for(guint j=0;j<4;j++){
      MetaProbe *p=&in->probes[k][j];
      if(p->token)gst_pad_remove_probe(p->pad,p->token);
      if(p->pad)gst_object_unref(p->pad);
    }
    ok=ok&&in->sr[k].total>0&&!in->sr[k].failed&&!in->sr[k].invalid;
    fprintf(stderr,"C545D_HANDOFF_LATCH_CENSUS,track=%u,attempted=%u,fixed=%u,rejected=%u,sr=%llu,publication=0\n",
      k,in->attr[k].attempted,in->attr[k].fixed,in->attr[k].rejected,(unsigned long long)in->sr[k].total);
    sr_close(&in->sr[k],in->rtsp[k],k);attr_clear(&in->attr[k]);
  }
  return ok;
}
static gboolean near(guint64 a,guint64 b,guint64 tol){
  return a>=b?a-b<=tol:b-a<=tol;
}
static gboolean live(Input *in,gboolean hold){
  GstMessage *m=gst_bus_pop_filtered(in->bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
  if(m){g_printerr("C545D_HANDOFF_INPUT_BUS_REJECT,type=%u,hold=%u,publication=0\n",(guint)GST_MESSAGE_TYPE(m),(guint)hold);gst_message_unref(m);return FALSE;}
  for(guint k=0;k<3;k++){
    guint64 dropped=0;
    g_object_get(in->sink[k],"dropped",&dropped,NULL);
    gboolean eos=gst_app_sink_is_eos(in->sink[k]);
    guint64 level=hold?gst_app_sink_get_current_level_buffers(in->sink[k]):0;
    if(dropped||eos||(hold&&level>=8)){
      g_printerr("C545D_HANDOFF_INPUT_HOLD_REJECT,track=%u,hold=%u,dropped=%" G_GUINT64_FORMAT ",eos=%u,level=%" G_GUINT64_FORMAT ",publication=0\n",k,(guint)hold,dropped,(guint)eos,level);return FALSE;
    }
  }
  return TRUE;
}
static gboolean sample_info(GstSample *s,guint64 *run,guint64 *ref,gint *id){
  GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
  if(!b||!seg||seg->format!=GST_FORMAT_TIME||seg->rate!=1||seg->applied_rate!=1||
     !GST_BUFFER_PTS_IS_VALID(b)||!GST_BUFFER_DURATION_IS_VALID(b)||!GST_BUFFER_DURATION(b))return FALSE;
  *run=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  *ref=GST_CLOCK_TIME_NONE;*id=-1;
  if(!GST_CLOCK_TIME_IS_VALID(*run))return FALSE;
  if(gst_buffer_get_size(b)==C545D_AUDIO_ID_BYTES){
    GstMapInfo map;gpointer it=NULL;GstMeta *m;guint n=0;
    if(gst_buffer_map(b,&map,GST_MAP_READ)){
      *id=c545d_audio_id_read(map.data,map.size);gst_buffer_unmap(b,&map);
    }
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
      if(v->reference&&gst_caps_get_size(v->reference)==1&&
         gst_structure_has_name(gst_caps_get_structure(v->reference,0),"timestamp/x-ntp")){
        *ref=v->timestamp;n++;
      }
    }
    if(n!=1)*ref=GST_CLOCK_TIME_NONE;
  }
  return TRUE;
}
static gboolean check(Input *in,GstSample *s,guint k,guint64 *run,gint *id){
  guint64 ref;GstBuffer *b=gst_sample_get_buffer(s);
  GstCaps *caps=gst_sample_get_caps(s);const GstSegment *seg=gst_sample_get_segment(s);
  if(!sample_info(s,run,&ref,id)||!caps||
     GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
     GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)){
    g_printerr("C545D_HANDOFF_INPUT_REJECT,track=%u,reason=1,buffer=%u,caps=%u,segment=%u,pts=%u,duration=%u,gap=%u,corrupted=%u,discont=%u,publication=0\n",k,(guint)(b!=NULL),(guint)(caps!=NULL),(guint)(seg!=NULL),(guint)(b&&GST_BUFFER_PTS_IS_VALID(b)),(guint)(b&&GST_BUFFER_DURATION_IS_VALID(b)&&GST_BUFFER_DURATION(b)),(guint)(b&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)),(guint)(b&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)),(guint)(b&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)));
    return FALSE;
  }
  if(in->known[k]){
    GstSegment *p=&in->seg[k];
    if(!gst_caps_is_equal(caps,in->caps[k])||p->start!=seg->start||p->stop!=seg->stop||
       p->base!=seg->base||p->offset!=seg->offset||p->time!=seg->time||*run<=in->last[k]){
      g_printerr("C545D_HANDOFF_INPUT_REJECT,track=%u,reason=2,caps_equal=%u,segment_equal=%u,run_increasing=%u,publication=0\n",k,(guint)gst_caps_is_equal(caps,in->caps[k]),(guint)(p->start==seg->start&&p->stop==seg->stop&&p->base==seg->base&&p->offset==seg->offset&&p->time==seg->time),(guint)(*run>in->last[k]));
      return FALSE;
    }
  }
  if(in->ntp){
    GstBuffer *normalized=NULL;guint64 value=GST_CLOCK_TIME_NONE;
    RtResult rc=normalize_raw(seg,b,&normalized);
    if(rc==RT_OK)rc=start_ref(normalized,&value);
    gst_clear_buffer(&normalized);
    if(rc!=RT_OK||!GST_CLOCK_TIME_IS_VALID(value)||
       (in->known[k]&&(value<=in->refs[k]||
         !near(value-in->refs[k],in->dur[k],START_TOL)))){
      NtpAudit audit; (void)audit_ntp(b,&audit);
      fprintf(stderr,"C545D_HANDOFF_NTP_AUDIT,track=%u,count=%u,invalid=%u,caps_diff=%u,duration_diff=%u,span_ns=%llu,publication=0\n",
        k,audit.count,audit.invalid,audit.caps_diff,audit.duration_diff,(unsigned long long)audit.span);
      g_print("C545D_HANDOFF_NTP_REJECT,track=%u,reason=%u,valid=%u,previous=%u,publication=0\n",
        k,(guint)rc,(guint)GST_CLOCK_TIME_IS_VALID(value),(guint)in->known[k]);
      return FALSE;
    }
    in->refs[k]=value;in->dur[k]=GST_BUFFER_DURATION(b);
  }
  if(k==2){
    if(*id<0||!GST_CLOCK_TIME_IS_VALID(ref)||GST_BUFFER_DURATION(b)!=BLOCK||
       (in->known[k]&&(*id!=in->audio_id+1||ref<=in->audio_ref||
          !near(ref-in->audio_ref,BLOCK,5*GST_MSECOND)||!near(*run-in->last[k],BLOCK,5*GST_MSECOND)))){
      g_printerr("C545D_HANDOFF_INPUT_REJECT,track=2,reason=3,id_valid=%u,ref_valid=%u,duration_ok=%u,previous=%u,publication=0\n",(guint)(*id>=0),(guint)GST_CLOCK_TIME_IS_VALID(ref),(guint)(GST_BUFFER_DURATION(b)==BLOCK),(guint)in->known[k]);
      return FALSE;
    }
    in->audio_ref=ref;in->audio_id=*id;
  }
  if(!in->known[k]){in->caps[k]=gst_caps_ref(caps);in->seg[k]=*seg;in->known[k]=TRUE;}
  in->last[k]=*run;return TRUE;
}
/* Same input generation throughout: one existing reference anchor, no
 * per-file clock restart. Only file-local output origin changes. */
static gboolean map_run(Input *in,GstSample *s,guint k,guint64 *run){
  if(!in->ntp)return TRUE;
  GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
  guint64 pts=GST_CLOCK_TIME_NONE;
  RtResult rc=rt_map(&in->clock,k,1,seg,GST_BUFFER_PTS(b),in->refs[k],FALSE,&pts);
  if(rc!=RT_OK){
    g_print("C545D_HANDOFF_MAP_REJECT,track=%u,reason=%u,publication=0\n",k,(guint)rc);return FALSE;
  }
  *run=gst_segment_to_running_time(seg,GST_FORMAT_TIME,pts);
  if(!GST_CLOCK_TIME_IS_VALID(*run))return FALSE;
  in->mapped[k]=*run;in->map_count[k]++;
  return TRUE;
}
static gboolean messages(Output *o){
  GstMessage *m;
  while((m=gst_bus_pop(o->bus))){
    GstMessageType type=GST_MESSAGE_TYPE(m);gboolean ok=type!=GST_MESSAGE_ERROR;
    if(type==GST_MESSAGE_EOS)o->eos=TRUE;
    if(type==GST_MESSAGE_ELEMENT){
      const GstStructure *s=gst_message_get_structure(m);
      if(s&&gst_structure_has_name(s,"splitmuxsink-fragment-opened")){
        o->opened++;if(o->epoch.generation&&!c545d_epoch_fragment(&o->epoch,o->epoch.generation,true))ok=FALSE;
      }
      if(s&&gst_structure_has_name(s,"splitmuxsink-fragment-closed")){
        o->closed++;if(o->epoch.generation&&!c545d_epoch_fragment(&o->epoch,o->epoch.generation,false))ok=FALSE;
      }
    }
    gst_message_unref(m);if(!ok){g_printerr("C545D_HANDOFF_OUTPUT_BUS_REJECT,publication=0\n");return FALSE;}
  }
  return TRUE;
}
static void release_output(Output *o){
  if(o->p)gst_element_set_state(o->p,GST_STATE_NULL);
  for(guint k=0;k<3;k++)if(o->src[k])gst_object_unref(o->src[k]);
  if(o->bus)gst_object_unref(o->bus);
  if(o->p)gst_object_unref(o->p);
}
static gboolean prepare(Output *o,const gchar *path){
  o->audio_target=50;
  o->p=build_output();if(!o->p)return FALSE;
  o->bus=gst_element_get_bus(o->p);if(!o->bus)return FALSE;
  GstElement *m=gst_bin_get_by_name(GST_BIN(o->p),"mux");if(!m)return FALSE;
  g_object_set(m,"location",path,NULL);gst_object_unref(m);
  const gchar *names[]={"o0","o1","o2"};
  for(guint k=0;k<3;k++){
    o->src[k]=GST_APP_SRC(gst_bin_get_by_name(GST_BIN(o->p),names[k]));
    if(!o->src[k])return FALSE;
    gst_app_src_set_max_buffers(o->src[k],k==2?64:8);
    gst_app_src_set_max_bytes(o->src[k],k==2?262144:16777216);
  }
  return TRUE;
}
static gboolean push(Output *o,GstSample *s,guint k,guint64 run,gint id,guint generation){
  if(run<o->origin||(o->epoch.generation&&(o->epoch.phase!=C545D_E_ACTIVE||o->epoch.generation!=generation)))return FALSE;
  GstBuffer *b=gst_buffer_copy(gst_sample_get_buffer(s));if(!b)return FALSE;
  GST_BUFFER_PTS(b)=run-o->origin;
  if(GST_BUFFER_DTS_IS_VALID(b))GST_BUFFER_DTS(b)=GST_BUFFER_PTS(b);
  guint64 pts=GST_BUFFER_PTS(b);GstFlowReturn flow;
  C545dAdmission rc=c545d_admit(o->src[k],b,k==2?64:8,k==2?262144:16777216,&flow);
  if(rc==C545D_FULL||rc==C545D_INVALID)gst_buffer_unref(b);
  if(rc!=C545D_PUSHED)return FALSE;
  if(o->epoch.generation&&!c545d_epoch_accept(&o->epoch,generation,k))return FALSE;
  if(k==2)g_print("C545D_HANDOFF_AUDIO,generation=%u,row=%u,id=%d,pts_ns=%" G_GUINT64_FORMAT "\n",
    generation,o->count[k],id,pts);
  o->count[k]++;return TRUE;
}
static gboolean record_more(Input *in,Output *o,guint gen){
  GstSample *s=NULL;guint64 run;gint id;
  guint64 deadline=gst_util_get_timestamp()+8*GST_SECOND,low_since=0;
  gboolean catchup=in->ntp&&gen==1;
  /* The committed startup batch can fill all three input sinks while it
   * drains. Keep the same owner recording until sustained headroom exists;
   * never discard backlog or enlarge any media queue or hold deadline. */
  while(o->count[2]<o->audio_target||catchup){
    guint64 now=gst_util_get_timestamp();
    if(now>=deadline||!live(in,FALSE)||!messages(o)||o->eos)goto fail;
    if(catchup){
      guint64 levels[3];
      for(guint k=0;k<3;k++)levels[k]=gst_app_sink_get_current_level_buffers(in->sink[k]);
      if(o->count[2]>=o->audio_target&&levels[0]<=1&&levels[1]<=1&&levels[2]<=1){
        if(!low_since)low_since=now;
        if(now-low_since>=HOLD){
          g_print("C545D_HANDOFF_READY,old_audio=%u,min_audio=%u,levels=%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT ",low_us=%" G_GUINT64_FORMAT ",publication=0\n",
            o->count[2],o->audio_target,levels[0],levels[1],levels[2],(now-low_since)/GST_USECOND);
          break;
        }
      }else low_since=0;
      if(o->count[2]>=CATCHUP_MAX_AUDIO)goto fail;
    }
    for(guint k=0;k<3;k++){
      if(gst_app_src_get_current_level_buffers(o->src[k])>=(k==2?64u:8u))continue;
      s=gst_app_sink_try_pull_sample(in->sink[k],0);
      if(!s)continue;
      if(!check(in,s,k,&run,&id)||!map_run(in,s,k,&run)||!push(o,s,k,run,id,gen))goto fail;
      gst_sample_unref(s);s=NULL;
    }
    g_usleep(1000);
  }
  return o->count[0]>=20&&o->count[1]>=20;
fail:
  if(catchup)g_printerr("C545D_HANDOFF_CATCHUP_REJECT,old_audio=%u,min_audio=%u,levels=%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT ",publication=0\n",
    o->count[2],o->audio_target,gst_app_sink_get_current_level_buffers(in->sink[0]),gst_app_sink_get_current_level_buffers(in->sink[1]),gst_app_sink_get_current_level_buffers(in->sink[2]));
  if(s)gst_sample_unref(s);
  return FALSE;
}
typedef struct { C545dSession session; gboolean delivered; } StopProbe;
static gpointer request_probe_stop(gpointer data){
  StopProbe *p=data;
  p->delivered=c545d_session_request_stop(&p->session,p->session.id);
  return NULL;
}
/* CI-only adapter: preserve the closed output epoch in old, reserve a
 * fresh output epoch under the real session stop lock. No legacy seal or
 * resume on a live input. No GStreamer calls under the lock. */
static gboolean reserve_output(C545dSession *session,Handoff *h,Output *old,Evidence *v){
  C545dEpochGate next={0};gboolean ready=FALSE;
  g_mutex_lock(&session->lock);
  v->stop=session->stopped;
  if(session->state==C545D_SESSION_GRAPH_OWNED&&session->epoch.generation==old->epoch.generation&&
     c545d_epoch_begin(&next,v->next_generation)&&handoff_take(h,&old->epoch,v)){
    session->epoch=next;session->state=C545D_SESSION_STARTING;ready=TRUE;
  }
  g_mutex_unlock(&session->lock);
  return ready;
}
static gpointer stop_reserved_output(gpointer data){
  C545dSession *session=data;
  return GINT_TO_POINTER(c545d_session_request_stop(session,session->id));
}
static gboolean record(Input *in,Output *o,guint gen,GstSample *initial_audio,guint64 deadline,
    Handoff *handoff,Output *old,gboolean hash_verified,gboolean stop_case,gboolean *stop_rejected,
    C545dSession *session,gboolean stop_after_reserve,gboolean stop_after_claim){
  GstSample *s[3]={NULL,NULL,initial_audio};guint64 run[3];gint id[3];
  gboolean ok=FALSE;
  for(guint k=0;k<3;k++){
    if(!s[k])s[k]=gst_app_sink_try_pull_sample(in->sink[k],40*GST_MSECOND);
    if(!s[k]){g_printerr("C545D_HANDOFF_FIRST_PULL_REJECT,generation=%u,track=%u,publication=0\n",gen,k);goto done;}
    if(!check(in,s[k],k,&run[k],&id[k]))goto done;
  }
  if(in->ntp){
    if(!in->clock.ready){
      /* Owned synthetic common clock only; no real-camera trust assertion. */
      RtResult rc=rt_begin(&in->clock,1,in->refs,run,TRUE);
      if(rc!=RT_OK){g_print("C545D_HANDOFF_ANCHOR_REJECT,reason=%u\n",(guint)rc);goto done;}
      g_print("C545D_HANDOFF_ANCHOR,ref=%" G_GUINT64_FORMAT ",run=%" G_GUINT64_FORMAT ",publication=0\n",
        in->clock.ref_anchor,in->clock.run_anchor);
    }
    for(guint k=0;k<3;k++)if(!map_run(in,s[k],k,&run[k]))goto done;
    g_print("C545D_HANDOFF_MAPPED_START,generation=%u,ref0=%" G_GUINT64_FORMAT ",ref1=%" G_GUINT64_FORMAT ",ref2=%" G_GUINT64_FORMAT ",mapped0=%" G_GUINT64_FORMAT ",mapped1=%" G_GUINT64_FORMAT ",mapped2=%" G_GUINT64_FORMAT ",publication=0\n",
      gen,in->refs[0],in->refs[1],in->refs[2],run[0],run[1],run[2]);
  }
  if(handoff){
    /* The actual three first samples have passed caps/segment, reference,
     * duration and ID continuity checks above. No new output has started. */
    Evidence v={0};
    v.input_id=1;v.domain_id=in->clock.generation;v.now=gst_util_get_timestamp();
    v.next_generation=gen;v.ready_mask=7;
    for(guint k=0;k<3;k++)v.first_ref[k]=in->refs[k];
    v.input_healthy=live(in,TRUE);v.continuity_proven=in->clock.ready&&in->clock.seen==7;
    v.output_empty=TRUE;
    for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(old->src[k])||
        gst_app_src_get_current_level_bytes(old->src[k]))v.output_empty=FALSE;
    v.output_null=old->null_verified;v.hash_verified=hash_verified;
    if(stop_case){
      /* Deterministic stop-before-take ordering using the real session stop
       * API on another thread. No claim of testing every concurrent race. */
      StopProbe p={0};c545d_session_init(&p.session);
      p.session.epoch=old->epoch;p.session.state=C545D_SESSION_GRAPH_OWNED;
      GThread *thread=g_thread_new("handoff-stop",request_probe_stop,&p);
      g_thread_join(thread);
      v.stop=c545d_session_stopped(&p.session);
      gboolean cancelled=g_cancellable_is_cancelled(p.session.cancel);
      c545d_session_clear(&p.session);
      v.now=gst_util_get_timestamp();
      v.input_healthy=live(in,TRUE);
      /* A counterfactual copy must accept with identical evidence except
       * stop, otherwise a timeout/pressure failure could fake success. */
      Handoff control=*handoff;Evidence no_stop=v;no_stop.stop=FALSE;
      gboolean eligible=handoff_take(&control,&old->epoch,&no_stop);
      gboolean taken=handoff_take(handoff,&old->epoch,&v);
      if(p.delivered&&v.stop&&cancelled&&eligible&&!taken&&handoff->consumed&&
         !o->epoch.generation&&!o->count[0]&&!o->count[1]&&!o->count[2]){
        *stop_rejected=TRUE;
        g_print("C545D_HANDOFF_STOP_REJECT,delivered=1,cancelled=1,otherwise_eligible=1,consumed=1,new_owner=0,publication=0\n");
      }
      goto done;
    }
    if(!reserve_output(session,handoff,old,&v))goto done;
    g_print("C545D_HANDOFF_RESERVED,generation=%u,old_preserved=1,publication=0\n",gen);
    if(stop_after_reserve){
      GThread *thread=g_thread_new("stop-reserved-output",stop_reserved_output,session);
      gboolean delivered=GPOINTER_TO_INT(g_thread_join(thread));
      gboolean claimed=c545d_session_claim_graph(session,gen);
      if(delivered&&c545d_session_stopped(session)&&g_cancellable_is_cancelled(session->cancel)&&
         !claimed&&session->state==C545D_SESSION_STOPPED&&session->epoch.generation==gen&&
         !o->epoch.generation&&!o->count[0]&&!o->count[1]&&!o->count[2]){
        *stop_rejected=TRUE;
        g_print("C545D_HANDOFF_RESERVED_STOP,delivered=1,cancelled=1,claim_blocked=1,new_owner=0,publication=0\n");
      }
      goto done;
    }
    if(!c545d_session_claim_graph(session,gen))goto done;
    if(stop_after_claim){
      GThread *thread=g_thread_new("stop-claimed-output",stop_reserved_output,session);
      gboolean delivered=GPOINTER_TO_INT(g_thread_join(thread));
      if(!delivered||!g_cancellable_is_cancelled(session->cancel))goto done;
    }
    /* A claim is not permission to ignore a later Stop. The owner checks
     * before starting the graph; no media calls under the session lock. */
    if(c545d_session_stopped(session)){
      if(stop_after_claim&&session->state==C545D_SESSION_GRAPH_OWNED&&
         session->epoch.generation==gen&&!o->epoch.generation&&
         !o->count[0]&&!o->count[1]&&!o->count[2]&&
         c545d_epoch_request(&session->epoch,C545D_E_OPERATOR)){
        *stop_rejected=TRUE;
        g_print("C545D_HANDOFF_CLAIMED_STOP,delivered=1,cancelled=1,claimed=1,start_blocked=1,publication=0\n");
      }
      goto done;
    }
    if(!c545d_epoch_begin(&o->epoch,gen))goto done;
    g_print("C545D_HANDOFF_OWNER_TAKE,old=%llu,new=%llu,old_admitted=%llu/%llu/%llu,one_use=%u,publication=0\n",
      (unsigned long long)old->epoch.generation,(unsigned long long)o->epoch.generation,
      (unsigned long long)old->epoch.accepted[0],(unsigned long long)old->epoch.accepted[1],
      (unsigned long long)old->epoch.accepted[2],(guint)handoff->consumed);
  }
  o->origin=MIN(run[0],MIN(run[1],run[2]));
  gst_app_src_set_caps(o->src[2],in->caps[2]);
  if((handoff&&c545d_session_stopped(session))||gst_util_get_timestamp()>=deadline||
     gst_element_set_state(o->p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  if(handoff&&c545d_session_stopped(session))goto done;
  for(guint k=0;k<3;k++)if(!push(o,s[k],k,run[k],id[k],gen))goto done;
  for(guint k=0;k<3;k++){gst_sample_unref(s[k]);s[k]=NULL;}
  ok=record_more(in,o,gen);
done:
  for(guint k=0;k<3;k++)if(s[k])gst_sample_unref(s[k]);
  return ok;
}
/* Initial input only: identical bounded common-reference transaction and
 * AU proof used by the legacy CI worker. Retain all qualified startup rows.
 * Never invoke this on the second output or remap the committed batch. */
static gboolean attach_start_proof(Input *in){
  for(guint k=0;k<2;k++){
    in->tr[k]=g_new0(Trace,1);in->au[k]=g_new0(AuTrace,1);
    g_mutex_init(&in->tr[k]->lock);g_mutex_init(&in->au[k]->lock);
    if(!attach(in->tr[k],in->p,k?"vd1":"vd0")||!au_attach(in->au[k],in->p,k?"vp1":"vp0"))return FALSE;
  }
  return TRUE;
}
static void remove_start_proof(Input *in,gboolean release){
  for(guint k=0;k<2;k++){
    Trace *t=in->tr[k];AuTrace *a=in->au[k];
    if(t&&t->token){gst_pad_remove_probe(t->pad,t->token);t->token=0;}
    if(a&&a->token){gst_pad_remove_probe(a->pad,a->token);a->token=0;}
    if(release){
      if(t){if(t->pad)gst_object_unref(t->pad);g_mutex_clear(&t->lock);g_free(t);in->tr[k]=NULL;}
      if(a){if(a->pad)gst_object_unref(a->pad);g_mutex_clear(&a->lock);g_free(a);in->au[k]=NULL;}
    }
  }
}
static gboolean startup_record(Input *in,Output *o){
  StartGate gate;StartBatch batch={0};C545dDrain drain={0};
  GstSegment zero;GstSample *s=NULL;GstBuffer *normalized=NULL;
  guint64 raw_pts[3]={0},first_mapped[3],first_ref[3],audio_pts[START_ROWS];
  guint prefix[3]={0},proofs[2]={0};gint audio_ids[START_ROWS];
  RtResult rc=RT_WAIT;guint track=3;gboolean ok=FALSE;
  gst_segment_init(&zero,GST_FORMAT_TIME);
  start_init(&gate,1,gst_util_get_timestamp());
  while(start_time_ok(&gate,gst_util_get_timestamp())&&live(in,FALSE)){
    for(guint k=0;k<3;k++){
      track=k;s=gst_app_sink_try_pull_sample(in->sink[k],0);if(!s)continue;
      GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
      GstCaps *caps=gst_sample_get_caps(s);guint64 run,ref;gint id;
      rc=RT_BUFFER;
      if(!sample_info(s,&run,&ref,&id)||!caps)goto done;
      if(in->known[k]){
        GstSegment *p=&in->seg[k];rc=RT_SEGMENT;
        if(!gst_caps_is_equal(caps,in->caps[k])||p->start!=seg->start||p->stop!=seg->stop||
           p->base!=seg->base||p->offset!=seg->offset||p->time!=seg->time||run<=in->last[k])goto done;
      }
      if(k==2){
        rc=RT_GAP;
        /* Use the existing bounded startup capacity, not the probe's
         * minimum old-file count. Keep every qualified startup row. */
        if(gate.n[k]>=START_ROWS||id<0||GST_BUFFER_DURATION(b)!=BLOCK||
           (in->known[k]&&id!=in->audio_id+1))goto done;
      }
      rc=normalize_raw(seg,b,&normalized);if(rc!=RT_OK)goto done;
      rc=start_add(&gate,k,1,gst_util_get_timestamp(),&zero,normalized);
      if(k<2&&rc==RT_GAP&&in->known[k]&&
         au_prove(in->tr[k],in->au[k],raw_pts[k],GST_BUFFER_PTS(b),in->dur[k])){
        rc=start_add_checked(&gate,k,1,gst_util_get_timestamp(),&zero,normalized,TRUE);
        if(rc==RT_OK)proofs[k]++;
      }
      gst_clear_buffer(&normalized);if(rc!=RT_OK)goto done;
      if(k==2){audio_ids[gate.n[k]-1]=id;in->audio_id=id;}
      if(!in->known[k]){in->caps[k]=gst_caps_ref(caps);in->seg[k]=*seg;in->known[k]=TRUE;}
      in->last[k]=run;in->dur[k]=GST_BUFFER_DURATION(b);raw_pts[k]=GST_BUFFER_PTS(b);
      gst_sample_unref(s);s=NULL;
    }
    track=3;
    for(guint k=0;k<3;k++){
      prefix[k]=0;
      while(prefix[k]<gate.n[k]&&!GST_CLOCK_TIME_IS_VALID(gate.rows[k][prefix[k]].ref))prefix[k]++;
    }
    /* Independent pre-map reference census: use the original anchor and
     * duration prefix, not the output PTS or inverse of the mapper. */
    for(guint k=0;k<3;k++){
      first_ref[k]=GST_CLOCK_TIME_NONE;
      if(prefix[k]<gate.n[k]){
        guint64 duration=0;
        for(guint i=0;i<prefix[k];i++)duration+=gate.rows[k][i].duration;
        if(duration>gate.rows[k][prefix[k]].ref){rc=RT_RANGE;goto done;}
        first_ref[k]=gate.rows[k][prefix[k]].ref-duration;
      }
    }
    rc=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&in->clock,&batch);
    if(rc==RT_OK)break;
    if(rc!=RT_WAIT)goto done;
    g_usleep(1000);
  }
  if(rc!=RT_OK||!in->clock.ready||batch.n[2]>START_ROWS||
     !c545d_drain_init(&drain,&batch))goto done;
  for(guint k=0;k<3;k++){
    first_mapped[k]=GST_BUFFER_PTS(batch.buf[k][0]);
    guint64 expected;
    if(!rt_translate(in->clock.run_anchor,in->clock.ref_anchor,first_ref[k],&expected)||
       expected!=first_mapped[k])goto done;
    in->refs[k]=in->clock.last_ref[k];in->mapped[k]=in->clock.last_run[k];
  }
  in->audio_ref=in->refs[2];o->origin=drain.origin;
  /* At least one live audio row after the entire retained startup batch. */
  o->audio_target=MAX(50u,batch.n[2]+1u);
  for(guint i=0;i<batch.n[2];i++)audio_pts[i]=GST_BUFFER_PTS(batch.buf[2][i])-o->origin;
  g_print("C545D_HANDOFF_STARTUP,rows=%u/%u/%u,prefix=%u/%u/%u,inferred=%u,au_proofs=%u/%u,publication=0\n",
    batch.n[0],batch.n[1],batch.n[2],prefix[0],prefix[1],prefix[2],batch.inferred,proofs[0],proofs[1]);
  g_print("C545D_HANDOFF_ANCHOR,ref=%" G_GUINT64_FORMAT ",run=%" G_GUINT64_FORMAT ",publication=0\n",
    in->clock.ref_anchor,in->clock.run_anchor);
  g_print("C545D_HANDOFF_MAPPED_START,generation=1,ref0=%" G_GUINT64_FORMAT ",ref1=%" G_GUINT64_FORMAT ",ref2=%" G_GUINT64_FORMAT ",mapped0=%" G_GUINT64_FORMAT ",mapped1=%" G_GUINT64_FORMAT ",mapped2=%" G_GUINT64_FORMAT ",publication=0\n",
    first_ref[0],first_ref[1],first_ref[2],first_mapped[0],first_mapped[1],first_mapped[2]);
  remove_start_proof(in,FALSE);
  gst_app_src_set_caps(o->src[2],in->caps[2]);
  if(gst_element_set_state(o->p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  const guint64 limits[3]={8,8,64},bytes[3]={16777216,16777216,262144};
  guint64 deadline=gst_util_get_timestamp()+8*GST_SECOND;
  while(gst_util_get_timestamp()<deadline&&live(in,FALSE)&&messages(o)&&!o->eos){
    C545dDrainResult dr=c545d_drain_step(&drain,&batch,o->src,limits,bytes);
    for(guint k=0;k<3;k++)while(o->count[k]<drain.cursor[k]){
      guint i=o->count[k]++;
      if(o->epoch.generation&&!c545d_epoch_accept(&o->epoch,1,k))goto done;
      if(k==2)g_print("C545D_HANDOFF_AUDIO,generation=1,row=%u,id=%d,pts_ns=%" G_GUINT64_FORMAT "\n",
        i,audio_ids[i],audio_pts[i]);
      in->map_count[k]++;
    }
    if(dr==C545D_DRAIN_ERROR)goto done;
    if(dr==C545D_DRAIN_DONE){ok=record_more(in,o,1);goto done;}
    g_usleep(1000);
  }
done:
  if(!ok)g_printerr("C545D_HANDOFF_STARTUP_REJECT,track=%u,reason=%u,rows=%u/%u/%u,publication=0\n",
    track,(guint)rc,gate.n[0],gate.n[1],gate.n[2]);
  if(s)gst_sample_unref(s);gst_clear_buffer(&normalized);
  start_batch_clear(&batch);start_clear(&gate);return ok;
}
static gboolean close_output(Input *in,Output *o,guint64 deadline,gboolean hold){
  if(hold)g_print("C545D_HANDOFF_HOLD_ENTRY,levels=%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT ",publication=0\n",gst_app_sink_get_current_level_buffers(in->sink[0]),gst_app_sink_get_current_level_buffers(in->sink[1]),gst_app_sink_get_current_level_buffers(in->sink[2]));
  guint reason=0;
  for(guint k=0;k<3;k++){
    if(gst_app_src_end_of_stream(o->src[k])!=GST_FLOW_OK||
       (o->epoch.generation&&!c545d_epoch_track_eos(&o->epoch,o->epoch.generation,k))){reason=1;goto fail;}
  }
  while(!o->eos){
    if(gst_util_get_timestamp()>=deadline){reason=2;goto fail;}
    if(!live(in,hold)){reason=3;goto fail;}
    if(!messages(o)){reason=4;goto fail;}
    if(!o->eos)g_usleep(1000);
  }
  if(o->opened!=1||o->closed!=1||(o->epoch.generation&&!c545d_epoch_output_eos(&o->epoch,o->epoch.generation))){reason=5;goto fail;}
  for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(o->src[k])||
      gst_app_src_get_current_level_bytes(o->src[k])){reason=6;goto fail;}
  if(gst_element_set_state(o->p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE){reason=7;goto fail;}
  if(gst_element_get_state(o->p,NULL,NULL,100*GST_MSECOND)!=GST_STATE_CHANGE_SUCCESS){reason=8;goto fail;}
  o->null_verified=TRUE;return TRUE;
fail:
  g_printerr("C545D_HANDOFF_CLOSE_REJECT,reason=%u,hold=%u,eos=%u,opened=%u,closed=%u,publication=0\n",reason,(guint)hold,(guint)o->eos,o->opened,o->closed);return FALSE;
}
static gchar *hash_file(const gchar *path){
  GStatBuf st;gchar *data=NULL;gsize n=0;
  if(g_stat(path,&st)||st.st_size<=0||st.st_size>64*1024*1024||
     !g_file_get_contents(path,&data,&n,NULL))return NULL;
  gchar *h=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(const guchar*)data,n);g_free(data);return h;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);Input in={0};Output out[2]={{0}};GstSample *audio=NULL;
  gchar *paths[2]={g_build_filename(argv[1],"old-%010d.mp4",NULL),g_build_filename(argv[1],"new-%010d.mp4",NULL)};
  gchar *old=g_build_filename(argv[1],"old-0000000000.mp4",NULL),*hash=NULL,*after=NULL;
  gboolean ok=FALSE;guint stage=1;gint cut=-1;guint64 cutoff=0,run=0,end_ref[3]={0};
  Handoff handoff={0};gboolean stop_rejected=FALSE;
  gboolean stop_case=!g_strcmp0(g_getenv("C545D_CI_HANDOFF_STOP"),"1");
  gboolean stop_after_reserve=!g_strcmp0(g_getenv("C545D_CI_HANDOFF_STOP_RESERVED"),"1");
  gboolean stop_after_claim=!g_strcmp0(g_getenv("C545D_CI_HANDOFF_STOP_CLAIMED"),"1");
  C545dSession session={0};c545d_session_init(&session);
  in.ntp=!g_strcmp0(g_getenv("C545D_CI_HANDOFF_NTP"),"1");
  if((stop_case+stop_after_reserve+stop_after_claim)>1||((stop_case||stop_after_reserve||stop_after_claim)&&!in.ntp))goto done;
  if(in.ntp&&(!c545d_epoch_begin(&session.epoch,1)||!c545d_session_claim_graph(&session,1)))goto done;
  in.p=build_input();if(!in.p||!prepare(&out[0],paths[0])||!prepare(&out[1],paths[1]))goto done;
  in.bus=gst_element_get_bus(in.p);if(!in.bus)goto done;
  const gchar *names[]={"v0","v1","a"};
  for(guint k=0;k<3;k++){in.sink[k]=GST_APP_SINK(gst_bin_get_by_name(GST_BIN(in.p),names[k]));if(!in.sink[k])goto done;}
  GstElement *w=gst_bin_get_by_name(GST_BIN(in.p),"w"),*t=gst_bin_get_by_name(GST_BIN(in.p),"t");
  if(!w||!t){if(w)gst_object_unref(w);if(t)gst_object_unref(t);goto done;}
  g_object_set(w,"location","rtsp://127.0.0.1:554/stream1",NULL);
  g_object_set(t,"location","rtsp://127.0.0.1:554/stream6",NULL);
  in.rtsp[0]=w;in.rtsp[1]=t;
  if(in.ntp&&(!attach_latch(&in)||!attach_start_proof(&in)))goto done;
  if(gst_element_set_state(in.p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  stage=2;
  if(in.ntp){stage=3;if(!c545d_epoch_begin(&out[0].epoch,1)||!startup_record(&in,&out[0]))goto done;}
  else{
  guint64 deadline=gst_util_get_timestamp()+10*GST_SECOND;
  /* Legacy mechanics-only premeasurement path remains unchanged. */
  while(gst_util_get_timestamp()<deadline&&live(&in,FALSE)){
    for(guint k=0;k<2;k++){GstSample *s=gst_app_sink_try_pull_sample(in.sink[k],0);if(s)gst_sample_unref(s);}
    audio=gst_app_sink_try_pull_sample(in.sink[2],5*GST_MSECOND);
    if(audio){
      guint64 ref;gint id;
      if(sample_info(audio,&run,&ref,&id)&&id>=0&&GST_CLOCK_TIME_IS_VALID(ref)&&
         !GST_BUFFER_FLAG_IS_SET(gst_sample_get_buffer(audio),GST_BUFFER_FLAG_DISCONT))break;
      gst_sample_unref(audio);audio=NULL;
    }
  }
  if(!audio)goto done;
  stage=3;GstSample *first=audio;audio=NULL;
  if(!record(&in,&out[0],1,first,gst_util_get_timestamp()+GST_SECOND,NULL,NULL,FALSE,FALSE,NULL,&session,FALSE,FALSE))goto done;
  }
  stage=4;
  if(in.ntp)for(guint k=0;k<3;k++){
    if(!in.dur[k]||in.refs[k]>=G_MAXUINT64-in.dur[k])goto done;
    end_ref[k]=in.refs[k]+in.dur[k];
  }
  audio=gst_app_sink_try_pull_sample(in.sink[2],40*GST_MSECOND);
  if(!audio||!check(&in,audio,2,&run,&cut)||!map_run(&in,audio,2,&run))goto done;
  gst_sample_unref(audio);audio=NULL;
  cutoff=gst_util_get_timestamp();
  g_print("C545D_HANDOFF_INJECT,id=%d,expected_loss_ms=40\n",cut);
  stage=5;
  if(in.ntp){
    if(!messages(&out[0])||!live(&in,TRUE)||
       !c545d_epoch_request_audio_ownership_loss(&out[0].epoch,1,4,true)||
       !handoff_begin(&handoff,&out[0].epoch,1,in.clock.generation,cutoff,HOLD,end_ref))goto done;
  }
  if(!close_output(&in,&out[0],cutoff+HOLD,TRUE))goto done;
  hash=hash_file(old);
  if(!hash){g_printerr("C545D_HANDOFF_SEAL_REJECT,reason=1,publication=0\n");goto done;}
  if(!live(&in,TRUE)){g_printerr("C545D_HANDOFF_SEAL_REJECT,reason=2,publication=0\n");goto done;}
  if(gst_util_get_timestamp()>=cutoff+HOLD){g_printerr("C545D_HANDOFF_SEAL_REJECT,reason=3,publication=0\n");goto done;}
  g_print("C545D_HANDOFF_OLD_CLOSED,elapsed_us=%" G_GUINT64_FORMAT ",sha256=%s\n",(gst_util_get_timestamp()-cutoff)/GST_USECOND,hash);
  stage=6;
  gboolean recorded=record(&in,&out[1],2,NULL,cutoff+HOLD,in.ntp?&handoff:NULL,&out[0],hash!=NULL,stop_case,&stop_rejected,&session,stop_after_reserve,stop_after_claim);
  if(stop_case||stop_after_reserve||stop_after_claim){
    after=hash_file(old);
    ok=!recorded&&stop_rejected&&after&&!strcmp(hash,after)&&out[0].epoch.output_eos&&
      out[0].null_verified&&out[0].epoch.phase==C545D_E_DRAINING&&!out[1].epoch.generation;
    goto done;
  }
  if(!recorded)goto done;
  stage=7;if(in.ntp&&!c545d_epoch_request(&out[1].epoch,C545D_E_OPERATOR))goto done;
  if(!close_output(&in,&out[1],gst_util_get_timestamp()+5*GST_SECOND,FALSE))goto done;
  after=hash_file(old);ok=after&&!strcmp(hash,after);
  if(in.ntp)ok=ok&&in.clock.ready&&in.clock.generation==1&&in.clock.seen==7&&
    in.map_count[0]==out[0].count[0]+out[1].count[0]&&
    in.map_count[1]==out[0].count[1]+out[1].count[1]&&out[0].count[2]>=out[0].audio_target&&out[0].count[2]<=CATCHUP_MAX_AUDIO&&out[1].count[2]==50&&
    in.map_count[2]==out[0].count[2]+out[1].count[2]+1&&handoff.consumed&&
    out[0].epoch.phase==C545D_E_DRAINING&&out[1].epoch.phase==C545D_E_DRAINING&&
    out[0].epoch.output_eos&&out[1].epoch.output_eos;
done:
  if(in.p){
    gboolean stopped=gst_element_set_state(in.p,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
      gst_element_get_state(in.p,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
    if(!stopped){fprintf(stderr,"C545D_HANDOFF_INPUT_NULL_FAIL\n");fflush(stderr);return 3;}
  }
  if(ok&&stop_after_claim){
    /* No new output ever entered PLAYING; verify NULL before finishing
     * the empty stopped claim, after actual input shutdown above. */
    ok=gst_element_get_state(out[1].p,NULL,NULL,0)==GST_STATE_CHANGE_SUCCESS;
    GstState state=GST_STATE_VOID_PENDING;
    if(ok)ok=gst_element_get_state(out[1].p,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL;
    if(ok)ok=c545d_session_finish_graph(&session,TRUE)&&session.state==C545D_SESSION_STOPPED;
    if(ok)g_print("C545D_HANDOFF_CLAIMED_CLEANUP,empty=1,input_null=1,output_null=1,session_stopped=1,publication=0\n");
  }
  if(ok&&in.ntp){
    for(guint g=0;g<2;g++)for(guint k=0;k<3;k++)
      if(out[g].epoch.accepted[k]!=out[g].count[k])ok=FALSE;
    if(ok&&(stop_case||stop_after_reserve||stop_after_claim))g_print("C545D_HANDOFF_STOP_RESULT,old_audio=%u,new_audio=0,input_null=1,old_hash_unchanged=1,publication=0\n",out[0].count[2]);
    if(ok&&!stop_case&&!stop_after_reserve&&!stop_after_claim)g_print("C545D_HANDOFF_OWNER_RESULT,old_audio=%u,new_audio=%u,old_draining=1,new_output_eos=1,legacy_seal_unused=1,publication=0\n",out[0].count[2],out[1].count[2]);
  }
  remove_start_proof(&in,TRUE);
  if(!detach_latch(&in))ok=FALSE;
  for(guint k=0;k<2;k++)if(in.rtsp[k])gst_object_unref(in.rtsp[k]);
  if(in.ntp)g_print("C545D_HANDOFF_NTP_RESULT,pass=%u,clock_generation=%" G_GUINT64_FORMAT ",mapped=%u/%u/%u,physical_sync_proof=0,publication=0\n",
    (guint)ok,in.clock.generation,in.map_count[0],in.map_count[1],in.map_count[2]);
  g_print("C545D_HANDOFF_RESULT,stage=%u,pass=%u,old_audio=%u,new_audio=%u,input_restarts=0,physical_sync_proof=0,publication=0\n",
    stage,(guint)ok,out[0].count[2],out[1].count[2]);
  if(audio)gst_sample_unref(audio);
  for(guint k=0;k<3;k++){if(in.sink[k])gst_object_unref(in.sink[k]);if(in.caps[k])gst_caps_unref(in.caps[k]);}
  if(in.bus)gst_object_unref(in.bus);if(in.p)gst_object_unref(in.p);
  for(guint k=0;k<2;k++){release_output(&out[k]);g_free(paths[k]);}
  g_free(old);g_free(hash);g_free(after);c545d_session_clear(&session);gst_deinit();return ok?0:3;
}
