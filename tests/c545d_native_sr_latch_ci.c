/* CI-only actual loopback RTSP startup -> mapped MP4 candidate.
 * Trust flag applies ONLY to the owned synthetic shared-clock truth server.
 * Only exact RTP+parsed AU evidence may override a startup PTS gap.
 * Synthetic barcode is independent CI oracle, not part of the admission decision.
 * No fabricated references or relaxation of post-anchor missing references.
 * Parser-header repair requires exact per-packet SR projections and AU proof.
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
/* Independent numeric stage census; no media retained. Parser-header repair is fixture-only.
 * Only first 8 conflicts per pad logged, with totals retained. */
/* Bounded numeric attribution of depay output refs to input packets.
 * Exact PTS, SSRC/RTP timestamp group, seq continuity and marker required.
 * No payload/caps retained; numeric match only, not clock truth. */
#include "c545d_native_sr_observe_ci.h"
#define ATTR_CAP 128u
/* Only the owned shared-clock, 15fps, non-interleaved loopback fixture.
 * Match each observed packet to an exact received SR projection at capture,
 * not merely the newest SR. The generation is a bounded observation identity,
 * not direct evidence of the internal jitterbuffer assignment. */
typedef struct {guint64 pts,ref,dur,version;guint32 ssrc,tick;guint16 seq;guint session;gboolean marker,valid;GstCaps *caps;} AttrRow;
typedef struct {AttrRow rows[ATTR_CAP];guint64 total;GMutex lock;SrState *sr;AttrRow prev;gboolean have_prev;guint attempted,fixed,rejected;} Attr;
static void sr_identity(SrState *s,AttrRow *row){
  guint matches=0,session=0;gboolean have=FALSE,ambiguous=FALSE;
  guint64 now=gst_util_get_timestamp(),version=0;
  g_mutex_lock(&s->lock);
  guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
  for(guint64 i=begin;i<s->total;i++){
    SrRow *r=&s->rows[i%SR_CAP];guint64 projected;
    if(r->ssrc!=row->ssrc)continue;
    if(!have){session=r->session;have=TRUE;}else if(session!=r->session)ambiguous=TRUE;
    if(r->arrival<=now&&now-r->arrival<=10*GST_SECOND&&sr_project(r,row->tick,&projected)&&projected==row->ref){matches++;version=i+1;}
  }
  g_mutex_unlock(&s->lock);
  if(matches==1&&!ambiguous){row->version=version;row->session=session;}
}
static void attr_prev_clear(Attr *a){
  if(a->prev.caps)gst_caps_unref(a->prev.caps);
  memset(&a->prev,0,sizeof a->prev);a->have_prev=FALSE;
}
static void attr_clear(Attr *a){
  attr_prev_clear(a);
  for(guint i=0;i<ATTR_CAP;i++)if(a->rows[i].caps)gst_caps_unref(a->rows[i].caps);
  g_mutex_clear(&a->lock);
}
static void attr_record(Attr *a,GstBuffer *b){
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
      if(is_ntp_meta(v)){row.ref=v->timestamp;row.dur=v->duration;row.caps=gst_caps_ref(v->reference);break;}
    }
    row.valid=rc==RT_OK&&n.count==1&&GST_CLOCK_TIME_IS_VALID(row.pts)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT);
    if(row.valid)sr_identity(a->sr,&row);
  }
  g_mutex_lock(&a->lock);AttrRow *old=&a->rows[a->total%ATTR_CAP];if(old->caps)gst_caps_unref(old->caps);*old=row;a->total++;g_mutex_unlock(&a->lock);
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
  sr_compare(a->sr,b,track,ssrc,tick,same);
  g_mutex_unlock(&a->lock);
}

/* Parser produces one AU per fixed byte-stream buffer. Check VCL presence;
 * this is not a full H264 slice-header identity proof. Only exact PTS joins
 * and complete contiguous packet groups can support a repair. */
