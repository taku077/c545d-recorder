"""CI-only checkout instrumentation, never a product patch.
No admission, clock or buffer mutation. Exact anchors fail closed.
Run only in the dedicated hosted loopback job.
"""
import os
from pathlib import Path
import json

EDITS = json.loads("[[\"tests/c545d_native_sr_latch_shared_ci.h\",\"static gboolean latch_vcl(GstPad *pad,GstBuffer *b){\",\"/* Read-only diagnostic in the isolated hosted fixture. Exact PTS match\\n * is a candidate join, not proof of AU identity; print all matching rows. */\\nstatic void gap_packet_trace(Attr *a,guint track,guint side,guint64 pts){\\n  guint hits=0;\\n  g_mutex_lock(&a->lock);\\n  guint64 begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;\\n  for(guint64 i=begin;i<a->total;i++){\\n    AttrRow *r=&a->rows[i%ATTR_CAP];\\n    if(r->pts!=pts)continue;\\n    hits++;\\n    fprintf(stderr,\\\"C545D_GAP_RTP,track=%u,side=%u,row=%llu,ssrc=%u,tick=%u,seq=%u,marker=%u,valid=%u,pts=%llu,ref=%llu,sr_version=%llu,session=%u\\\\n\\\",\\n      track,side,(unsigned long long)i,r->ssrc,r->tick,(guint)r->seq,\\n      (guint)r->marker,(guint)r->valid,(unsigned long long)r->pts,\\n      (unsigned long long)r->ref,(unsigned long long)r->version,r->session);\\n  }\\n  fprintf(stderr,\\\"C545D_GAP_RTP_CENSUS,track=%u,side=%u,pts=%llu,rows=%u,ring_begin=%llu,ring_total=%llu\\\\n\\\",\\n    track,side,(unsigned long long)pts,hits,(unsigned long long)begin,(unsigned long long)a->total);\\n  g_mutex_unlock(&a->lock);\\n}\\nstatic gboolean latch_vcl(GstPad *pad,GstBuffer *b){\"],[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};\",\"  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};\\n  guint64 gap_prev_pts[3]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};\\n  guint gap_prev_id[3]={0};gboolean gap_prev_id_valid[3]={FALSE};\"],[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"            gap_stop=TRUE;gap_drain_at=gst_util_get_timestamp();\",\"            /* Before the rejected input or prior clock state is released. */\\n            guint64 ref=GST_CLOCK_TIME_NONE,translated=GST_CLOCK_TIME_NONE;\\n            gpointer gi=NULL;GstMeta *gm;\\n            while((gm=gst_buffer_iterate_meta_filtered(b,&gi,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){\\n              GstReferenceTimestampMeta *gr=(GstReferenceTimestampMeta*)gm;\\n              if(is_ntp_meta(gr)){ref=gr->timestamp;break;}\\n            }\\n            gboolean translated_ok=rt_translate(clock.run_anchor,clock.ref_anchor,ref,&translated);\\n            guint id=0;gboolean id_valid=k<2&&barcode(pending[k],k,&id);\\n            guint64 raw=GST_BUFFER_PTS(b),running=gst_segment_to_running_time(&segs[k],GST_FORMAT_TIME,raw);\\n            fprintf(stderr,\\\"C545D_GAP_CLOCK,generation=%llu,track=%u,injected=%u,prev_id_valid=%u,prev_id=%u,id_valid=%u,id=%u,prev_pts=%llu,pts=%llu,prev_ref=%llu,ref=%llu,prev_run=%llu,input_run=%llu,mapped_run=%llu,mapped_valid=%u,ref_anchor=%llu,run_anchor=%llu,refs=%u,flags=%u\\\\n\\\",\\n              (unsigned long long)generation,k,(guint)domain_injected,(guint)gap_prev_id_valid[k],gap_prev_id[k],(guint)id_valid,id,\\n              (unsigned long long)gap_prev_pts[k],(unsigned long long)raw,(unsigned long long)clock.last_ref[k],\\n              (unsigned long long)ref,(unsigned long long)clock.last_run[k],(unsigned long long)running,\\n              (unsigned long long)translated,(guint)translated_ok,(unsigned long long)clock.ref_anchor,\\n              (unsigned long long)clock.run_anchor,n.count,(guint)GST_BUFFER_FLAGS(b));\\n            if(k<2){\\n              if(GST_CLOCK_TIME_IS_VALID(gap_prev_pts[k]))gap_packet_trace(&attr[k],k,0,gap_prev_pts[k]);\\n              gap_packet_trace(&attr[k],k,1,raw);\\n            }\\n            fflush(stderr);\\n            gap_stop=TRUE;gap_drain_at=gst_util_get_timestamp();\"],[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"        }else video_identity_admitted(b,caps[k],k,generation,sent[k],1,last_pts[k]);\\n        if(healthy_fresh_enabled&&!healthy_fresh_done&&!stall_injected&&!drain.bytes&&sent[k]>startup[k]+2)\\n          healthy_fresh_observe(&healthy_fresh_gate,&healthy_fresh_done,generation,k,b,&segs[k]);\\n        full_since[k]=0;sent[k]++;\",\"        }else video_identity_admitted(b,caps[k],k,generation,sent[k],1,last_pts[k]);\\n        gap_prev_pts[k]=GST_BUFFER_PTS(b);\\n        gap_prev_id_valid[k]=k<2&&barcode(pending[k],k,&gap_prev_id[k]);\\n        if(healthy_fresh_enabled&&!healthy_fresh_done&&!stall_injected&&!drain.bytes&&sent[k]>startup[k]+2)\\n          healthy_fresh_observe(&healthy_fresh_gate,&healthy_fresh_done,generation,k,b,&segs[k]);\\n        full_since[k]=0;sent[k]++;\"],[\"tests/c545d_native_hour_source_ci.h\",\"  /* No per-packet log during the long fixture. Receiver startup probes remain. */\",\"  /* Isolated short gap trace: at most 330 marker packets per video track. */\\n  if(ok)ok=attach_pay(bin,wide?0:1);\"],[\"tests/c545d_native_sr_latch_shared_ci.h\",\"#define ATTR_CAP 128u\",\"#define ATTR_CAP 1024u /* private trace only, not production buffering */\"],[\"tests/c545d_native_hour_source_ci.h\",\"static void pay_packet(GstPad *pad,GstBuffer *buf,guint track){\",\"/* Fixed numeric trace, no per-packet stdout in streaming thread. */\\n#define GAP_PAY_CAP 4096u\\ntypedef struct {guint32 ssrc,tick;guint16 seq;guint64 running,pts;} GapPayRow;\\nstatic GapPayRow gap_pay[2][GAP_PAY_CAP];\\nstatic guint gap_pay_n[2],gap_pay_overflow[2];\\nstatic GMutex gap_pay_lock;\\nstatic gboolean gap_pay_poll(gpointer unused){\\n  (void)unused;\\n  const gchar *path=g_getenv(\\\"C545D_CI_GAP_PAY_FLUSH\\\");\\n  if(!path||!g_file_test(path,G_FILE_TEST_IS_REGULAR))return G_SOURCE_CONTINUE;\\n  g_mutex_lock(&gap_pay_lock);\\n  for(guint k=0;k<2;k++){\\n    for(guint i=0;i<gap_pay_n[k];i++){\\n      GapPayRow *r=&gap_pay[k][i];\\n      g_print(\\\"C545D_RTP_SOURCE_PAY,track=%u,ssrc=%u,seq=%u,rtp=%u,running=%llu,pts=%llu\\\\n\\\",\\n        k,r->ssrc,(guint)r->seq,r->tick,(unsigned long long)r->running,(unsigned long long)r->pts);\\n    }\\n    g_print(\\\"C545D_GAP_PAY_CENSUS,track=%u,rows=%u,overflow=%u\\\\n\\\",k,gap_pay_n[k],gap_pay_overflow[k]);\\n  }\\n  g_print(\\\"C545D_GAP_PAY_FLUSH_DONE\\\\n\\\");fflush(stdout);\\n  g_mutex_unlock(&gap_pay_lock);\\n  return G_SOURCE_REMOVE;\\n}\\nstatic void pay_packet(GstPad *pad,GstBuffer *buf,guint track){\"],[\"tests/c545d_native_hour_source_ci.h\",\"    g_print(\\\"C545D_RTP_SOURCE_PAY,track=%u,ssrc=%u,seq=%u,rtp=%u,running=%llu,pts=%llu\\\\n\\\",\\n      track,gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_seq(&rtp),gst_rtp_buffer_get_timestamp(&rtp),\\n      (unsigned long long)t,(unsigned long long)GST_BUFFER_PTS(buf));\",\"    if(track<2){\\n      GapPayRow row={gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),\\n        gst_rtp_buffer_get_seq(&rtp),t,GST_BUFFER_PTS(buf)};\\n      g_mutex_lock(&gap_pay_lock);\\n      if(gap_pay_n[track]<GAP_PAY_CAP)gap_pay[track][gap_pay_n[track]++]=row;\\n      else gap_pay_overflow[track]++;\\n      g_mutex_unlock(&gap_pay_lock);\\n    }\"],[\"tests/c545d_native_hour_server_ci.c\",\"  g_timeout_add(100,truth_poll,NULL);\",\"  g_timeout_add(100,truth_poll,NULL);\\n  g_timeout_add(100,gap_pay_poll,NULL);\"]]")

