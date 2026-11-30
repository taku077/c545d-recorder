/* CI-only actual loopback RTSP startup -> mapped MP4 candidate.
 * Trust flag applies ONLY to the owned synthetic shared-clock truth server.
 * Only exact RTP+parsed AU evidence may override a startup PTS gap.
 * Synthetic barcode is independent CI oracle, not part of the admission decision.
 * No fabricated references or relaxation of post-anchor missing references.
 * One serialized producer. Drain ordering is per track: active input for a
 * track is allowed only after every startup row of THAT track is admitted.
 * Common origin is fixed and the clock's last_ref/last_run are per track.
 * Short output; actual hour rollover not qualified. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_native_start_drain_ci.h"
#include "c545d_native_retime_admission_ci.h"
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include "c545d_native_au_proof_ci.h"
typedef struct {
  guint seen,prefix,post,conflict,duplicate,missing,first_ref;
  guint64 max_gap,last,duration,first_wait;
  gboolean anchored;
} Audit;
static void observe(Audit *a,GstBuffer *b,guint64 elapsed){
  NtpAudit n;RtResult rc=audit_ntp(b,&n);
  guint64 pts=GST_BUFFER_PTS(b);
  if(a->seen&&pts>a->last)a->max_gap=MAX(a->max_gap,rt_distance(pts-a->last,a->duration));
  a->last=pts;a->duration=GST_BUFFER_DURATION(b);a->seen++;
  if(n.count>1)a->duplicate++;
  if(rc!=RT_OK)a->conflict++;
  if(!n.count){a->missing++;if(a->anchored)a->post++;else a->prefix++;}
  if(rc==RT_OK&&n.count&&!a->anchored){a->anchored=TRUE;a->first_ref=a->seen;a->first_wait=elapsed;}
}
static gboolean same_segment(const GstSegment *a,const GstSegment *b){
  return a->format==b->format&&a->rate==b->rate&&a->applied_rate==b->applied_rate&&
    a->start==b->start&&a->stop==b->stop&&a->base==b->base&&a->offset==b->offset&&a->time==b->time;
}
static gboolean check_caps(GstCaps *caps,guint k){
  if(!caps||!gst_caps_is_fixed(caps)||gst_caps_get_size(caps)!=1)return FALSE;
  const GstStructure *s=gst_caps_get_structure(caps,0);gint x=0,y=0;
  if(k<2)return gst_structure_has_name(s,"video/x-raw")&&
    !g_strcmp0(gst_structure_get_string(s,"format"),"I420")&&
    gst_structure_get_int(s,"width",&x)&&gst_structure_get_int(s,"height",&y)&&x==1280&&y==720;
  return gst_structure_has_name(s,"audio/x-raw")&&!g_strcmp0(gst_structure_get_string(s,"format"),"S16LE")&&
    !g_strcmp0(gst_structure_get_string(s,"layout"),"interleaved")&&
    gst_structure_get_int(s,"rate",&x)&&gst_structure_get_int(s,"channels",&y)&&x==8000&&y==1;
}
static void checkpoint(const gchar *phase){fprintf(stderr,"C545D_NATIVE_LIVE_CHECKPOINT,%s\n",phase);fflush(stderr);}
static gboolean run(const gchar *path,gboolean fault_mode){
  checkpoint("construct_begin");
  GstElement *in=build_input(),*out=build_output(),*w=NULL,*t=NULL,*mux=NULL,*sink[3]={0},*elem[3]={0};
  GstAppSrc *src[3]={0};GstBus *ib=NULL,*ob=NULL;GstMessage *msg=NULL;
  GstSample *sample=NULL;GstBuffer *normalized=NULL;
  GstCaps *caps[3]={0};GstSegment segs[3],zero;gboolean have[3]={0};
  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};
  const gchar *names[3]={"v0","v1","a"},*outputs[3]={"o0","o1","o2"};
  const guint64 limits[3]={8,8,8},bytes[3]={16*1024*1024,16*1024*1024,256*1024};
  guint stage=1,track=3,reason=RT_OK,sent[3]={0},startup[3]={0},inferred=0;
  gboolean ok=FALSE,active=FALSE,gate_started=FALSE,started_output=FALSE,eos[3]={0};
  guint64 progress_at=0,last_sample[3]={0};gboolean announced_drain=FALSE,armed=FALSE;
  guint fault=0,discarded=0;
  const guint extra[3]={30,30,50};
  guint64 first=0,wall=gst_util_get_timestamp(),full_since[3]={0};
  GstSample *pending[3]={0};
  Trace *tr=g_new0(Trace,2);AuTrace *au=g_new0(AuTrace,2);
  Decoded prev[2]={{0}};gboolean prior[2]={0};guint proven[2]={0},attempted[2]={0},disagree[2]={0};
  for(guint k=0;k<2;k++){g_mutex_init(&tr[k].lock);g_mutex_init(&au[k].lock);}
  gst_segment_init(&zero,GST_FORMAT_TIME);
  checkpoint("construct_end");if(!in||!out)goto done;
  w=gst_bin_get_by_name(GST_BIN(in),"w");t=gst_bin_get_by_name(GST_BIN(in),"t");mux=gst_bin_get_by_name(GST_BIN(out),"mux");
  if(!w||!t||!mux)goto done;
  g_object_set(w,"location","rtsp://127.0.0.1:554/stream1",NULL);
  g_object_set(t,"location","rtsp://127.0.0.1:554/stream6",NULL);
  g_object_set(mux,"location",path,NULL);
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);elem[k]=gst_bin_get_by_name(GST_BIN(out),outputs[k]);
    if(!sink[k]||!elem[k])goto done;src[k]=GST_APP_SRC(elem[k]);
  }
  if(!attach(&tr[0],in,"vd0")||!attach(&tr[1],in,"vd1")||!au_attach(&au[0],in,"vp0")||!au_attach(&au[1],in,"vp1"))goto done;
  ib=gst_element_get_bus(in);ob=gst_element_get_bus(out);
  stage=2;checkpoint("input_play_begin");if(!ib||!ob||gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;checkpoint("input_play_end");
  while(gst_util_get_timestamp()-wall<30*GST_SECOND){
    guint64 now=gst_util_get_timestamp();gboolean progress=FALSE;
    msg=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg){
      if(!fault_mode||!armed||drain.bytes)goto done;
      fault=GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR?1:2;
      gst_message_unref(msg);msg=NULL;
    }
    if(fault_mode&&armed&&!fault){
      for(guint k=0;k<3;k++){
        if(gst_app_sink_is_eos(GST_APP_SINK(sink[k]))){fault=3;break;}
        if(last_sample[k]&&now-last_sample[k]>3*GST_SECOND){fault=4;break;}
      }
    }
    if(fault){
      checkpoint("fault_detected");
      /* Stop admission at the observed fault boundary. Preserve ALL already
       * admitted rows, explicitly count unadmitted pending samples. Input
       * queues are not drained and their lost media is not claimed recovered. */
      for(guint k=0;k<3;k++){
        if(pending[k]){gst_sample_unref(pending[k]);pending[k]=NULL;discarded++;}
        if(gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK)goto done;
        eos[k]=TRUE;
      }
      break;
    }
    msg=gst_bus_pop_filtered(ob,GST_MESSAGE_ERROR);if(msg)goto done;
    if(active&&started_output&&drain.bytes){
      stage=5;
      guint before[3]={drain.cursor[0],drain.cursor[1],drain.cursor[2]};
      C545dDrainResult dr=c545d_drain_step(&drain,&batch,src,limits,bytes);
      if(dr==C545D_DRAIN_ERROR)goto done;
      for(guint k=0;k<3;k++){
        guint advanced=drain.cursor[k]-before[k];
        sent[k]+=advanced;
        if(advanced)progress=TRUE;
      }
      if(dr==C545D_DRAIN_DONE&&!announced_drain){announced_drain=TRUE;checkpoint("startup_drained");}
    }
    for(guint k=0;k<3;k++){
      track=k;
      if(active){
        if(drain.cursor[k]!=startup[k]||eos[k])continue;
        if(!fault_mode&&sent[k]>=startup[k]+extra[k]){
          if(gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK)goto done;
          eos[k]=TRUE;progress=TRUE;continue;
        }
      }
      if(!pending[k]){
        sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),5*GST_MSECOND);
        if(!sample)continue;
        GstBuffer *b=gst_sample_get_buffer(sample);GstCaps *cap=gst_sample_get_caps(sample);
        const GstSegment *seg=gst_sample_get_segment(sample);
        if(!b||!seg||!check_caps(cap,k)||(caps[k]&&!gst_caps_is_equal(caps[k],cap))||
           (have[k]&&!same_segment(&segs[k],seg))){stage=3;reason=RT_SEGMENT;goto done;}
        if(!caps[k])caps[k]=gst_caps_ref(cap);
        if(!have[k]){segs[k]=*seg;have[k]=TRUE;}
        if(!gate_started){first=gst_util_get_timestamp();start_init(&gate,1,first);gate_started=TRUE;}
        last_sample[k]=gst_util_get_timestamp();
        observe(&a[k],b,last_sample[k]-first);
        pending[k]=sample;sample=NULL;
      }
      GstBuffer *b=gst_sample_get_buffer(pending[k]);
      if(!active){
        stage=3;reason=normalize_raw(&segs[k],b,&normalized);
        if(reason!=RT_OK)goto done;
        reason=start_add(&gate,k,1,gst_util_get_timestamp(),&zero,normalized);
        if(k<2){
          Decoded cur={GST_BUFFER_PTS(b),GST_BUFFER_DURATION(b),0,FALSE};
          cur.valid=barcode(pending[k],k,&cur.id);
          if(reason==RT_GAP&&prior[k]){
            attempted[k]++;
            gboolean evidence=au_prove(&tr[k],&au[k],prev[k].pts,cur.pts,prev[k].dur);
            gboolean oracle=prev[k].valid&&cur.valid&&cur.id==prev[k].id+1;
            if(evidence!=oracle)disagree[k]++;
            if(evidence){
              reason=start_add_checked(&gate,k,1,gst_util_get_timestamp(),&zero,normalized,TRUE);
              if(reason==RT_OK)proven[k]++;
            }
          }
          if(reason==RT_OK){prev[k]=cur;prior[k]=TRUE;}
        }
        gst_clear_buffer(&normalized);
        if(reason!=RT_OK)goto done;
      }else{
        stage=6;RtResult why;GstFlowReturn flow;
        C545dRtAdmission ar=c545d_retime_admit(&clock,k,1,&segs[k],b,drain.origin,src[k],limits[k],bytes[k],&why,&flow);
        reason=why;
        if(ar==C545D_RT_FULL){
          if(!full_since[k])full_since[k]=now;
          if(now-full_since[k]>3*GST_SECOND)goto done;
          continue;
        }
        if(ar!=C545D_RT_PUSHED)goto done;
        full_since[k]=0;sent[k]++;
      }
      gst_sample_unref(pending[k]);pending[k]=NULL;progress=TRUE;
    }
    if(!active&&gate_started){
      stage=4;track=3;
      reason=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);
      if(reason==RT_OK){
        inferred=batch.inferred;
        for(guint k=0;k<3;k++)startup[k]=batch.n[k];
        if(!c545d_drain_init(&drain,&batch))goto done;
        gst_app_src_set_caps(src[2],caps[2]);
        checkpoint("output_play_begin");if(gst_element_set_state(out,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;checkpoint("output_play_end");
        active=TRUE;started_output=TRUE;progress_at=gst_util_get_timestamp();
        fprintf(stderr,"C545D_NATIVE_LIVE_STARTUP,rows=%u/%u/%u,bytes=%llu\n",startup[0],startup[1],startup[2],(unsigned long long)drain.bytes);fflush(stderr);
      }else if(reason!=RT_WAIT)goto done;
    }
    if(fault_mode&&active&&!drain.bytes&&!armed&&sent[0]>=startup[0]+extra[0]&&
       sent[1]>=startup[1]+extra[1]&&sent[2]>=startup[2]+extra[2]){
      armed=TRUE;checkpoint("fault_armed");
    }
    if(active&&!drain.bytes&&eos[0]&&eos[1]&&eos[2])break;
    if(progress){if(active)progress_at=gst_util_get_timestamp();}
    else{
      if(active&&gst_util_get_timestamp()-progress_at>5*GST_SECOND){
        stage=drain.bytes?5:6;reason=RT_WAIT;checkpoint("no_progress");goto done;
      }
      g_usleep(1000);
    }
  }
  track=3;
  if(!active||drain.bytes||!eos[0]||!eos[1]||!eos[2]||(fault_mode&&!fault)){
    stage=active?(drain.bytes?5:6):4;reason=RT_WAIT;goto done;
  }
  stage=7;
  checkpoint("input_stop_begin");if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;checkpoint("input_stop_end");
  checkpoint("output_eos_wait_begin");msg=gst_bus_timed_pop_filtered(ob,15*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);checkpoint("output_eos_wait_end");
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  stage=8;ok=TRUE;
  for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(src[k])||gst_app_src_get_current_level_bytes(src[k]))ok=FALSE;