static gboolean latch_vcl(GstPad *pad,GstBuffer *b){
  GstCaps *caps=gst_pad_get_current_caps(pad);gboolean ok=FALSE;
  if(caps&&gst_caps_is_fixed(caps)&&gst_caps_get_size(caps)==1){
    const GstStructure *s=gst_caps_get_structure(caps,0);
    ok=gst_structure_has_name(s,"video/x-h264")&&!g_strcmp0(gst_structure_get_string(s,"alignment"),"au")&&!g_strcmp0(gst_structure_get_string(s,"stream-format"),"byte-stream");
  }
  if(caps)gst_caps_unref(caps);
  if(!ok||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT))return FALSE;
  GstMapInfo m;if(!gst_buffer_map(b,&m,GST_MAP_READ))return FALSE;
  ok=FALSE;
  for(gsize i=0;i+3<m.size;i++)if(m.data[i]==0&&m.data[i+1]==0&&m.data[i+2]==1){
    guint t=m.data[i+3]&31u;if(t>=1&&t<=5){ok=TRUE;break;}
  }
  gst_buffer_unmap(b,&m);return ok;
}
static gboolean latch_meta_equal(GstReferenceTimestampMeta *m,const AttrRow *r){
  return m->timestamp==r->ref&&m->duration==r->dur&&r->caps&&gst_caps_is_equal(m->reference,r->caps);
}
static GstBuffer *latch_copy(GstBuffer *in,const AttrRow *r){
  GstBuffer *b=gst_buffer_copy(in);if(!b)return NULL;
  if(!gst_buffer_is_writable(b)){gst_buffer_unref(b);return NULL;}
  for(;;){
    gpointer it=NULL;GstMeta *m,*remove=NULL;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE)))
      if(is_ntp_meta((GstReferenceTimestampMeta*)m)){remove=m;break;}
    if(!remove)break;
    if(!gst_buffer_remove_meta(b,remove)){gst_buffer_unref(b);return NULL;}
  }
  if(!gst_buffer_add_reference_timestamp_meta(b,r->caps,r->ref,r->dur)||
    GST_BUFFER_PTS(in)!=GST_BUFFER_PTS(b)||GST_BUFFER_DTS(in)!=GST_BUFFER_DTS(b)||
    GST_BUFFER_DURATION(in)!=GST_BUFFER_DURATION(b)||GST_BUFFER_OFFSET(in)!=GST_BUFFER_OFFSET(b)||
    GST_BUFFER_OFFSET_END(in)!=GST_BUFFER_OFFSET_END(b)||gst_buffer_get_size(in)!=gst_buffer_get_size(b)||
    ((GST_BUFFER_FLAGS(in)^GST_BUFFER_FLAGS(b))&~(guint)GST_BUFFER_FLAG_TAG_MEMORY)){
    gst_buffer_unref(b);return NULL;
  }
  return b;
}
/* Return a new header only on a qualified conflict; NULL means retain input.
 * Do not change RTP buffers or add buffering. The original strict downstream
 * RT_DOMAIN admission remains the fail-closed path on any unproven conflict. */
static GstBuffer *latch_parser_checked(Attr *a,GstBuffer *b,guint track,gboolean vcl){
  NtpAudit audit;RtResult rc=audit_ntp(b,&audit);
  gboolean conflict=rc!=RT_OK,good=FALSE,transition=FALSE;
  guint64 pts=GST_BUFFER_PTS(b),first=0,last=0,begin;
  guint rows=0,refs=0;GstBuffer *copy=NULL;
  g_mutex_lock(&a->lock);
  if(conflict)a->attempted++;
  begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;
  if(!vcl||!GST_CLOCK_TIME_IS_VALID(pts)||!audit.count||audit.invalid||audit.caps_diff||audit.duration_diff||audit.span>500000u)goto done;
  for(guint64 i=begin;i<a->total;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP];
    if(r->pts!=pts)continue;
    if(!rows)first=i;else if(i!=last+1)goto done;
    rows++;last=i;
  }
  if(!rows||first<=begin)goto done;
  AttrRow *f=&a->rows[first%ATTR_CAP],*z=&a->rows[last%ATTR_CAP],*before=&a->rows[(first-1)%ATTR_CAP];
  if(!before->marker||before->ssrc!=f->ssrc||(guint16)(f->seq-before->seq)!=1||
     (guint32)(f->tick-before->tick)!=6000u||!z->marker||!f->valid||!f->version||!f->caps)goto done;
  for(guint64 i=first;i<=last;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP],*p=&a->rows[(i?i-1:0)%ATTR_CAP];
    if(!r->valid||!r->version||!r->caps||r->ssrc!=f->ssrc||r->tick!=f->tick||
       r->session!=f->session||r->dur!=f->dur||!gst_caps_is_equal(r->caps,f->caps)||
       r->marker!=(i==last)||rt_distance(r->ref,f->ref)>500000u||
       (i>first&&((guint16)(r->seq-p->seq)!=1||r->version<p->version)))goto done;
    if(r->version!=f->version)transition=TRUE;
    gpointer it=NULL;GstMeta *m;gboolean seen=FALSE;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE)))
      if(is_ntp_meta((GstReferenceTimestampMeta*)m)&&latch_meta_equal((GstReferenceTimestampMeta*)m,r)){seen=TRUE;break;}
    if(!seen)goto done;
  }
  {gpointer it=NULL;GstMeta *m;
   while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
     GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
     if(!is_ntp_meta(r))continue;
     refs++;gboolean seen=FALSE;
     for(guint64 i=first;i<=last;i++)if(latch_meta_equal(r,&a->rows[i%ATTR_CAP])){seen=TRUE;break;}
     if(!seen)goto done;
   }}
  if(conflict){
    /* Require previous parsed AU with exact packet provenance. */
    if(!transition||refs<2||!a->have_prev||a->prev.pts>=pts||
       a->prev.pts!=before->pts||a->prev.ssrc!=f->ssrc||
       a->prev.session!=f->session||a->prev.seq!=before->seq||
       a->prev.tick!=before->tick||f->version<a->prev.version||
       !gst_caps_is_equal(f->caps,a->prev.caps)||f->ref<=a->prev.ref||
       rt_distance(f->ref-a->prev.ref,gst_util_uint64_scale(6000,GST_SECOND,90000))>500000u)goto done;
    copy=latch_copy(b,f);if(!copy)goto done;
    NtpAudit result;if(audit_ntp(copy,&result)!=RT_OK||result.count!=1){gst_buffer_unref(copy);copy=NULL;goto done;}
  }
  good=TRUE;
  attr_prev_clear(a);a->prev=*z;a->prev.ref=f->ref;a->prev.caps=gst_caps_ref(z->caps);a->have_prev=TRUE;