WORKER = "tests/c545d_native_sr_latch_recovery_ci.c"
SENDER = "tests/c545d_native_hour_source_ci.h"
EDITS.extend([
    (SENDER, "static void pay_packet(GstPad *pad,GstBuffer *buf,guint track){",
     '#include "c545d_rtp_path_ci.h"\nstatic void pay_packet(GstPad *pad,GstBuffer *buf,guint track){\n'
     '  rtp_path_record(&rtp_path,buf,0);'),
    (SENDER, '  g_print("C545D_GAP_PAY_FLUSH_DONE\\n");',
     '  g_print("C545D_RTP_PATH_WRITE,side=source,ok=%u\\n",rtp_path_write("C545D_RTP_PATH_SOURCE")?1u:0u);\n'
     '  g_print("C545D_GAP_PAY_FLUSH_DONE\\n");'),
    ("tests/c545d_native_sr_latch_shared_ci.h", "static gboolean latch_vcl(GstPad *pad,GstBuffer *b){", r'''#include "c545d_rtp_path_ci.h"
static void path_jitter(GstElement *manager,GstElement *jitter,guint session,guint ssrc,gpointer data){
  (void)manager;(void)session;(void)data;
  g_object_set_data(G_OBJECT(jitter),"c545d-ci-path-ssrc",GUINT_TO_POINTER(ssrc));
  g_object_set(jitter,"post-drop-messages",TRUE,NULL);
  rtp_path_attach(jitter,"sink",1);
  rtp_path_attach(jitter,"src",2);
}
static void path_manager(GstElement *src,GstElement *manager,gpointer data){
  (void)src;(void)data;
  g_signal_connect(manager,"new-jitterbuffer",G_CALLBACK(path_jitter),NULL);
}
/* Count documented jitterbuffer drop messages before bus filtering. The
 * plugin aggregates by its existing interval. Keep reasons distinct. */
static GstBusSyncReply path_drop_message(GstBus *bus,GstMessage *msg,gpointer data){
  (void)bus;(void)data;
  if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ELEMENT){
    const GstStructure *drop=gst_message_get_structure(msg);
    if(drop&&gst_structure_has_name(drop,"drop-msg")){
      guint late=0,latency=0,seq=0;
      gst_structure_get_uint(drop,"num-too-late",&late);
      gst_structure_get_uint(drop,"num-drop-on-latency",&latency);
      gst_structure_get_uint(drop,"seqnum",&seq);
      if(latency)pressure_event(0);
      fprintf(stderr,"C545D_RTP_JITTER_DROP,ssrc=%u,seq=%u,late=%u,latency=%u\n",
        GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(GST_MESSAGE_SRC(msg)),"c545d-ci-path-ssrc")),
        seq,late,latency);
    }
  }
  return GST_BUS_PASS;
}
static void path_cleanup(void){
  for(guint i=0;i<rtp_path.attached;i++){
    RtpPathTap *tap=&rtp_path.taps[i];
    gst_pad_remove_probe(tap->pad,tap->token);
    gst_object_unref(tap->pad);
  }
}
static gboolean latch_vcl(GstPad *pad,GstBuffer *b){'''),
    (WORKER, '  sr[0].new_manager=g_signal_connect(w,"new-manager",G_CALLBACK(sr_manager),&sr[0]);',
     r'''  g_signal_connect(w,"new-manager",G_CALLBACK(path_manager),NULL);
  g_signal_connect(t,"new-manager",G_CALLBACK(path_manager),NULL);
  for(guint k=0;k<2;k++){
    GstElement *depay=gst_bin_get_by_name(GST_BIN(in),k?"vd1":"vd0");
    if(!depay)goto done;
    rtp_path_attach(depay,"sink",3);
    gst_object_unref(depay);
  }
  sr[0].new_manager=g_signal_connect(w,"new-manager",G_CALLBACK(sr_manager),&sr[0]);'''),
    (WORKER, '  if(!ib)goto done;',
     '  if(!ib)goto done;\n'
     '  gst_bus_set_sync_handler(ib,path_drop_message,NULL,NULL);'),
    (WORKER, '  checkpoint("cleanup_input_begin");',
     r'''  pressure_event(3);
  g_mutex_lock(&rtp_path.lock);
  guint path_taps=rtp_path.attached;
  g_mutex_unlock(&rtp_path.lock);
  for(guint i=0;i<path_taps;i++)if(rtp_path.taps[i].stage==2){
    GstElement *jitter=gst_pad_get_parent_element(rtp_path.taps[i].pad);
    GstStructure *stats=NULL;
    if(jitter){g_object_get(jitter,"stats",&stats,NULL);gst_object_unref(jitter);}
    if(stats){
      gchar *message=gst_structure_to_string(stats);
      fprintf(stderr,"C545D_RTP_JITTER_STATS,tap=%u,%s\n",i,message);
      g_free(message);gst_structure_free(stats);
    }
  }
  checkpoint("cleanup_input_begin");'''),
    (WORKER, '  checkpoint("cleanup_input_end");',
     r'''  checkpoint("cleanup_input_end");
  if(input_stopped){
    fprintf(stderr,"C545D_RTP_PATH_WRITE,side=receiver,ok=%u\n",rtp_path_write("C545D_RTP_PATH_RECEIVER")?1u:0u);
    path_cleanup();
  }'''),
    (WORKER, "    if(split.refusal&&!refusal_cutoff){",
     "    if(split.refusal&&!refusal_cutoff){\n      pressure_event(1);"),
    (WORKER, '        checkpoint("output_play_begin");',
     '        pressure_event(2);\n        checkpoint("output_play_begin");'),
    ("tests/c545d_native_graph_v2_ci.h", '"queue max-size-buffers=12',
     '"queue name=pressure_encode_queue max-size-buffers=12'),
    (WORKER, '  stage=2;ob=gst_element_get_bus(out);',
     '  if(receive_first)goto done; /* This trace covers only the original mux fixture. */\n'
     '  pressure_start(in,out,mux);\n'
     '  pressure_event(4);\n  stage=2;ob=gst_element_get_bus(out);'),
    (WORKER, 'checkpoint("input_play_end");',
     'checkpoint("input_play_end");pressure_event(5);'),
    (WORKER, '        if(upstream)c545d_rx_count_add(&upstream_pulled[k],1);',
     '        pressure_pulled(k);\n        if(upstream)c545d_rx_count_add(&upstream_pulled[k],1);'),
    (WORKER, '        inferred=batch.inferred;',
     '        pressure_event(6);\n        inferred=batch.inferred;'),
    (WORKER, '        for(guint k=0;k<2;k++)for(guint j=0;j<startup[k];j++){',
     '        pressure_event(7);\n        for(guint k=0;k<2;k++)for(guint j=0;j<startup[k];j++){'),
    (WORKER, '        for(guint j=0;j<startup[2];j++){\n          GstBuffer *ab=batch.buf[2][j];\n          audio_identity_admitted',
     '        pressure_event(8);\n        for(guint j=0;j<startup[2];j++){\n          GstBuffer *ab=batch.buf[2][j];\n          audio_identity_admitted'),
    (WORKER, '        gst_app_src_set_caps(src[2],caps[2]);',
     '        pressure_event(9);\n        gst_app_src_set_caps(src[2],caps[2]);'),
    (WORKER, 'checkpoint("output_play_end");',
     'checkpoint("output_play_end");pressure_event(10);'),
    (WORKER, '        checkpoint("startup_probes_removed");',
     '        pressure_event(11);\n        checkpoint("startup_probes_removed");'),
    (WORKER, '        sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),\n'
     '          (extra_audio||audio_waiting||(hold_trial&&active&&!drain.bytes&&!stall_injected))?0:5*GST_MSECOND);',
     '        gint64 pull_started=g_get_monotonic_time();\n'
     '        sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),\n'
     '          (extra_audio||audio_waiting||(hold_trial&&active&&!drain.bytes&&!stall_injected))?0:5*GST_MSECOND);\n'
     '        pressure_span(active?5+k:k,pull_started);'),
    (WORKER, '      reason=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);',
     '      gint64 qualify_started=g_get_monotonic_time();\n'
     '      reason=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);\n'
     '      pressure_span(3,qualify_started);'),
    (WORKER, '        stage=3;reason=normalize_raw(&segs[k],b,&normalized);',
     '        gint64 normalize_started=g_get_monotonic_time();\n'
     '        stage=3;reason=normalize_raw(&segs[k],b,&normalized);\n'
     '        pressure_span(4,normalize_started);'),
    (WORKER, r'''  fprintf(stderr,"C545D_AUDIO_ID_ADMITTED,generation=%llu,row=%llu,phase=%u,id=%d,pts_ns=%llu,duration_ns=%llu\n",
    (unsigned long long)generation,(unsigned long long)row,phase,id,
    (unsigned long long)pts,(unsigned long long)duration);
  fflush(stderr);''', '  store_identity(2,generation,row,phase,id,pts,duration);'),
    (WORKER, r'''  fprintf(stderr,"C545D_VIDEO_ID_ADMITTED,generation=%llu,track=%u,row=%llu,phase=%u,id=%d,pts_ns=%llu\n",
    (unsigned long long)generation,k,(unsigned long long)row,phase,id,(unsigned long long)pts);
  fflush(stderr);''', '  store_identity(k,generation,row,phase,id,pts,0);'),
])

