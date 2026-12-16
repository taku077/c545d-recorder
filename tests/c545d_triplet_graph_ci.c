/* Local synthetic comparison. The generator supplies the existing graph,
 * SR lookup and exact marker fixture. No RTSP or Windows claims. */
#include "c545d_triplet_commit_ci.h"
enum { OLD_PUSH, PRE, AUDIO_PUSH, LEFT_PUSH, RIGHT_PUSH, BEFORE_COMMIT,
       LEFT_FAIL, RIGHT_FAIL, STOP, EXPIRE, COMPATIBLE, LATE_SR, LATE_STOP, NEXT_ROWS };
/* ADAPTER */
typedef struct {
  guint mode,inside;
  SrState *sr;
  GstAppSrc **src;
  C545dSession *session;
  gint visible[3];
} Race;
static void update(Race *r){
  SrState *s=r->sr;
  g_mutex_lock(&s->lock);
  SrRow report=s->rows[1];report.arrival=300;
  if(r->mode==COMPATIBLE){
    report.tick+=8000;report.ntp+=G_GUINT64_CONSTANT(1)<<32;
  }else report.ntp+=G_GUINT64_CONSTANT(1)<<26;
  s->rows[s->total++]=report;
  g_mutex_unlock(&s->lock);
}
/* Upstream gst_app_src_push_internal logs immediately before the actual
 * queue insertion. Only this test injects a revision on that call stack. */