done:
  if(!good)attr_prev_clear(a);
  if(conflict){
    if(copy)a->fixed++;else a->rejected++;
    if(a->attempted<=16)fprintf(stderr,"C545D_NATIVE_SR_LATCH,track=%u,rows=%u,refs=%u,transition=%u,accepted=%u,span_ns=%llu\n",
      track,rows,refs,transition?1u:0u,copy?1u:0u,(unsigned long long)audit.span);
    fflush(stderr);
  }
  g_mutex_unlock(&a->lock);return copy;
}

static GstBuffer *latch_parser(Attr *a,GstPad *pad,GstBuffer *b,guint track){
  return latch_parser_checked(a,b,track,latch_vcl(pad,b));
}

/* Deterministic exercise of the real latch predicate and metadata-copy
 * path. Numeric provenance is synthetic; no real RTCP wire/decoder claim.
 * Scenario 0: valid transition. 1: lost seq. 2: missing SR identity.
 * 3: no prior proven AU. 4: three refs exceed total span despite each
 * lying within 500us of first. 5: no VCL. */
static gboolean latch_boundary_case(gint64 shift,guint fault,gboolean expect){
  const guint64 dur=66666666,base=G_GUINT64_CONSTANT(4000000000000000000);
  const guint64 p=GST_SECOND,q=p+dur;
  const guint64 cur=base+dur,changed=(guint64)((gint64)cur+shift);
  Attr *a=g_new0(Attr,1);g_mutex_init(&a->lock);
  GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstBuffer *prev=gst_buffer_new_allocate(NULL,4,NULL);
  GstBuffer *b=gst_buffer_new_allocate(NULL,4,NULL),*copy=NULL,*warm=NULL;
  const guint8 payload[4]={0,0,1,0x65};guint8 actual[4]={0};
  gboolean ok=FALSE;
  if(!caps||!prev||!b)goto done;
  GST_BUFFER_PTS(prev)=p;GST_BUFFER_DURATION(prev)=dur;
  GST_BUFFER_PTS(b)=q;GST_BUFFER_DTS(b)=q;GST_BUFFER_DURATION(b)=dur;
  GST_BUFFER_OFFSET(b)=7;GST_BUFFER_OFFSET_END(b)=8;
  if(gst_buffer_fill(b,0,payload,4)!=4||
     !gst_buffer_add_reference_timestamp_meta(prev,caps,base,dur)||
     !gst_buffer_add_reference_timestamp_meta(b,caps,cur,dur)||
     !gst_buffer_add_reference_timestamp_meta(b,caps,changed,dur))goto done;
  a->rows[0]=(AttrRow){.pts=p-dur,.ref=base-dur,.dur=dur,.version=1,.ssrc=7,.tick=(guint32)(0u-6000u),.seq=65534,.session=0,.marker=TRUE,.valid=TRUE,.caps=gst_caps_ref(caps)};
  a->rows[1]=(AttrRow){.pts=p,.ref=base,.dur=dur,.version=1,.ssrc=7,.tick=0,.seq=65535,.session=0,.marker=TRUE,.valid=TRUE,.caps=gst_caps_ref(caps)};
  a->total=2;
  if(fault!=3){
    warm=latch_parser_checked(a,prev,0,TRUE);
    if(warm||!a->have_prev)goto done;
  }
  a->rows[2]=(AttrRow){.pts=q,.ref=cur,.dur=dur,.version=1,.ssrc=7,.tick=6000,.seq=0,.session=0,.marker=FALSE,.valid=TRUE,.caps=gst_caps_ref(caps)};
  a->rows[3]=(AttrRow){.pts=q,.ref=changed,.dur=dur,.version=2,.ssrc=7,.tick=6000,.seq=1,.session=0,.marker=TRUE,.valid=TRUE,.caps=gst_caps_ref(caps)};
  a->total=4;
  if(fault==1)a->rows[3].seq=2;
  if(fault==2)a->rows[3].version=0;
  if(fault==4){
    a->rows[3].marker=FALSE;
    a->rows[4]=(AttrRow){.pts=q,.ref=cur-400000,.dur=dur,.version=3,.ssrc=7,.tick=6000,.seq=2,.session=0,.marker=TRUE,.valid=TRUE,.caps=gst_caps_ref(caps)};
    a->total=5;
    if(!gst_buffer_add_reference_timestamp_meta(b,caps,cur-400000,dur))goto done;
  }
  copy=latch_parser_checked(a,b,0,fault!=5);
  NtpAudit original;
  if(audit_ntp(b,&original)!=RT_DOMAIN||original.count!=(fault==4?3u:2u))goto done;
  if((copy!=NULL)!=expect||a->attempted!=1||a->fixed!=(expect?1u:0u)||a->rejected!=(expect?0u:1u))goto done;
  if(copy){
    NtpAudit check;
    GstReferenceTimestampMeta *m=gst_buffer_get_reference_timestamp_meta(copy,caps);
    if(audit_ntp(copy,&check)!=RT_OK||check.count!=1||!m||m->timestamp!=cur||m->duration!=dur||
       GST_BUFFER_PTS(copy)!=q||GST_BUFFER_DTS(copy)!=q||GST_BUFFER_DURATION(copy)!=dur||
       GST_BUFFER_OFFSET(copy)!=7||GST_BUFFER_OFFSET_END(copy)!=8||
       gst_buffer_extract(copy,0,actual,4)!=4||memcmp(actual,payload,4))goto done;
  }else if(a->have_prev)goto done;
  ok=TRUE;
done:
  if(copy)gst_buffer_unref(copy);if(warm)gst_buffer_unref(warm);
  if(b)gst_buffer_unref(b);if(prev)gst_buffer_unref(prev);if(caps)gst_caps_unref(caps);
  attr_clear(a);g_free(a);
  return ok;
}
static gboolean latch_boundary_selftest(void){
  const gint64 shifts[]={45667,-45667,500000,-500000,500001,-500001,1389890,-1389890};
  guint passed=0;
  for(guint i=0;i<G_N_ELEMENTS(shifts);i++){
    gboolean accept=i<4;
    if(!latch_boundary_case(shifts[i],0,accept))return FALSE;
    passed++;
  }
  for(guint fault=1;fault<=5;fault++){
    if(!latch_boundary_case(fault==4?400000:45667,fault,FALSE))return FALSE;
    passed++;
  }
  fprintf(stderr,"C545D_LATCH_BOUNDARY_SELFTEST_PASS,cases=%u,accepted=4,rejected=9,gate_ns=500000,wire_live=0\n",passed);fflush(stderr);
  return TRUE;
}