# Extend the existing bounded trace only in the hosted MUX checkout.
EDITS.extend([
    (WORKER, "  while(gst_util_get_timestamp()-wall<150*GST_SECOND){", "  gint64 previous_live_loop=0;\n  while(gst_util_get_timestamp()-wall<150*GST_SECOND){\n    if(active&&!domain_stop&&!operator_stop&&!watchdog_stop&&!split.refusal){\n      if(previous_live_loop)pressure_span(12,previous_live_loop);\n      previous_live_loop=g_get_monotonic_time();\n    }else previous_live_loop=0;"),
    (WORKER, "      C545dDrainResult dr=c545d_drain_step_reserved(&drain,&batch,src,limits,bytes,reserve);", "      gint64 drain_started=g_get_monotonic_time();\n      C545dDrainResult dr=c545d_drain_step_reserved(&drain,&batch,src,limits,bytes,reserve);\n      pressure_span(8,drain_started);"),
    (WORKER, "        C545dRtAdmission ar=lead_enabled?", "        gint64 admit_started=g_get_monotonic_time();\n        C545dRtAdmission ar=lead_enabled?"),
    (WORKER, "        reason=why;\n        if(lead_enabled&&(ar==C545D_RT_DEFER", "        pressure_span(9+k,admit_started);\n        reason=why;\n        if(lead_enabled&&(ar==C545D_RT_DEFER"),
    (WORKER, "          }else if(why==RT_RANGE){", "          }else if(why==RT_RANGE){\n            /* Replay the same ordered predicates, without touching the live\n             * clock or input. Identical NTP copies are canonicalized by\n             * normalize_raw; audit them semantically, not by raw count. */\n            guint64 ref=GST_CLOCK_TIME_NONE,mapped=GST_CLOCK_TIME_NONE,replay_pts=GST_CLOCK_TIME_NONE;\n            guint64 raw_run=gst_segment_to_running_time(&segs[k],GST_FORMAT_TIME,GST_BUFFER_PTS(b));\n            guint64 prev_raw=GST_CLOCK_TIME_IS_VALID(gap_prev_pts[k])?\n              gst_segment_to_running_time(&segs[k],GST_FORMAT_TIME,gap_prev_pts[k]):GST_CLOCK_TIME_NONE;\n            NtpAudit ra;RtResult meta_rc=audit_ntp(b,&ra);\n            gpointer ri=NULL;GstMeta *rm;\n            while((rm=gst_buffer_iterate_meta_filtered(b,&ri,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){\n              GstReferenceTimestampMeta *rr=(GstReferenceTimestampMeta*)rm;\n              if(is_ntp_meta(rr)){ref=rr->timestamp;break;}\n            }\n            gboolean valid=meta_rc==RT_OK&&ra.count>0&&GST_CLOCK_TIME_IS_VALID(raw_run)&&GST_CLOCK_TIME_IS_VALID(ref);\n            gboolean translated=valid&&rt_translate(clock.run_anchor,clock.ref_anchor,ref,&mapped);\n            guint64 correction=translated?rt_distance(mapped,raw_run):0;\n            guint64 deficit=translated&&mapped<drain.origin?drain.origin-mapped:0;\n            GstSegment zero;gst_segment_init(&zero,GST_FORMAT_TIME);\n            RtClock replay=clock;\n            RtResult replay_rc=valid?rt_map(&replay,k,1,&zero,raw_run,ref,\n              GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT),&replay_pts):RT_WAIT;\n            guint predicate=!valid?0:!translated&&replay_rc==RT_RANGE?1:\n              translated&&correction>RT_MAX_CORRECTION&&replay_rc==RT_RANGE?2:\n              replay_rc==RT_OK&&deficit?3:replay_rc==RT_OK&&lead_enabled?4:0;\n            gboolean prev_valid=GST_CLOCK_TIME_IS_VALID(prev_raw)&&GST_CLOCK_TIME_IS_VALID(raw_run);\n            gboolean ref_valid=valid&&(clock.seen&(1u<<k))&&GST_CLOCK_TIME_IS_VALID(clock.last_ref[k]);\n            fprintf(stderr,\"C545D_LIVE_RANGE_DETAIL,track=%u,predicate=%u,refs=%u,correction_ns=%llu,origin_deficit_ns=%llu,publication=0\\n\",\n              k,predicate,ra.count,(unsigned long long)correction,(unsigned long long)deficit);\n            fprintf(stderr,\"C545D_LIVE_RANGE_CONTEXT,track=%u,replay_rc=%u,meta_rc=%u,translated=%u,lead=%u,mapped_ahead=%u,prev_raw_valid=%u,raw_forward=%u,raw_step_ns=%llu,prev_ref_valid=%u,ref_forward=%u,ref_step_ns=%llu,prior_pts_current_segment_only=1,publication=0\\n\",\n              k,(guint)replay_rc,(guint)meta_rc,(guint)translated,(guint)lead_enabled,(guint)(translated&&mapped>=raw_run),\n              (guint)prev_valid,(guint)(prev_valid&&raw_run>=prev_raw),(unsigned long long)(prev_valid?rt_distance(raw_run,prev_raw):0),\n              (guint)ref_valid,(guint)(ref_valid&&ref>=clock.last_ref[k]),(unsigned long long)(ref_valid?rt_distance(ref,clock.last_ref[k]):0));\n            fflush(stderr);"),
])

