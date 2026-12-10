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
#include "c545d_native_drain_eos_ci.h"
#include "c545d_native_retime_admission_ci.h"
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include "c545d_native_au_proof_ci.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
static gboolean frozen_modules(guint epoch){
  const gchar *dir=g_getenv("C545D_NATIVE_FROZEN_WORKER_DIR");
  if(!dir||!*dir)return FALSE;
  const wchar_t *names[2]={L"gio-2.0-0.dll",L"glib-2.0-0.dll"};
  const gchar *utf8[2]={"gio-2.0-0.dll","glib-2.0-0.dll"};
  for(guint k=0;k<2;k++){
    HMODULE module=GetModuleHandleW(names[k]);
    wchar_t actual[32768],expected[32768];
    gchar *path=g_build_filename(dir,utf8[k],NULL);
    gunichar2 *wide=g_utf8_to_utf16(path,-1,NULL,NULL,NULL);
    g_free(path);
    if(!wide)return FALSE;
    DWORD n=GetFullPathNameW((LPCWSTR)wide,G_N_ELEMENTS(expected),expected,NULL);
    g_free(wide);
    DWORD m=module?GetModuleFileNameW(module,actual,G_N_ELEMENTS(actual)):0;
    if(!n||n>=G_N_ELEMENTS(expected)||!m||m>=G_N_ELEMENTS(actual)||
       CompareStringOrdinal(actual,-1,expected,-1,TRUE)!=CSTR_EQUAL)return FALSE;
  }
  fprintf(stderr,"C545D_NATIVE_FROZEN_MODULES,epoch=%u,loaded_paths=2\n",epoch);fflush(stderr);
  return TRUE;
}


#define HOUR_RUN_SECONDS 90u
/* Independent numeric stage census; no media retained and no timestamps changed.
 * Only first 8 conflicts per pad logged, with totals retained. */
/* Bounded numeric attribution of depay output refs to input packets.
 * Exact PTS, SSRC/RTP timestamp group, seq continuity and marker required.
 * No payload/caps retained; numeric match only, not clock truth. */
#include "c545d_native_sr_observe_ci.h"
#define ATTR_CAP 128u
typedef struct {guint64 pts,ref,dur;guint32 ssrc,tick;guint16 seq;gboolean marker,valid;} AttrRow;
typedef struct {AttrRow rows[ATTR_CAP];guint64 total;GMutex lock;SrState *sr;guint clock_rows;} Attr;
static void attr_record(Attr *a,GstBuffer *b,guint track){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;AttrRow row={0};
  row.pts=GST_BUFFER_PTS(b);
  NtpAudit n;RtResult rc=audit_ntp(b,&n);
  if(gst_rtp_buffer_map(b,GST_MAP_READ,&r)){
    row.ssrc=gst_rtp_buffer_get_ssrc(&r);row.tick=gst_rtp_buffer_get_timestamp(&r);
    row.seq=gst_rtp_buffer_get_seq(&r);row.marker=gst_rtp_buffer_get_marker(&r);
    gst_rtp_buffer_unmap(&r);
    gpointer it=NULL;GstMeta *m;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
      if(is_ntp_meta(v)){row.ref=v->timestamp;row.dur=v->duration;break;}
    }
    row.valid=rc==RT_OK&&n.count==1&&GST_CLOCK_TIME_IS_VALID(row.pts);
  }
  g_mutex_lock(&a->lock);a->rows[a->total%ATTR_CAP]=row;a->total++;
  if(row.valid&&row.marker&&a->clock_rows<1800){
    a->clock_rows++;
    fprintf(stderr,"C545D_RECEIVER_CLOCK_MARKER,track=%u,ssrc=%u,tick=%u,seq=%u,ref_ns=%llu,pts_ns=%llu\n",
      track,row.ssrc,row.tick,row.seq,(unsigned long long)row.ref,(unsigned long long)row.pts);
  }
  g_mutex_unlock(&a->lock);
}
static void attr_report(Attr *a,GstBuffer *b,guint track){
  guint64 pts=GST_BUFFER_PTS(b),lo=GST_CLOCK_TIME_NONE,hi=0;
  guint rows=0,valid=0,markers=0,breaks=0,other=0,matched=0,refs=0;
  guint32 ssrc=0,tick=0;guint16 last=0;guint64 first=0,finish=0;
  g_mutex_lock(&a->lock);
  guint64 begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;
  for(guint64 i=begin;i<a->total;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP];
    if(r->pts!=pts)continue;
    if(!rows){ssrc=r->ssrc;tick=r->tick;first=i;}
    else if(i!=finish+1||(guint16)(r->seq-last)!=1)breaks++;
    if(r->ssrc!=ssrc||r->tick!=tick)other++;
    rows++;finish=i;last=r->seq;markers+=r->marker?1u:0u;
    if(r->valid){valid++;lo=MIN(lo,r->ref);hi=MAX(hi,r->ref);}
  }
  gpointer it=NULL;GstMeta *m;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
    if(!is_ntp_meta(v))continue;refs++;
    for(guint64 i=begin;i<a->total;i++){
      AttrRow *r=&a->rows[i%ATTR_CAP];
      if(r->pts==pts&&r->valid&&r->ref==v->timestamp&&r->dur==v->duration){matched++;break;}
    }
  }
  /* Reject proof if the ring starts inside the group or if last row lacks marker.
   * This is a finite observation, not a general proof of access-unit identity. */
  gboolean boundary=rows&&first>begin&&a->rows[(first-1)%ATTR_CAP].marker&&a->rows[finish%ATTR_CAP].marker;
  gboolean same=boundary&&rows==valid&&markers==1&&!breaks&&!other&&refs>1&&matched==refs;
  fprintf(stderr,"C545D_NATIVE_PACKET_ATTR,track=%u,pts_ns=%llu,rows=%u,valid=%u,markers=%u,breaks=%u,other_group=%u,boundary=%u,refs=%u,matched=%u,input_span_ns=%llu,attributed=%u\n",
    track,(unsigned long long)pts,rows,valid,markers,breaks,other,boundary?1u:0u,refs,matched,
    (unsigned long long)(valid?hi-lo:0),same?1u:0u);fflush(stderr);
  if(same)fprintf(stderr,"C545D_RECEIVER_CLOCK_CONFLICT,track=%u,ssrc=%u,tick=%u,seq=%u,low_ref_ns=%llu,high_ref_ns=%llu\n",
    track,ssrc,tick,last,(unsigned long long)lo,(unsigned long long)hi);
  sr_compare(a->sr,b,track,ssrc,tick,same);
  g_mutex_unlock(&a->lock);
}