typedef struct {guint track,stage,seen,missing,duplicate,conflict;GstPad *pad;gulong token;Attr *attr;} MetaProbe;
static void report_meta(GstBuffer *b,guint track,guint stage,guint seen,NtpAudit *n){
  fprintf(stderr,"C545D_NATIVE_META_CONFLICT,track=%u,stage=%u,seen=%u,pts_ns=%llu,count=%u,invalid=%u,caps_diff=%u,duration_diff=%u,span_ns=%llu\n",
    track,stage,seen,(unsigned long long)GST_BUFFER_PTS(b),n->count,n->invalid,n->caps_diff,n->duration_diff,(unsigned long long)n->span);
  fflush(stderr);
}
static void meta_sample(MetaProbe *p,GstBuffer *b){
  if(!b)return;
  if(p->stage==0)attr_record(p->attr,b);
  NtpAudit n;RtResult rc=audit_ntp(b,&n);p->seen++;
  if(!n.count)p->missing++;
  if(n.count>1)p->duplicate++;
  if(rc!=RT_OK){p->conflict++;if(p->conflict<=8){report_meta(b,p->track,p->stage,p->seen,&n);if(p->stage==1)attr_report(p->attr,b,p->track);}}
}
static GstPadProbeReturn meta_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;MetaProbe *p=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);meta_sample(p,b);
    if(b&&p->stage==2){GstBuffer *copy=latch_parser(p->attr,pad,b,p->track);
      if(copy){gst_buffer_unref(b);GST_PAD_PROBE_INFO_DATA(info)=copy;}}
  }
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)meta_sample(p,gst_buffer_list_get(l,i));
    /* List output is deliberately not repaired in this fixture. */
    if(p->stage==2){g_mutex_lock(&p->attr->lock);attr_prev_clear(p->attr);g_mutex_unlock(&p->attr->lock);}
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
/* CI-only failed startup proof census. Evaluate the existing predicate
 * and report its inputs under the same locks; never alter acceptance. */