# Owner phases are measured only in this hosted checkout.
EDITS.extend([
    (WORKER, "    guint64 now=gst_util_get_timestamp();gboolean progress=FALSE;", "    pressure_owner_mark(0);\n    guint64 now=gst_util_get_timestamp();gboolean progress=FALSE;\n    pressure_owner_mark(1);"),
    (WORKER, "    /* Poll the existing private hosted request before pulling more input.", "    pressure_owner_mark(2);\n    /* Poll the existing private hosted request before pulling more input."),
    (WORKER, "    while((msg=gst_bus_pop(ob))!=NULL){", "    pressure_owner_mark(3);\n    while((msg=gst_bus_pop(ob))!=NULL){"),
    (WORKER, "    if(!active&&gate_started&&startup_manager_required&&!operator_stop&&!split.refusal){", "    pressure_owner_mark(4);\n    if(!active&&gate_started&&startup_manager_required&&!operator_stop&&!split.refusal){"),
    (WORKER, "    elapsed=now-wall;", "    pressure_owner_mark(5);\n    elapsed=now-wall;"),
    (WORKER, "    /* Independent successful-admission watchdog. Other tracks cannot", "    pressure_owner_mark(6);\n    /* Independent successful-admission watchdog. Other tracks cannot"),
    (WORKER, "    if(upstream&&!upstream_ready&&active&&!drain.bytes&&", "    pressure_owner_mark(7);\n    if(upstream&&!upstream_ready&&active&&!drain.bytes&&"),
    (WORKER, "      guint k=extra_audio?2u:turn;", "      guint k=extra_audio?2u:turn;\n      pressure_owner_mark(8+k);"),
    (WORKER, "        gint64 pull_started=g_get_monotonic_time();", "        pressure_owner_mark(11+k);\n        gint64 pull_started=g_get_monotonic_time();"),
    (WORKER, "        pressure_span(active?5+k:k,pull_started);", "        pressure_span(active?5+k:k,pull_started);\n        pressure_owner_mark(14+k);"),
    (WORKER, "        gint64 admit_started=g_get_monotonic_time();", "        pressure_owner_mark(17+k);\n        gint64 admit_started=g_get_monotonic_time();"),
    (WORKER, "        pressure_span(9+k,admit_started);", "        pressure_span(9+k,admit_started);\n        pressure_owner_mark(20+k);"),
    (WORKER, "      gst_sample_unref(pending[k]);pending[k]=NULL;progress=TRUE;", "      pressure_owner_mark(23);\n      gst_sample_unref(pending[k]);pending[k]=NULL;progress=TRUE;"),
    (WORKER, "    if(!active&&gate_started){", "    pressure_owner_mark(24);\n    if(!active&&gate_started){"),
    (WORKER, "        pressure_event(7);", "        pressure_owner_mark(25);\n        pressure_event(7);"),
    (WORKER, "        pressure_event(2);", "        pressure_owner_mark(26);\n        pressure_event(2);"),
    (WORKER, "checkpoint(\"output_play_end\");pressure_event(10);", "checkpoint(\"output_play_end\");pressure_event(10);pressure_owner_mark(27);"),
    (WORKER, "    if(!domain_stop&&fault_mode&&active&&!drain.bytes&&!armed&&", "    pressure_owner_mark(28);\n    if(!domain_stop&&fault_mode&&active&&!drain.bytes&&!armed&&"),
    (WORKER, "  track=3;\n  if(!active||drain.bytes||!eos[0]", "  pressure_owner_mark(29);\n  track=3;\n  if(!active||drain.bytes||!eos[0]"),
    (WORKER, "  pressure_event(3);", "  pressure_owner_stop();\n  pressure_event(3);"),
])

