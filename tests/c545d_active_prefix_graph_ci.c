/* Local/Ubuntu synthetic real-output comparison; uses existing SR observers,
 * first-triplet adapter and second-prefix adapter without substituting mocks. */
#include "c545d_triplet_commit_ci.h"
#include "c545d_active_prefix_gate_ci.h"
enum { NORMAL, CONFLICT, COMPATIBLE, STOP, EXPIRE, FLOW };
typedef struct {
  guint mode, track, hit;
  gboolean armed;
  SrState *sr;
  GstAppSrc **src;
  C545dSession *session;
  gint visible[3];
} Race;
static void inject(GstDebugCategory *cat,GstDebugLevel level,const gchar *file,
    const gchar *function,gint line,GObject *object,GstDebugMessage *msg,gpointer data){
  Race *r=data;
  if(!r->armed||!object||object!=G_OBJECT(r->src[r->track])||
     level!=GST_LEVEL_DEBUG||strcmp(function,"gst_app_src_push_internal")||
     !g_str_has_prefix(gst_debug_message_get(msg),"queueing buffer "))return;
  r->hit++;
  if(r->mode==CONFLICT||r->mode==COMPATIBLE){
    SrState *s=r->sr;
    g_mutex_lock(&s->lock);
    SrRow report=s->rows[1];report.arrival=300;
    if(r->mode==COMPATIBLE){report.tick+=8000;report.ntp+=G_GUINT64_CONSTANT(1)<<32;}
    else report.ntp+=G_GUINT64_CONSTANT(1)<<26;
    s->rows[s->total++]=report;
    g_mutex_unlock(&s->lock);
  }
}
static gboolean health(gpointer data){
  Race *r=data;
  if(r->armed&&r->mode==STOP)c545d_session_request_stop(r->session,r->session->id);
  if(r->armed&&r->mode==EXPIRE)g_usleep(241000);
  return TRUE;
}
static GstPadProbeReturn visible(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  g_assert(b&&gst_buffer_get_size(b)>0&&GST_BUFFER_PTS_IS_VALID(b));
  g_atomic_int_inc((gint*)data);return GST_PAD_PROBE_OK;
}
int main(int argc,char **argv){
  if(argc!=5)return 2;
  g_setenv("C545D_CI_INDEPENDENT_SOURCE","1",TRUE);
  gst_init(NULL,NULL);
  guint mode=atoi(argv[1]),cut=atoi(argv[2]),legacy=atoi(argv[3]);
  g_assert(mode<=FLOW&&cut>=3&&cut<=5&&(!legacy||mode==CONFLICT));
  /* SETUP */
  C545dSession session={0};
  c545d_session_init(&session);session.epoch=gate;
  g_assert(c545d_session_claim_graph(&session,2));
  PartialSrWitness keys={0};
  g_assert(prefix_sr_capture(&keys,last_committed_raw,clock,held,second_held,&restart_rows));
  Race race={mode,(cut+2)%3,0,FALSE,states,src,&session,{0}};
  C545dPrefixProbe *probes[3]={NULL};
  C545dPrefixKey first[3]={{0}};
  for(guint k=0;k<3;k++){
    gst_app_src_set_max_buffers(src[k],limits[k]);gst_app_src_set_max_bytes(src[k],bytes[k]);
    GstPad *p=gst_element_get_static_pad(GST_ELEMENT(src[k]),"src");
    g_assert(gst_pad_add_probe(p,GST_PAD_PROBE_TYPE_BUFFER,visible,&race.visible[k],NULL));
    gst_object_unref(p);
  }
  gst_debug_remove_log_function(gst_debug_log_default);
  gst_debug_add_log_function(inject,&race,NULL);
  gst_debug_set_threshold_for_name("appsrc",GST_LEVEL_DEBUG);
  guint64 stamp=0;
  g_assert(triplet_commit(&session,live_clock,segs,held,origin,src,limits,bytes,
      deadline,&keys,&postact_proof,attr,reject_rtp,reservation_ids,health,&race,&stamp)==TRIPLET_COMMITTED);
  for(guint k=0;k<3;k++){
    GstBuffer *b=gst_sample_get_buffer(held[k]);
    first[k]=(C545dPrefixKey){live_clock->last_run[k]-origin,GST_BUFFER_DURATION(b),gst_buffer_get_size(b)};
    sent[k]=1;gst_sample_unref(held[k]);held[k]=NULL;
  }
  guint accepted=3;gboolean denied=FALSE;
  for(guint n=3;n<=cut;n++){
    guint k=(n+2)%3;
    GstSample *sample=second_held[k];
    g_assert(prefix_sr_current(&keys,&postact_proof,attr,reject_rtp,reservation_ids,k,1,sample));
    RtClock before=current;C545dEpochGate previous=session.epoch;
    RtResult why;GstFlowReturn flow;gboolean refused=FALSE;
    if(n==cut){race.armed=TRUE;if(mode==FLOW)g_assert(gst_app_src_end_of_stream(src[k])==GST_FLOW_OK);}
    C545dRtAdmission ar;
    if(legacy){
      ar=c545d_retime_admit(live_clock,k,2,&segs[k],gst_sample_get_buffer(sample),origin,src[k],limits[k],bytes[k],&why,&flow);
      if(ar==C545D_RT_PUSHED)g_assert(c545d_epoch_accept(&session.epoch,2,k));
    }else ar=active_prefix_admit(&probes[k],&session,live_clock,k,&segs[k],sample,origin,src[k],
      limits[k],bytes[k],first[k],deadline,&keys,&postact_proof,attr,reject_rtp,reservation_ids,
      health,&race,&why,&flow,&refused);
    race.armed=FALSE;
    gboolean reject=n==cut&&!legacy&&(mode==CONFLICT||mode==STOP||mode==EXPIRE||mode==FLOW);
    if(reject){
      denied=TRUE;
      g_assert(ar==(mode==EXPIRE?C545D_RT_WAIT_EXPIRED:mode==FLOW?C545D_RT_FLOW_ERROR:C545D_RT_REJECT));
      g_assert(!memcmp(&before,&current,sizeof current)&&!memcmp(&previous,&session.epoch,sizeof previous));
      g_assert(refused==(mode==CONFLICT));
      g_assert(second_held[k]==sample);
      break;
    }
    g_assert(ar==C545D_RT_PUSHED);sent[k]++;accepted++;
    gst_sample_unref(second_held[k]);second_held[k]=NULL;
  }
  if(mode!=EXPIRE)g_assert(gst_util_get_timestamp()<deadline);
  g_assert(race.hit==(guint)(mode!=FLOW));
  gate=session.epoch;
  guint released=0;
  for(guint k=0;k<3;k++){if(second_held[k]){gst_sample_unref(second_held[k]);released++;}}
  g_assert(released+accepted==6&&restart_rows.n==1&&!restart_rows.retired);
  retained_audio_clear(&restart_rows);
  g_assert(c545d_epoch_request(&gate,mode==STOP?C545D_E_OPERATOR:C545D_E_DOMAIN));
  for(guint k=0;k<3;k++){
    if(mode!=FLOW||k!=race.track)g_assert(gst_app_src_end_of_stream(src[k])==GST_FLOW_OK);
    g_assert(c545d_epoch_track_eos(&gate,2,k));
  }
  /* EOS AUDIT */
  for(guint k=0;k<3;k++){
    g_assert_cmpint(race.visible[k],==,sent[k]);
    g_assert(active_prefix_drained(probes[k]));
    if(probes[k])active_prefix_unref(probes[k]);
  }
  printf("mode=%u cut=%u legacy=%u injected=%u denied=%u accepted=%u rows=%llu/%llu/%llu eos=%u null=1\n",
    mode,cut,legacy,race.hit,denied,accepted,(unsigned long long)sent[0],(unsigned long long)sent[1],
    (unsigned long long)sent[2],gate.eos_mask);
  gst_debug_remove_log_function(inject);
  gst_object_unref(bus);gst_object_unref(out);
  c545d_session_clear(&session);gst_deinit();return 0;
}