static gboolean startup_gap_observe(Trace *t,AuTrace *a,const Decoded *p,const Decoded *q,guint track){
  g_mutex_lock(&t->lock);g_mutex_lock(&a->lock);
  gboolean ok=au_pair_locked(t,a,p->pts,q->pts,p->dur);
  if(!ok){
    guint x=0,y=0,u=0,v=0,mp=marker_join(t,p->pts,&x),mq=marker_join(t,q->pts,&y),
      ap=au_join(a,p->pts,&u),aq=au_join(a,q->pts,&v);
    guint breaks=0,ssrc_diff=0,tick_diff=0,markers=0,bad_au=0,vcls=0;
    guint32 delta=0;
    gboolean rtp_pair=mp==1&&mq==1&&x<y,au_pair=ap==1&&aq==1&&u<v;
    if(rtp_pair){
      delta=t->rows[y].stamp-t->rows[x].stamp;
      for(guint j=x+1;j<=y;j++){
        breaks+=(guint16)(t->rows[j].seq-t->rows[j-1].seq)!=1;
        ssrc_diff+=t->rows[j].ssrc!=t->rows[x].ssrc;
        tick_diff+=t->rows[j].stamp!=t->rows[y].stamp;
        markers+=t->rows[j].marker?1u:0u;
      }
    }
    if(au_pair)for(guint j=u+1;j<=v;j++){
      bad_au+=a->rows[j].bad?1u:0u;vcls+=a->rows[j].vcl?1u:0u;
    }
    fprintf(stderr,"C545D_START_GAP_REJECT,track=%u,prev_pts=%llu,cur_pts=%llu,prev_dur=%llu,rtp_prev=%u,rtp_cur=%u,au_prev=%u,au_cur=%u,rtp_pair=%u,au_pair=%u,tick_delta=%u,seq_breaks=%u,ssrc_diff=%u,tick_diff=%u,markers=%u,bad_au=%u,vcls=%u,trace_bad=%u,trace_overflow=%u,au_invalid=%u,au_overflow=%u,oracle_prev=%u,oracle_cur=%u,oracle_adjacent=%u\n",
      track,(unsigned long long)p->pts,(unsigned long long)q->pts,(unsigned long long)p->dur,
      mp,mq,ap,aq,rtp_pair?1u:0u,au_pair?1u:0u,delta,breaks,ssrc_diff,tick_diff,markers,bad_au,vcls,t->bad,t->overflow,a->invalid,a->overflow,
      p->valid?1u:0u,q->valid?1u:0u,(p->valid&&q->valid&&q->id==p->id+1)?1u:0u);
    fflush(stderr);
  }
  g_mutex_unlock(&a->lock);g_mutex_unlock(&t->lock);
  return ok;
}
#ifdef C545D_CI_NATIVE_RECEIVER_NONE
/* A single coordinate translation, never a per-track correction. Reuse the
 * existing transaction with both input running times and its anchor shifted.
 * Only a demonstrated negative prefix mapping can request this fallback. */
