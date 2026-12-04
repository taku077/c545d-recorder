"""CI-only checkout instrumentation, never a product patch.
No admission, clock or buffer mutation. Exact anchors fail closed.
Run only in the dedicated hosted loopback job.
"""
import os
from pathlib import Path
import json

EDITS = json.loads("[[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"static gboolean latch_vcl(GstPad *pad,GstBuffer *b){\",\"/* Read-only diagnostic in the isolated hosted fixture. Exact PTS match\\n * is a candidate join, not proof of AU identity; print all matching rows. */\\nstatic void gap_packet_trace(Attr *a,guint track,guint side,guint64 pts){\\n  guint hits=0;\\n  g_mutex_lock(&a->lock);\\n  guint64 begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;\\n  for(guint64 i=begin;i<a->total;i++){\\n    AttrRow *r=&a->rows[i%ATTR_CAP];\\n    if(r->pts!=pts)continue;\\n    hits++;\\n    fprintf(stderr,\\\"C545D_GAP_RTP,track=%u,side=%u,row=%llu,ssrc=%u,tick=%u,seq=%u,marker=%u,valid=%u,pts=%llu,ref=%llu,sr_version=%llu,session=%u\\\\n\\\",\\n      track,side,(unsigned long long)i,r->ssrc,r->tick,(guint)r->seq,\\n      (guint)r->marker,(guint)r->valid,(unsigned long long)r->pts,\\n      (unsigned long long)r->ref,(unsigned long long)r->version,r->session);\\n  }\\n  fprintf(stderr,\\\"C545D_GAP_RTP_CENSUS,track=%u,side=%u,pts=%llu,rows=%u,ring_begin=%llu,ring_total=%llu\\\\n\\\",\\n    track,side,(unsigned long long)pts,hits,(unsigned long long)begin,(unsigned long long)a->total);\\n  g_mutex_unlock(&a->lock);\\n}\\nstatic gboolean latch_vcl(GstPad *pad,GstBuffer *b){\"],[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};\",\"  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};\\n  guint64 gap_prev_pts[3]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};\\n  guint gap_prev_id[3]={0};gboolean gap_prev_id_valid[3]={FALSE};\"],[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"            gap_stop=TRUE;gap_drain_at=gst_util_get_timestamp();\",\"            /* Before the rejected input or prior clock state is released. */\\n            guint64 ref=GST_CLOCK_TIME_NONE,translated=GST_CLOCK_TIME_NONE;\\n            gpointer gi=NULL;GstMeta *gm;\\n            while((gm=gst_buffer_iterate_meta_filtered(b,&gi,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){\\n              GstReferenceTimestampMeta *gr=(GstReferenceTimestampMeta*)gm;\\n              if(is_ntp_meta(gr)){ref=gr->timestamp;break;}\\n            }\\n            gboolean translated_ok=rt_translate(clock.run_anchor,clock.ref_anchor,ref,&translated);\\n            guint id=0;gboolean id_valid=k<2&&barcode(pending[k],k,&id);\\n            guint64 raw=GST_BUFFER_PTS(b),running=gst_segment_to_running_time(&segs[k],GST_FORMAT_TIME,raw);\\n            fprintf(stderr,\\\"C545D_GAP_CLOCK,generation=%llu,track=%u,injected=%u,prev_id_valid=%u,prev_id=%u,id_valid=%u,id=%u,prev_pts=%llu,pts=%llu,prev_ref=%llu,ref=%llu,prev_run=%llu,input_run=%llu,mapped_run=%llu,mapped_valid=%u,ref_anchor=%llu,run_anchor=%llu,refs=%u,flags=%u\\\\n\\\",\\n              (unsigned long long)generation,k,(guint)domain_injected,(guint)gap_prev_id_valid[k],gap_prev_id[k],(guint)id_valid,id,\\n              (unsigned long long)gap_prev_pts[k],(unsigned long long)raw,(unsigned long long)clock.last_ref[k],\\n              (unsigned long long)ref,(unsigned long long)clock.last_run[k],(unsigned long long)running,\\n              (unsigned long long)translated,(guint)translated_ok,(unsigned long long)clock.ref_anchor,\\n              (unsigned long long)clock.run_anchor,n.count,(guint)GST_BUFFER_FLAGS(b));\\n            if(k<2){\\n              if(GST_CLOCK_TIME_IS_VALID(gap_prev_pts[k]))gap_packet_trace(&attr[k],k,0,gap_prev_pts[k]);\\n              gap_packet_trace(&attr[k],k,1,raw);\\n            }\\n            fflush(stderr);\\n            gap_stop=TRUE;gap_drain_at=gst_util_get_timestamp();\"],[\"tests/c545d_native_sr_latch_recovery_ci.c\",\"        }else video_identity_admitted(b,caps[k],k,generation,sent[k],1,last_pts[k]);\\n        full_since[k]=0;sent[k]++;\",\"        }else video_identity_admitted(b,caps[k],k,generation,sent[k],1,last_pts[k]);\\n        gap_prev_pts[k]=GST_BUFFER_PTS(b);\\n        gap_prev_id_valid[k]=k<2&&barcode(pending[k],k,&gap_prev_id[k]);\\n        full_since[k]=0;sent[k]++;\"],[\"tests/c545d_native_hour_source_ci.h\",\"static void pay_packet(GstPad *pad,GstBuffer *buf,guint track){\",\"static gint gap_pay_rows[2];\\nstatic void pay_packet(GstPad *pad,GstBuffer *buf,guint track){\"],[\"tests/c545d_native_hour_source_ci.h\",\"  if(gst_rtp_buffer_get_marker(&rtp)){\",\"  if(track<2&&gst_rtp_buffer_get_marker(&rtp)&&g_atomic_int_add(&gap_pay_rows[track],1)<330){\"],[\"tests/c545d_native_hour_source_ci.h\",\"  /* No per-packet log during the long fixture. Receiver startup probes remain. */\",\"  /* Isolated short gap trace: at most 330 marker packets per video track. */\\n  if(ok)ok=attach_pay(bin,wide?0:1);\"]]")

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