static void inject(GstDebugCategory *cat,GstDebugLevel level,const gchar *file,
    const gchar *function,gint line,GObject *object,GstDebugMessage *msg,gpointer data){
  Race *r=data;
  if(!object||level!=GST_LEVEL_DEBUG||strcmp(function,"gst_app_src_push_internal")||
     !g_str_has_prefix(gst_debug_message_get(msg),"queueing buffer "))return;
  guint k=r->mode==LEFT_PUSH?0:r->mode==RIGHT_PUSH?1:2;
  if(object!=G_OBJECT(r->src[k]))return;
  if(r->mode==OLD_PUSH||r->mode==COMPATIBLE||(r->mode>=AUDIO_PUSH&&r->mode<=RIGHT_PUSH)){
    r->inside++;update(r);
  }
}
static gboolean health(gpointer data){
  Race *r=data;
  if(r->mode==BEFORE_COMMIT)update(r);
  if(r->mode==STOP)c545d_session_request_stop(r->session,r->session->id);
  if(r->mode==EXPIRE)g_usleep(241000); /* negative only, never extends the deadline */
  return TRUE;
}
static GstPadProbeReturn count_media(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  g_assert_cmpuint(gst_buffer_get_size(b),>,0);
  g_assert(GST_BUFFER_PTS_IS_VALID(b)&&((GST_BUFFER_PTS(b)>0)==(g_atomic_int_get((gint *)data)>0)));
  g_atomic_int_inc((gint *)data);
  return GST_PAD_PROBE_OK;
}
int main(int argc,char **argv){
  if(argc!=3)return 2;
  g_setenv("C545D_CI_INDEPENDENT_SOURCE","1",TRUE);
  gst_init(NULL,NULL);
  guint mode=atoi(argv[1]);
  /* SETUP */
  C545dSession session={0};
  c545d_session_init(&session);
  session.epoch=gate;
  g_assert_true(c545d_session_claim_graph(&session,2));
  Race race={mode,0,states,src,&session,{0}};
  PartialSrWitness keys={0};
  g_assert_true(prefix_sr_capture(&keys,last_committed_raw,clock,held,second_held,&restart_rows));
  for(guint k=0;k<3;k++){
    GstPad *p=gst_element_get_static_pad(GST_ELEMENT(src[k]),"src");
    g_assert(gst_pad_add_probe(p,GST_PAD_PROBE_TYPE_BUFFER,count_media,&race.visible[k],NULL));
    gst_object_unref(p);
  }
  gst_debug_remove_log_function(gst_debug_log_default);
  gst_debug_add_log_function(inject,&race,NULL);
  gst_debug_set_threshold_for_name("appsrc",GST_LEVEL_DEBUG);
  if(mode==PRE)update(&race);
  if(mode==LEFT_FAIL||mode==RIGHT_FAIL)
    g_assert_cmpint(gst_app_src_end_of_stream(src[mode==RIGHT_FAIL]),==,GST_FLOW_OK);
  guint64 stamp=0;
  RtClock before=current;
  if(mode==OLD_PUSH){
    /* The exact old first-row check, followed by its real media push. */
    guint k=2;
    GstBuffer *buf=gst_sample_get_buffer(held[k]);RtResult why;GstFlowReturn flow;
    gboolean postact_checked=TRUE,postact_abort=FALSE,guard_sr_refused=FALSE;
    const char *hold_abort=NULL;
    /* OLD */
    g_assert_cmpint(ar,==,C545D_RT_PUSHED);
    g_assert_true(c545d_epoch_accept(&gate,2,k));
    g_assert(race.inside==1&&current.seen==4&&gate.accepted[k]==1);
    printf("legacy audio accepted=1 revision_inside=1\n");
    goto cleanup;
  }
  C545dEpochReason drain_reason=C545D_E_OPERATOR;
  if(mode==NEXT_ROWS){
    /* Extracted worker block. Input health fixed, journal enabled.
     * Non-journal logging and unexpected exits must not run. */
    C545dSession *owner=&session;
    C545dEpochGate next=gate;
    GstCaps *caps[3];
    for(guint k=0;k<3;k++)caps[k]=gst_sample_get_caps(held[k]);
    struct { guint64 started; } budget={deadline-240*GST_MSECOND},*handoff=&budget;
    gboolean postact_checked=TRUE,natural=TRUE,six_mode=TRUE,first_triplet=FALSE;
    gboolean postact_abort=FALSE,guard_sr_refused=FALSE,guard_expired=FALSE;
    gboolean journal_identity=TRUE,partial_wire=TRUE,rolling_sr=TRUE;
    PartialSrWitness prefix_keys=keys,partial_witness={0};
    PartialSrRow rolling_frontier[3]={0};
    RetainedIdentityJournal identity_journal={0};
    RetainedFirstTiming first_timing[3]={0};
    TripletStatus batch_status=TRIPLET_PENDING;
    guint64 first_us=0,dur[3]={0};
    gint first_audio_id=41;
    const char *hold_abort=NULL,*stop_path=NULL;
    GstBus *ib=NULL;GstElement **sink=NULL;
#define session owner
#define retained_reservation_flush(...) g_assert_not_reached()
#define audio_identity_admitted(...) g_assert_not_reached()
#define video_identity_admitted(...) g_assert_not_reached()
    do {
      /* WORKER */
      g_assert_not_reached();
    }while(0);
#undef session
    g_assert(first_triplet&&!postact_abort&&first_us<240000&&identity_journal.n==3);
    gate=session.epoch;
    for(guint i=0;i<3;i++){
      guint k=(i+2)%3;
      g_assert(!held[k]&&sent[k]==1&&first_timing[k].accepted&&dur[k]);
      g_assert(identity_journal.row[i].k==k&&identity_journal.row[i].id==(i?11:41));
      g_assert(rolling_frontier[k].pts==keys.row[k][1].pts&&partial_witness.row[k][1].ref==keys.row[k][1].ref);
      g_assert(prefix_sr_current(&keys,&postact_proof,attr,reject_rtp,reservation_ids,k,1,second_held[k]));
      RtResult why;GstFlowReturn flow;
      g_assert(c545d_retime_admit(live_clock,k,2,&segs[k],gst_sample_get_buffer(second_held[k]),
        origin,src[k],limits[k],bytes[k],&why,&flow)==C545D_RT_PUSHED);
      g_assert(c545d_epoch_accept(&gate,2,k));
      sent[k]++;gst_sample_unref(second_held[k]);second_held[k]=NULL;
    }
    guint64 elapsed=(gst_util_get_timestamp()-budget.started)/GST_USECOND;
    g_assert(elapsed<240000);
    printf("batch_us=%llu six_us=%llu\n",(unsigned long long)first_us,(unsigned long long)elapsed);
    goto seal;
  }
  TripletStatus status=triplet_commit(&session,live_clock,segs,held,origin,src,
    limits,bytes,deadline,&keys,&postact_proof,attr,reject_rtp,reservation_ids,health,&race,&stamp);
  gate=session.epoch;
  printf("mode=%u status=%d inside=%u accepted=%llu/%llu/%llu mask=%u\n",
    mode,status,race.inside,(unsigned long long)gate.accepted[0],
    (unsigned long long)gate.accepted[1],(unsigned long long)gate.accepted[2],current.seen);
  g_assert(race.inside==(guint)(mode==COMPATIBLE||(mode>=AUDIO_PUSH&&mode<=RIGHT_PUSH)));
  if(mode<COMPATIBLE){
    TripletStatus expected=mode==EXPIRE?TRIPLET_TIMEOUT:mode==STOP?TRIPLET_STOP:
      mode==LEFT_FAIL||mode==RIGHT_FAIL?TRIPLET_FLOW:TRIPLET_SR;
    g_assert_cmpint(status,==,expected);
    g_assert(!memcmp(&current,&before,sizeof current));
    for(guint k=0;k<3;k++)g_assert(!gate.accepted[k]&&held[k]&&second_held[k]);
    goto cleanup;
  }
  g_assert(status==TRIPLET_COMMITTED&&stamp<deadline&&current.seen==7);
  if(mode==LATE_SR){
    update(&race);
    g_assert(!prefix_sr_current(&keys,&postact_proof,attr,reject_rtp,reservation_ids,2,1,second_held[2]));
    drain_reason=C545D_E_DOMAIN;
  }else if(mode==LATE_STOP){
    g_assert_true(c545d_session_request_stop(&session,session.id));
    g_assert_true(c545d_session_stopped(&session));
  }
  for(guint k=0;k<3;k++){
    g_assert_cmpuint(gate.accepted[k],==,1);
    gst_sample_unref(held[k]);held[k]=NULL;sent[k]=1;
  }
seal:;
  /* DRAIN */
  for(guint k=0;k<3;k++)g_assert_cmpint(race.visible[k],==,sent[k]);
  goto finish;
done:
drain:
  g_error("legacy first row did not reach push");
cleanup:
  g_assert(gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE);
  GstState actual;
  g_assert(gst_element_get_state(out,&actual,NULL,GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&actual==GST_STATE_NULL);
  for(guint k=0;k<3;k++){
    if(mode!=OLD_PUSH)g_assert(!race.visible[k]);
    g_assert(!gst_app_src_get_current_level_buffers(src[k])&&!gst_app_src_get_current_level_bytes(src[k]));
    gst_sample_unref(held[k]);gst_sample_unref(second_held[k]);gst_object_unref(src[k]);
  }
  g_assert(restart_rows.n==1&&!restart_rows.retired);
  retained_audio_clear(&restart_rows);
finish:
  gst_debug_remove_log_function(inject);
  gst_object_unref(bus);gst_object_unref(out);
  c545d_session_clear(&session);
  gst_deinit();
  return 0;
}