done:
  fprintf(stderr,"C545D_NATIVE_FAULT_RESULT,mode=%u,armed=%u,detected=%u,pending_discarded=%u,output_eos=%u\n",fault_mode?1u:0u,armed?1u:0u,fault,discarded,ok?1u:0u);fflush(stderr);
  fprintf(stderr,"C545D_NATIVE_LIVE_EXIT,stage=%u,track=%u,reason=%u,active=%u\n",stage,track,reason,active?1u:0u);fflush(stderr);
  for(guint k=0;k<3;k++){
    fprintf(stderr,"C545D_NATIVE_LIVE_QUEUE,track=%u,startup=%u,cursor=%u,sent=%u,eos=%u,level=%llu,bytes=%llu,pending=%u\n",
      k,startup[k],drain.cursor[k],sent[k],eos[k]?1u:0u,
      (unsigned long long)(src[k]?gst_app_src_get_current_level_buffers(src[k]):0),
      (unsigned long long)(src[k]?gst_app_src_get_current_level_bytes(src[k]):0),pending[k]?1u:0u);
  }
  fflush(stderr);
  checkpoint("cleanup_input_begin");if(in)gst_element_set_state(in,GST_STATE_NULL);checkpoint("cleanup_input_end");
  checkpoint("cleanup_output_begin");if(out)gst_element_set_state(out,GST_STATE_NULL);checkpoint("cleanup_output_end");
  printf("C545D_NATIVE_START_PROOF,left=%u,right=%u,trace_bad=%u,trace_overflow=%u\n",proven[0],proven[1],tr[0].bad+tr[1].bad,tr[0].overflow+tr[1].overflow);
  for(guint k=0;k<2;k++){
    fprintf(stderr,"C545D_NATIVE_AU_RUNTIME,track=%u,attempts=%u,accepted=%u,oracle_disagree=%u,au_invalid=%u,au_overflow=%u\n",
      k,attempted[k],proven[k],disagree[k],au[k].invalid,au[k].overflow);
    if(au[k].token)gst_pad_remove_probe(au[k].pad,au[k].token);
    if(au[k].pad)gst_object_unref(au[k].pad);
    if(tr[k].token)gst_pad_remove_probe(tr[k].pad,tr[k].token);
    if(tr[k].pad)gst_object_unref(tr[k].pad);
    g_mutex_clear(&au[k].lock);g_mutex_clear(&tr[k].lock);
  }g_free(au);g_free(tr);fflush(stderr);
  for(guint k=0;k<3;k++){
    printf("C545D_NATIVE_LIVE_TRACK,track=%u,seen=%u,prefix_missing=%u,post_missing=%u,conflict=%u,duplicate=%u,first_ref=%u,wait_ns=%llu,max_gap_ns=%llu,startup=%u,sent=%u\n",
      k,a[k].seen,a[k].prefix,a[k].post,a[k].conflict,a[k].duplicate,a[k].first_ref,
      (unsigned long long)a[k].first_wait,(unsigned long long)a[k].max_gap,startup[k],sent[k]);
    if(pending[k])gst_sample_unref(pending[k]);if(caps[k])gst_caps_unref(caps[k]);
    if(sink[k])gst_object_unref(sink[k]);if(elem[k])gst_object_unref(elem[k]);
  }
  if(sample)gst_sample_unref(sample);gst_clear_buffer(&normalized);start_batch_clear(&batch);start_clear(&gate);
  if(msg)gst_message_unref(msg);if(ib)gst_object_unref(ib);if(ob)gst_object_unref(ob);
  if(w)gst_object_unref(w);if(t)gst_object_unref(t);if(mux)gst_object_unref(mux);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);
  printf("C545D_NATIVE_LIVE_RESULT,stage=%u,track=%u,reason=%u,activated=%u,inferred=%u,eos=%u,pass=%u\n",
    stage,track,reason,active?1u:0u,inferred,ok?1u:0u,ok?1u:0u);
  return ok;
}
int main(int argc,char **argv){
  if(argc!=3||(g_strcmp0(argv[2],"fault")&&g_strcmp0(argv[2],"normal"))||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");if(!proof_selftest()||!au_proof_selftest()){gst_deinit();return 4;}
  fprintf(stderr,"C545D_NATIVE_AU_SELFTEST_PASS,negative=11,wrap=1\n");fflush(stderr);
  puts("C545D_NATIVE_START_PROOF_SELFTEST_PASS,negative=9,wrap=1");gboolean ok=run(argv[1],!g_strcmp0(argv[2],"fault"));checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");if(!ok)return 3;
  puts("C545D_NATIVE_FAULT_MP4_CANDIDATE_PASS,tracks=3,rtsp=1,eos=1,real_camera=0,production_integrated=0");
  return 0;
}