typedef struct {guint track,stage,seen,missing,duplicate,conflict;GstPad *pad;gulong token;Attr *attr;} MetaProbe;
static void report_meta(GstBuffer *b,guint track,guint stage,guint seen,NtpAudit *n){
  fprintf(stderr,"C545D_NATIVE_META_CONFLICT,track=%u,stage=%u,seen=%u,pts_ns=%llu,count=%u,invalid=%u,caps_diff=%u,duration_diff=%u,span_ns=%llu\n",
    track,stage,seen,(unsigned long long)GST_BUFFER_PTS(b),n->count,n->invalid,n->caps_diff,n->duration_diff,(unsigned long long)n->span);
  fflush(stderr);
}
static void meta_sample(MetaProbe *p,GstBuffer *b){
  if(!b)return;
  if(p->stage==0)attr_record(p->attr,b,p->track);
  NtpAudit n;RtResult rc=audit_ntp(b,&n);p->seen++;
  if(!n.count)p->missing++;
  if(n.count>1)p->duplicate++;
  if(rc!=RT_OK){p->conflict++;if(p->conflict<=8){report_meta(b,p->track,p->stage,p->seen,&n);if(p->stage==1)attr_report(p->attr,b,p->track);}}
}
static GstPadProbeReturn meta_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;MetaProbe *p=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)meta_sample(p,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)meta_sample(p,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean meta_attach(MetaProbe *p,GstElement *bin,const gchar *name,const gchar *pad,guint track,guint stage){
  p->track=track;p->stage=stage;
  GstElement *e=gst_bin_get_by_name(GST_BIN(bin),name);if(!e)return FALSE;
  p->pad=gst_element_get_static_pad(e,pad);gst_object_unref(e);if(!p->pad)return FALSE;
  p->token=gst_pad_add_probe(p->pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,meta_probe,p,NULL);
  return p->token!=0;
}

typedef struct {guint opened,closed;guint64 first_close,last_close;gboolean eos;} SplitAudit;
static gboolean output_message(GstMessage *m,SplitAudit *a){
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR)return FALSE;
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS)a->eos=TRUE;
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ELEMENT){
    const GstStructure *s=gst_message_get_structure(m);
    if(s&&(gst_structure_has_name(s,"splitmuxsink-fragment-opened")||
           gst_structure_has_name(s,"splitmuxsink-fragment-closed"))){
      guint64 t=GST_CLOCK_TIME_NONE;
      if(!gst_structure_get_uint64(s,"running-time",&t)||!GST_CLOCK_TIME_IS_VALID(t))return FALSE;
      if(gst_structure_has_name(s,"splitmuxsink-fragment-opened"))a->opened++;
      else{
        if(a->closed&&t<=a->last_close)return FALSE;
        if(!a->closed)a->first_close=t;
        a->last_close=t;a->closed++;
      }
      fprintf(stderr,"C545D_NATIVE_HOUR_SPLIT,opened=%u,closed=%u,running_ns=%llu\n",a->opened,a->closed,(unsigned long long)t);fflush(stderr);
    }
  }
  return TRUE;
}
static guint64 ft64(FILETIME t){return ((guint64)t.dwHighDateTime<<32)|t.dwLowDateTime;}
static gboolean hour_census(guint64 elapsed,const guint sent[3],GstAppSrc *src[3]){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD handles=0;FILETIME cr,ex,kr,us;m.cb=sizeof m;
  if(!GetProcessHandleCount(GetCurrentProcess(),&handles)||
     !GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)||
     !GetProcessTimes(GetCurrentProcess(),&cr,&ex,&kr,&us))return FALSE;
  guint64 q[3]={0},bytes[3]={0};
  for(guint k=0;k<3;k++)if(src[k]){
    q[k]=gst_app_src_get_current_level_buffers(src[k]);bytes[k]=gst_app_src_get_current_level_bytes(src[k]);
  }
  fprintf(stderr,"C545D_NATIVE_HOUR_RESOURCE,elapsed_ns=%llu,private=%llu,working_set=%llu,handles=%lu,cpu_100ns=%llu,sent=%u/%u/%u,queues=%llu/%llu/%llu,bytes=%llu/%llu/%llu\n",
    (unsigned long long)elapsed,(unsigned long long)m.PrivateUsage,(unsigned long long)m.WorkingSetSize,(unsigned long)handles,
    (unsigned long long)(ft64(kr)+ft64(us)),sent[0],sent[1],sent[2],
    (unsigned long long)q[0],(unsigned long long)q[1],(unsigned long long)q[2],
    (unsigned long long)bytes[0],(unsigned long long)bytes[1],(unsigned long long)bytes[2]);
  fflush(stderr);return TRUE;
}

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
  const guint extra[3]={15*HOUR_RUN_SECONDS,15*HOUR_RUN_SECONDS,25*HOUR_RUN_SECONDS};
  SrState sr[2]={0};Attr attr[2]={0};for(guint k=0;k<2;k++){g_mutex_init(&sr[k].lock);g_mutex_init(&attr[k].lock);attr[k].sr=&sr[k];}
  MetaProbe probes[2][4]={0};gboolean domain_stop=FALSE;guint domain_track=3;
  SplitAudit split={0};guint64 next_sample=0;guint samples=0;guint64 elapsed=0;
  guint64 first=0,wall=gst_util_get_timestamp(),full_since[3]={0};
  GstSample *pending[3]={0};
  Trace *tr=g_new0(Trace,2);AuTrace *au=g_new0(AuTrace,2);
  Decoded prev[2]={{0}};gboolean prior[2]={0};guint proven[2]={0},attempted[2]={0},disagree[2]={0};
  for(guint k=0;k<2;k++){g_mutex_init(&tr[k].lock);g_mutex_init(&au[k].lock);}
  gst_segment_init(&zero,GST_FORMAT_TIME);
  checkpoint("construct_end");if(!in||!out)goto done;
  w=gst_bin_get_by_name(GST_BIN(in),"w");t=gst_bin_get_by_name(GST_BIN(in),"t");mux=gst_bin_get_by_name(GST_BIN(out),"mux");
  if(!w||!t||!mux)goto done;
  sr[0].new_manager=g_signal_connect(w,"new-manager",G_CALLBACK(sr_manager),&sr[0]);
  sr[1].new_manager=g_signal_connect(t,"new-manager",G_CALLBACK(sr_manager),&sr[1]);
  if(!sr[0].new_manager||!sr[1].new_manager)goto done;
  g_object_set(w,"location","rtsp://127.0.0.1:554/stream1",NULL);
  g_object_set(t,"location","rtsp://127.0.0.1:554/stream6",NULL);
  guint64 split_time=0,split_bytes=1;
  g_object_get(mux,"max-size-time",&split_time,"max-size-bytes",&split_bytes,NULL);
  if(split_time!=3600*GST_SECOND||split_bytes!=0)goto done;
  g_object_set(mux,"location",path,NULL);
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);elem[k]=gst_bin_get_by_name(GST_BIN(out),outputs[k]);
    if(!sink[k]||!elem[k])goto done;src[k]=GST_APP_SRC(elem[k]);
  }
  if(!attach(&tr[0],in,"vd0")||!attach(&tr[1],in,"vd1")||!au_attach(&au[0],in,"vp0")||!au_attach(&au[1],in,"vp1"))goto done;
  for(guint k=0;k<2;k++){
    for(guint j=0;j<4;j++)probes[k][j].attr=&attr[k];
    const gchar *dep=k?"vd1":"vd0",*parser=k?"vp1":"vp0",*decoder=k?"vc1":"vc0";
    if(!meta_attach(&probes[k][0],in,dep,"sink",k,0)||!meta_attach(&probes[k][1],in,dep,"src",k,1)||
       !meta_attach(&probes[k][2],in,parser,"src",k,2)||!meta_attach(&probes[k][3],in,decoder,"src",k,3))goto done;
  }
  ib=gst_element_get_bus(in);ob=gst_element_get_bus(out);
  stage=2;checkpoint("input_play_begin");if(!ib||!ob||gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;checkpoint("input_play_end");
  if(!frozen_modules(0)||!hour_census(0,sent,src))goto done;
  next_sample=60*GST_SECOND;samples=1;
  while(gst_util_get_timestamp()-wall<150*GST_SECOND){
    guint64 now=gst_util_get_timestamp();gboolean progress=FALSE;
    msg=domain_stop?NULL:gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg){
      if(!fault_mode||!armed||drain.bytes)goto done;
      fault=GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR?1:2;
      gst_message_unref(msg);msg=NULL;
    }
    if(!domain_stop&&fault_mode&&armed&&!fault){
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
    while((msg=gst_bus_pop(ob))!=NULL){
      gboolean good=output_message(msg,&split);gst_message_unref(msg);msg=NULL;
      if(!good||split.eos)goto done;
    }
    elapsed=now-wall;
    if(elapsed>=next_sample){if(!hour_census(elapsed,sent,src))goto done;samples++;next_sample=elapsed+60*GST_SECOND;}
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
    /* A domain rejection can occur after one track's startup cursor
     * completed while another track still holds qualified startup rows.
     * Freeze all live admission; drain only the already qualified batch.
     * Never enqueue the rejected sample or any later receiver samples. */
    if(domain_stop){
      C545dDrainResult finish=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
      if(finish==C545D_DRAIN_ERROR)goto done;
      /* The shared helper has checked all remaining rows, byte census,
       * pending slots and EOS consistency. On this terminal domain path
       * only, close completed tracks while unfinished qualified rows drain.
       * appsrc serializes EOS after its existing queue; never reopen a track.
       * This can unblock a mux waiting for a completed peer's next buffer.
       * Actual final fragment/EOS/empty queues still required below. */
      if(finish==C545D_DRAIN_WAIT){
        for(guint k=0;k<3;k++)if(!eos[k]&&drain.cursor[k]==startup[k]){
          if(startup[k]!=batch.n[k]||pending[k]||gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK){
            drain.failed=TRUE;goto done;
          }
          eos[k]=TRUE;progress=TRUE;
          fprintf(stderr,"C545D_SERIES_DOMAIN_TRACK_EOS,track=%u,cursor=%u,sent=%u,other_bytes=%llu,live_admission=0,publication=0\n",
            k,drain.cursor[k],sent[k],(unsigned long long)drain.bytes);fflush(stderr);
        }
      }
      if(finish==C545D_DRAIN_DONE){
        for(guint k=0;k<3;k++)if(drain.cursor[k]!=startup[k])goto done;
        fprintf(stderr,"C545D_NATIVE_DOMAIN_DRAIN_DONE,remaining=0,live_admission=0,publication=0\n");fflush(stderr);
        break;
      }
    }
    for(guint k=0;!domain_stop&&k<3;k++){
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
        if(ar!=C545D_RT_PUSHED){
          if(ar!=C545D_RT_REJECT||why!=RT_DOMAIN)goto done;
          NtpAudit n;
          if(audit_ntp(b,&n)!=RT_DOMAIN)goto done;
          report_meta(b,k,4,a[k].seen,&n);
          domain_stop=TRUE;domain_track=k;
          checkpoint("domain_stop_admission");
          fprintf(stderr,"C545D_NATIVE_DOMAIN_DRAIN_BEGIN,track=%u,remaining_bytes=%llu,remaining_rows=%u/%u/%u,publication=0\n",k,(unsigned long long)drain.bytes,startup[0]-drain.cursor[0],startup[1]-drain.cursor[1],startup[2]-drain.cursor[2]);fflush(stderr);
          for(guint j=0;j<3;j++){
            if(pending[j]){gst_sample_unref(pending[j]);pending[j]=NULL;discarded++;}
          }
          /* Stop receiver immediately; only approved startup copies remain.
           * The next loop drains those via the normal bounded feeder. */
          if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
          progress=TRUE;
          break;
        }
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
        /* Startup evidence is no longer consumed. Remove probes before
         * long recording; the bounded audit arrays remain until cleanup. */
        for(guint k=0;k<2;k++){
          if(tr[k].token){gst_pad_remove_probe(tr[k].pad,tr[k].token);tr[k].token=0;}
          if(au[k].token){gst_pad_remove_probe(au[k].pad,au[k].token);au[k].token=0;}
        }
        checkpoint("startup_probes_removed");
        active=TRUE;started_output=TRUE;progress_at=gst_util_get_timestamp();
        fprintf(stderr,"C545D_NATIVE_LIVE_STARTUP,rows=%u/%u/%u,bytes=%llu\n",startup[0],startup[1],startup[2],(unsigned long long)drain.bytes);fflush(stderr);
      }else if(reason!=RT_WAIT)goto done;
    }
    if(!domain_stop&&fault_mode&&active&&!drain.bytes&&!armed&&sent[0]>=startup[0]+extra[0]&&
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
  checkpoint("output_eos_wait_begin");
  guint64 eos_deadline=gst_util_get_timestamp()+60*GST_SECOND;
  while(!split.eos&&gst_util_get_timestamp()<eos_deadline){
    msg=gst_bus_timed_pop(ob,GST_SECOND);
    if(msg){gboolean good=output_message(msg,&split);gst_message_unref(msg);msg=NULL;if(!good)goto done;}
  }
  checkpoint("output_eos_wait_end");
  elapsed=gst_util_get_timestamp()-wall;
  if(!split.eos||split.opened!=1||split.closed!=1||
     (!domain_stop&&(split.last_close<89*GST_SECOND||elapsed<89*GST_SECOND))||
     !frozen_modules(1)||!hour_census(elapsed,sent,src))goto done;
  stage=8;ok=TRUE;
  for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(src[k])||gst_app_src_get_current_level_bytes(src[k]))ok=FALSE;
done:
  fprintf(stderr,"C545D_NATIVE_DOMAIN_RESULT,observed=%u,track=%u,discarded=%u,eos=%u,pass=%u\n",domain_stop?1u:0u,domain_track,discarded,split.eos?1u:0u,ok?1u:0u);fflush(stderr);
  fprintf(stderr,"C545D_NATIVE_HOUR_RESULT,elapsed_ns=%llu,samples=%u,opened=%u,closed=%u,first_close_ns=%llu,last_close_ns=%llu,pass=%u\n",
    (unsigned long long)elapsed,samples,split.opened,split.closed,(unsigned long long)split.first_close,(unsigned long long)split.last_close,ok?1u:0u);fflush(stderr);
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
  for(guint k=0;k<2;k++)for(guint j=0;j<4;j++){
    MetaProbe *p=&probes[k][j];
    if(p->token)gst_pad_remove_probe(p->pad,p->token);
    if(p->pad)gst_object_unref(p->pad);
    fprintf(stderr,"C545D_NATIVE_META_STAGE,track=%u,stage=%u,seen=%u,missing=%u,duplicate=%u,conflict=%u\n",k,j,p->seen,p->missing,p->duplicate,p->conflict);
  }
  sr_close(&sr[0],w,0);sr_close(&sr[1],t,1);
  for(guint k=0;k<2;k++)g_mutex_clear(&attr[k].lock);
  fflush(stderr);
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
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");if(!proof_selftest()||!au_proof_selftest()){gst_deinit();return 4;}
  fprintf(stderr,"C545D_NATIVE_AU_SELFTEST_PASS,negative=11,wrap=1\n");fflush(stderr);
  puts("C545D_NATIVE_START_PROOF_SELFTEST_PASS,negative=9,wrap=1");gboolean ok=run(argv[1],FALSE);checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");if(!ok)return 3;
  puts("C545D_NATIVE_SOURCE_CLOCK_WORKER_PASS,tracks=3,rtsp=1,eos=1,real_camera=0,production_integrated=0");
  return 0;
}
