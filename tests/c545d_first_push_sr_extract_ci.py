"""Emit a local C regression using the worker's actual pre-push block and SR lookups."""
from pathlib import Path

root = Path(__file__).resolve().parent
worker = (root / 'c545d_worker_retained_output_ci.h').read_text()
reader = (root / 'c545d_native_sr_latch_recovery_ci.c').read_text()


def section(source, start, end):
    i = source.index(start)
    return source[i:source.index(end, i)]


print(r'''
#include <stdio.h>
#include "c545d_retained_audio_fifo_ci.h"
#include "c545d_native_sr_observe_ci.h"
''')
print(section((root / 'c545d_native_sr_latch_shared_ci.h').read_text(),
              '#define ATTR_CAP', 'static void sr_identity'))
print(section(reader, '#define REJECT_RTP_CAP', '/* Diagnostic only: G.711'))
print(section(reader, 'typedef struct {gboolean valid;guint session;guint32 ssrc;',
              '/* Numeric evidence contract only'))
print(section(reader, 'static RejectSource reject_video_source', '/* Standard GStreamer session'))
print(section(worker, 'typedef struct { SrState *sr[2];', '/* Numeric provenance'))
print(r'''
static GstSample *sample_at(guint64 pts,guint64 ref){
  GstCaps *ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstCaps *caps=gst_caps_new_empty_simple("audio/x-raw");
  GstBuffer *b=gst_buffer_new_allocate(NULL,640,NULL);
  GST_BUFFER_PTS(b)=pts;GST_BUFFER_DURATION(b)=40*GST_MSECOND;
  gst_buffer_add_reference_timestamp_meta(b,ntp,ref,GST_CLOCK_TIME_NONE);
  GstSample *s=gst_sample_new(b,caps,NULL,NULL);
  gst_buffer_unref(b);gst_caps_unref(ntp);gst_caps_unref(caps);
  return s;
}
enum { SAME, COMPATIBLE, AUDIO, LEFT, RIGHT, INVALID, FAILED };
static gboolean exercise(int mode){
  SrState states[2]={0};
  Attr attr[2]={0};
  RejectRtpTrace trace={0},*reject_rtp=&trace;
  trace.sr=states;
  GstSample *held[3],*second_held[3];
  RetainedAudioFifo restart_rows={0};
  ReservationSr postact_proof={0};
  RejectSource reservation_ids[3];
  RtClock prior={0},*clock=&prior,current={0},*live_clock=&current;
  guint64 last_committed_raw[3]={0},base=4*GST_SECOND;
  for(guint t=0;t<3;t++){
    SrState *s=&states[t==1];
    guint rate=t==2?8000:90000;
    reservation_ids[t]=(RejectSource){TRUE,t,17+t,rate};
    prior.last_ref[t]=base;
    SrRow *anchor=&s->rows[s->total++];
    *anchor=(SrRow){17+t,0,G_GUINT64_CONSTANT(4)<<32,100,t};
    if(t<2)attr[t].sr=s;
    for(guint i=0;i<(t==2?4:3);i++){
      guint64 pts=i*40*GST_MSECOND;
      guint tick=i*(rate/25);
      if(t==2)trace.row[trace.n++]=(RejectRtpRow){pts,base+pts,200,19,tick,rate,TRUE};
      else attr[t].rows[attr[t].total++]=(AttrRow){.pts=pts,.ref=base+pts,.version=1,
          .ssrc=17+t,.tick=tick,.session=t,.valid=TRUE};
      if(i==1)held[t]=sample_at(pts,base+pts);
      if(i==2)second_held[t]=sample_at(pts,base+pts);
      if(i==3){
        GstSample *extra=sample_at(pts,base+pts);
        g_assert_true(retained_audio_append(&restart_rows,&extra));
      }
    }
  }
  g_assert_true(reservation_rejoin(&postact_proof,attr,reject_rtp,last_committed_raw,
    clock,reservation_ids,held,second_held,&restart_rows));
  g_assert_true(reservation_sr_snapshot_current(&postact_proof));
  /* After activation verification, before audio row zero. */
  if(mode==INVALID)states[1].invalid++;
  else if(mode==FAILED)states[0].failed++;
  else if(mode!=SAME){
    SrState *s=&states[mode==RIGHT];
    SrRow update=s->rows[mode==AUDIO||mode==COMPATIBLE];
    update.arrival=300;
    if(mode==COMPATIBLE){update.tick+=8000;update.ntp+=G_GUINT64_CONSTANT(1)<<32;}
    else update.ntp+=G_GUINT64_CONSTANT(1)<<26;
    s->rows[s->total++]=update;
  }
  guint k=2;
  guint64 origin=0,sent[3]={0},limits[3]={8,8,8},bytes[3]={5120,5120,5120};
  guint64 deadline=gst_util_get_timestamp()+240*GST_MSECOND;
  GstSegment segs[3];gst_segment_init(&segs[k],GST_FORMAT_TIME);
  g_assert_cmpint(rt_begin(live_clock,2,prior.last_ref,last_committed_raw,TRUE),==,RT_OK);
  GstAppSrc *src[3]={NULL,NULL,GST_APP_SRC(gst_element_factory_make("appsrc",NULL))};
  GstBuffer *buf=gst_sample_get_buffer(held[k]);RtResult why;GstFlowReturn flow;
  gboolean postact_checked=TRUE,postact_abort=FALSE,guard_sr_refused=FALSE;
  const char *hold_abort=NULL;
''')
anchor = "rolling_checked=gst_util_get_timestamp();\n      }\n"
assert worker.count(anchor) == 1
block = worker.split(anchor)[1].split("      if(timing){", 1)[0]
assert block.count("c545d_retime_admit(") == 1
print(block)
print(r'''
  g_assert_cmpint(ar,==,C545D_RT_PUSHED);
  goto done;
drain:
  g_error("unexpected drain: %s",hold_abort);
done: ;
  guint64 queued=gst_app_src_get_current_level_buffers(src[k]);
  gboolean allowed=mode<=COMPATIBLE;
  gboolean ok=queued==allowed&&current.seen==(allowed?4:0)&&
    postact_abort==!allowed&&guard_sr_refused==!allowed&&
    restart_rows.n==1&&!restart_rows.retired&&!restart_rows.discarded;
  printf("mode=%d queued=%u clock_mask=%u refused=%u fifo=%u\n",
    mode,(guint)queued,current.seen,guard_sr_refused,restart_rows.n);
  gst_object_unref(src[k]);
  for(guint j=0;j<3;j++){gst_sample_unref(held[j]);gst_sample_unref(second_held[j]);}
  retained_audio_clear(&restart_rows);
  for(guint j=0;j<2;j++){g_mutex_clear(&states[j].lock);g_mutex_clear(&attr[j].lock);}
  g_mutex_clear(&trace.lock);
  return ok;
}
int main(void){
  g_setenv("C545D_CI_INDEPENDENT_SOURCE","1",TRUE);
  gst_init(NULL,NULL);
  int failures=0;
  for(int mode=SAME;mode<=FAILED;mode++)failures+=!exercise(mode);
  gst_deinit();
  return failures!=0;
}
''')