static RtResult none_start_activate(StartGate *g,guint64 now,RtClock *clock,StartBatch *out,guint64 *bias){
  StartRange detail={0};
  RtResult rc=start_activate_detailed(g,now,TRUE,TRUE,clock,out,&detail);
  if(rc!=RT_RANGE||detail.reason!=START_RANGE_MAP_TRANSLATE||detail.ref_delta<=detail.origin){
    if(rc==RT_RANGE)start_range_log(&detail);
    return rc;
  }
  guint64 refs[RT_TRACKS],runs[RT_TRACKS],first[RT_TRACKS],shift=0;
  for(guint k=0;k<RT_TRACKS;k++){
    guint64 prefix=0;guint i=0;
    while(i<g->n[k]&&!GST_CLOCK_TIME_IS_VALID(g->rows[k][i].ref)){
      if(g->rows[k][i].duration>=GST_CLOCK_TIME_NONE-prefix)goto reject;
      prefix+=g->rows[k][i++].duration;
    }
    if(i==g->n[k]||prefix>g->rows[k][i].ref)goto reject;
    refs[k]=g->rows[k][i].ref;runs[k]=g->rows[k][i].run;first[k]=refs[k]-prefix;
  }
  for(guint k=0;k<RT_TRACKS;k++)if(first[k]<refs[0]&&refs[0]-first[k]>runs[0])
    shift=MAX(shift,refs[0]-first[k]-runs[0]);
  if(!shift||shift>RT_MAX_CORRECTION||!bias||*bias)goto reject;
  /* Retain the original transaction on failure. Headers only; payload
   * references shared. The original gate is never edited. */
  StartGate *copy=g_new0(StartGate,1);
  start_init(copy,g->generation,g->started);
  copy->bytes=g->bytes;
  for(guint k=0;k<RT_TRACKS;k++){
    copy->duration[k]=g->duration[k];
    for(guint i=0;i<g->n[k];i++){
      StartRow *r=&g->rows[k][i];
      if(r->seg.format!=GST_FORMAT_TIME||r->seg.start||r->seg.base||r->seg.offset||r->seg.rate!=1.0||r->seg.applied_rate!=1.0||
         r->run!=GST_BUFFER_PTS(r->buf)||shift>=GST_CLOCK_TIME_NONE-r->run)goto copy_fail;
      GstBuffer *buf=gst_buffer_copy(r->buf);
      if(!buf)goto copy_fail;
      GST_BUFFER_PTS(buf)=r->run+shift;
      if(GST_BUFFER_DTS_IS_VALID(buf))GST_BUFFER_DTS(buf)=GST_BUFFER_PTS(buf);
      StartRow *d=&copy->rows[k][copy->n[k]++];
      *d=*r;d->buf=buf;d->run+=shift;
    }
  }
  rc=start_activate_detailed(copy,now,TRUE,TRUE,clock,out,&detail);
  if(rc==RT_OK){
    start_clear(g);*bias=shift;
    fprintf(stderr,"C545D_NATIVE_COMMON_ORIGIN_SHIFT,shift_ns=%llu,tracks=3,publication=0\n",(unsigned long long)shift);fflush(stderr);
  }else if(rc==RT_RANGE)start_range_log(&detail);
  start_clear(copy);g_free(copy);return rc;
copy_fail:
  start_clear(copy);g_free(copy);
reject:
  start_range_log(&detail);return RT_RANGE;
}
/* Carry the same coordinate shift through live normalization. Check the
 * standard segment conversion before allowing the original admission call. */