# Disaggregate actual output-bus calls and startup probe removal.
EDITS.extend([
    (WORKER, "    pressure_owner_mark(3);\n    while((msg=gst_bus_pop(ob))!=NULL){\n      gboolean good=output_trial_message(msg,&split,life,&busgate,&output_trial);gst_message_unref(msg);msg=NULL;\n      if(!good||split.eos)goto done;\n    }", "    pressure_owner_mark(3);\n    for(;;){\n      pressure_owner_mark(30);\n      msg=gst_bus_pop(ob);\n      if(!msg)break;\n      pressure_owner_mark(31);\n      gboolean good=output_trial_message(msg,&split,life,&busgate,&output_trial);\n      pressure_owner_mark(32);\n      gst_message_unref(msg);msg=NULL;\n      pressure_owner_mark(33);\n      if(!good||split.eos)goto done;\n    }"),
    (WORKER, "      if(!c545d_bus_event(busgate,life,gen,GST_MESSAGE_SRC(m),opened?C545D_BUS_OPEN:C545D_BUS_CLOSE,id,location,t))return FALSE;", "      pressure_owner_subphase(34);\n      if(!c545d_bus_event(busgate,life,gen,GST_MESSAGE_SRC(m),opened?C545D_BUS_OPEN:C545D_BUS_CLOSE,id,location,t))return FALSE;\n      pressure_owner_subphase(35);"),
    (WORKER, "      if(opened)a->opened++;", "      pressure_owner_subphase(36);\n      if(opened)a->opened++;"),
    (WORKER, "        fprintf(stderr,\"C545D_NATIVE_FRAGMENT_TIMING,", "        pressure_owner_subphase(37);\n        fprintf(stderr,\"C545D_NATIVE_FRAGMENT_TIMING,"),
    (WORKER, "      fprintf(stderr,\"C545D_NATIVE_HOUR_SPLIT,opened=%u,closed=%u,running_ns=%llu\\n\",a->opened,a->closed,(unsigned long long)t);fflush(stderr);", "      pressure_owner_subphase(38);\n      fprintf(stderr,\"C545D_NATIVE_HOUR_SPLIT,opened=%u,closed=%u,running_ns=%llu\\n\",a->opened,a->closed,(unsigned long long)t);fflush(stderr);\n      pressure_owner_subphase(39);"),
    (WORKER, "          if(tr[k].token){gst_pad_remove_probe(tr[k].pad,tr[k].token);tr[k].token=0;}", "          pressure_owner_mark(40);\n          if(tr[k].token){gst_pad_remove_probe(tr[k].pad,tr[k].token);tr[k].token=0;}"),
    (WORKER, "          if(au[k].token){gst_pad_remove_probe(au[k].pad,au[k].token);au[k].token=0;}", "          pressure_owner_mark(41);\n          if(au[k].token){gst_pad_remove_probe(au[k].pad,au[k].token);au[k].token=0;}"),
    (WORKER, "        pressure_event(11);\n        checkpoint(\"startup_probes_removed\");", "        pressure_owner_mark(42);\n        pressure_event(11);\n        checkpoint(\"startup_probes_removed\");"),
])

def main():
    if (os.environ.get("GITHUB_ACTIONS") != "true"
            or os.environ.get("RUNNER_OS") != "Windows"
            or os.environ.get("RUNNER_ENVIRONMENT") != "github-hosted"):
        raise SystemExit("hosted fixture only")
    contents = {}
    for name, old, new in EDITS:
        p = Path(name)
        text = contents.get(name)
        if text is None:
            text = p.read_text(encoding="utf-8")
        if text.count(old) != 1:
            raise SystemExit("GAP_TRACE_ANCHOR: " + name)
        contents[name] = text.replace(old,new)
    for name, text in contents.items():
        Path(name).write_bytes(text.encode("utf-8"))
    print("C545D_GAP_TRACE_SOURCE_READY,ci_only=1,media_mutation=0")

if __name__ == "__main__":
    main()