static gboolean none_live_segment(const GstSegment *in,GstBuffer *b,guint64 bias,GstSegment *out){
  *out=*in;
  if(!bias)return TRUE;
  guint64 run=gst_segment_to_running_time(in,GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  if(!GST_CLOCK_TIME_IS_VALID(run)||bias>=GST_CLOCK_TIME_NONE-run||bias>=GST_CLOCK_TIME_NONE-in->base)return FALSE;
  out->base+=bias;
  return gst_segment_to_running_time(out,GST_FORMAT_TIME,GST_BUFFER_PTS(b))==run+bias;
}
static gboolean none_origin_selftest(void){
  gboolean ok=FALSE;const guint64 ref=G_GUINT64_CONSTANT(3900000000)*GST_SECOND;
  const guint64 origin=1074644444,delta=1080867542,duration=40*GST_MSECOND,shift=delta-origin;
  StartGate g={0};StartBatch out={0};RtClock clock={0};guint64 bias=0;
  GstSegment seg;gst_segment_init(&seg,GST_FORMAT_TIME);
  GstCaps *domain=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstBuffer *b=NULL,*first=NULL,*normalized=NULL,*mapped=NULL;
  start_init(&g,1,0);
  for(guint k=0;k<RT_TRACKS;k++)for(guint i=0;i<2;i++){
    guint64 run=(k==1?0:origin)+i*duration;
    b=gst_buffer_new_allocate(NULL,16,NULL);if(!b)goto done;
    GST_BUFFER_PTS(b)=run;GST_BUFFER_DURATION(b)=duration;
    if(!(k==1&&i==0)&&!gst_buffer_add_reference_timestamp_meta(b,domain,ref-(k==1?delta:0)+i*duration,duration))goto done;
    if(k==1&&i==0)first=gst_buffer_ref(b);
    if(start_add(&g,k,1,0,&seg,b)!=RT_OK)goto done;
    gst_clear_buffer(&b);
  }
  if(none_start_activate(&g,0,&clock,&out,&bias)!=RT_OK||bias!=shift||!g.closed||out.inferred!=1||
     out.n[0]!=2||out.n[1]!=2||out.n[2]!=2||GST_BUFFER_PTS(first)!=0||
     GST_BUFFER_PTS(out.buf[1][0])!=0||GST_BUFFER_PTS(out.buf[1][1])!=duration||
     GST_BUFFER_PTS(out.buf[0][0])!=delta||GST_BUFFER_PTS(out.buf[2][0])!=delta||
     gst_buffer_peek_memory(first,0)!=gst_buffer_peek_memory(out.buf[1][0],0))goto done;
  C545dDrain drain={0};if(!c545d_drain_init(&drain,&out)||drain.origin!=0)goto done;
  b=gst_buffer_new_allocate(NULL,16,NULL);if(!b)goto done;
  GST_BUFFER_PTS(b)=2*duration;GST_BUFFER_DURATION(b)=duration;
  if(!gst_buffer_add_reference_timestamp_meta(b,domain,ref-delta+2*duration,duration))goto done;
  GstSegment shifted;
  if(!none_live_segment(&seg,b,bias,&shifted)||normalize_raw(&shifted,b,&normalized)!=RT_OK||
     rt_buffer(&clock,1,1,&seg,normalized,&mapped)!=RT_OK||GST_BUFFER_PTS(mapped)!=2*duration||
     GST_BUFFER_PTS(b)!=2*duration||gst_buffer_peek_memory(b,0)!=gst_buffer_peek_memory(mapped,0))goto done;
  /* A true >2s correction remains rejected after translating both axes. */
  guint64 rejected_pts=0;RtClock saved=clock;
  if(rt_map(&clock,1,1,&seg,3*GST_SECOND+bias,ref-delta+3*duration,FALSE,&rejected_pts)!=RT_RANGE||
     memcmp(&clock,&saved,sizeof(clock)))goto done;
  ok=TRUE;
done:
  gst_clear_buffer(&b);gst_clear_buffer(&first);gst_clear_buffer(&normalized);gst_clear_buffer(&mapped);
  start_batch_clear(&out);start_clear(&g);gst_caps_unref(domain);
  if(ok)puts("C545D_NATIVE_COMMON_ORIGIN_SELFTEST_PASS,shift_ns=6223098,payload_shared=1,live_continuity=1,range_rejected=1,publication=0");
  return ok;
}
#endif
static gboolean run(const gchar *path,gboolean fault_mode){
  checkpoint("construct_begin");
  GstElement *in=build_input(),*out=build_output(),*w=NULL,*t=NULL,*mux=NULL,*sink[3]={0},*elem[3]={0};
  GstAppSrc *src[3]={0};GstBus *ib=NULL,*ob=NULL;GstMessage *msg=NULL;
  GstSample *sample=NULL;GstBuffer *normalized=NULL;
  GstCaps *caps[3]={0};GstSegment segs[3],zero;gboolean have[3]={0};
  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};
#ifdef C545D_CI_NATIVE_RECEIVER_NONE
  guint64 origin_bias=0;
#endif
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
#ifdef C545D_CI_NATIVE_RECEIVER_NONE
  /* CI-only 90s full-content arm. Keep default graph and product unchanged.
   * This is a receiver policy comparison, not a sender clock proof. */
  GstElement *receiver_modes[2]={w,t};
  for(guint k=0;k<2;k++){
    gint mode=-1;
    g_object_set(receiver_modes[k],"buffer-mode",0,NULL);
    g_object_get(receiver_modes[k],"buffer-mode",&mode,NULL);
    if(mode!=0)goto done;
    fprintf(stderr,"C545D_NATIVE_RECEIVER_MODE,track=%u,mode=%d,publication=0\n",k,mode);
  }
  fflush(stderr);
#endif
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
            gboolean evidence=startup_gap_observe(&tr[k],&au[k],&prev[k],&cur,k);
            gboolean oracle=prev[k].valid&&cur.valid&&cur.id==prev[k].id+1;
            if(evidence!=oracle)disagree[k]++;
            if(evidence){
              reason=start_add_checked(&gate,k,1,gst_util_get_timestamp(),&zero,normalized,TRUE);
              if(reason==RT_OK)proven[k]++;
            }
          }
          if(reason==RT_OK){prev[k]=cur;prior[k]=TRUE;}
        }
        if(reason==RT_GAP){
          guint64 now_gap=gst_util_get_timestamp();
          fprintf(stderr,"C545D_START_GATE_GAP,track=%u,rows=%u,prior=%u,elapsed_ns=%llu,time_ok=%u\n",
            k,gate.n[k],k<2&&prior[k]?1u:0u,(unsigned long long)(now_gap-gate.started),start_time_ok(&gate,now_gap)?1u:0u);
          fflush(stderr);
        }
        gst_clear_buffer(&normalized);
        if(reason!=RT_OK)goto done;
      }else{
        stage=6;RtResult why;GstFlowReturn flow;
#ifdef C545D_CI_NATIVE_RECEIVER_NONE
        GstSegment shifted;
        if(!none_live_segment(&segs[k],b,origin_bias,&shifted)){reason=RT_RANGE;goto done;}
        C545dRtAdmission ar=c545d_retime_admit(&clock,k,1,&shifted,b,drain.origin,src[k],limits[k],bytes[k],&why,&flow);
#else
        C545dRtAdmission ar=c545d_retime_admit(&clock,k,1,&segs[k],b,drain.origin,src[k],limits[k],bytes[k],&why,&flow);
#endif
        reason=why;
        if(ar==C545D_RT_FULL){
          if(!full_since[k])full_since[k]=now;
          if(now-full_since[k]>3*GST_SECOND)goto done;
          continue;
        }
        if(ar!=C545D_RT_PUSHED){
          if(ar!=C545D_RT_REJECT||why!=RT_DOMAIN||drain.bytes)goto done;
          NtpAudit n;
          if(audit_ntp(b,&n)!=RT_DOMAIN)goto done;
          report_meta(b,k,4,a[k].seen,&n);
          domain_stop=TRUE;domain_track=k;
          checkpoint("domain_stop_admission");
          for(guint j=0;j<3;j++){
            if(pending[j]){gst_sample_unref(pending[j]);pending[j]=NULL;discarded++;}
            if(!eos[j]&&gst_app_src_end_of_stream(src[j])!=GST_FLOW_OK)goto done;
            eos[j]=TRUE;
          }
          break;
        }
        full_since[k]=0;sent[k]++;
      }
      gst_sample_unref(pending[k]);pending[k]=NULL;progress=TRUE;
    }
    if(!active&&gate_started){
      stage=4;track=3;
#ifdef C545D_CI_NATIVE_RECEIVER_NONE
      reason=none_start_activate(&gate,gst_util_get_timestamp(),&clock,&batch,&origin_bias);
#else
      reason=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);
#endif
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
  for(guint k=0;k<2;k++){
    fprintf(stderr,"C545D_NATIVE_SR_LATCH_CENSUS,track=%u,attempted=%u,fixed=%u,rejected=%u\n",k,attr[k].attempted,attr[k].fixed,attr[k].rejected);
    attr_clear(&attr[k]);
  }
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
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");if(!proof_selftest()||!au_proof_selftest()||!latch_boundary_selftest()){gst_deinit();return 4;}
#ifdef C545D_CI_NATIVE_RECEIVER_NONE
  if(!none_origin_selftest()){gst_deinit();return 4;}
#endif
  fprintf(stderr,"C545D_NATIVE_AU_SELFTEST_PASS,negative=11,wrap=1\n");fflush(stderr);
  puts("C545D_NATIVE_START_PROOF_SELFTEST_PASS,negative=9,wrap=1");gboolean ok=run(argv[1],FALSE);checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");if(!ok)return 3;
  puts("C545D_NATIVE_SR_LATCH_WORKER_PASS,tracks=3,rtsp=1,eos=1,real_camera=0,production_integrated=0");
  return 0;
}
