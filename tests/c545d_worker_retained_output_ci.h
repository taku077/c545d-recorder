/* Hosted-only continuation of the existing worker's actual input.
 * Old output must already be EOS/NULL. One input owner and clock domain.
 * Before reservation, reject to legacy teardown/retry. After reservation,
 * never reuse the old epoch or silently retry this experimental path. */
#ifndef C545D_WORKER_RETAINED_OUTPUT_CI_H
#define C545D_WORKER_RETAINED_OUTPUT_CI_H
#include "c545d_same_input_handoff_ci.h"
#include "c545d_retained_audio_fifo_ci.h"
#include <windows.h>

/* Windows hosted-only alternative to full-file reads in the hold window.
 * A read-only handle denying write/delete is protection, NOT a pre-hold hash.
 * Hold it until deferred content verification; never claim hash_verified. */
static gboolean retained_guard_open(const gchar *prefix,guint id,HANDLE *guard,BY_HANDLE_FILE_INFORMATION *info){
  gchar *path=g_strdup_printf("%s%010u.mp4",prefix,id);
  gunichar2 *wide=g_utf8_to_utf16(path,-1,NULL,NULL,NULL);g_free(path);
  if(!wide)return FALSE;
  HANDLE h=CreateFileW((LPCWSTR)wide,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
  if(h==INVALID_HANDLE_VALUE){g_free(wide);return FALSE;}
  gboolean ok=GetFileType(h)==FILE_TYPE_DISK&&GetFileInformationByHandle(h,info)&&
    !(info->dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&
    (info->nFileSizeHigh||info->nFileSizeLow);
  const DWORD accesses[2]={GENERIC_WRITE,DELETE};
  for(guint k=0;ok&&k<2;k++){
    HANDLE probe=CreateFileW((LPCWSTR)wide,accesses[k],FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,0,NULL);
    DWORD error=probe==INVALID_HANDLE_VALUE?GetLastError():ERROR_SUCCESS;
    if(probe!=INVALID_HANDLE_VALUE)CloseHandle(probe);
    if(error!=ERROR_SHARING_VIOLATION)ok=FALSE;
  }
  g_free(wide);
  if(!ok){CloseHandle(h);return FALSE;}
  *guard=h;
  fprintf(stderr,"C545D_WORKER_FILE_GUARD,id=%u,write_denied=1,delete_denied=1,content_read=0,publication=0\n",id);fflush(stderr);
  return TRUE;
}
/* Metadata only: the same open handles must remain live, with unchanged
 * file identity, size and write time. No content read or hash assertion. */
static gboolean retained_post_guard_metadata(HANDLE guards[4],const BY_HANDLE_FILE_INFORMATION info[4],
    guint64 n){
  gboolean ok=n>=1&&n<=4;
  for(guint i=0;ok&&i<n;i++){
    BY_HANDLE_FILE_INFORMATION now={0};
    const BY_HANDLE_FILE_INFORMATION *b=&info[i];
    ok=guards[i]!=INVALID_HANDLE_VALUE&&GetFileInformationByHandle(guards[i],&now)&&
      now.dwVolumeSerialNumber==b->dwVolumeSerialNumber&&
      now.nFileIndexHigh==b->nFileIndexHigh&&now.nFileIndexLow==b->nFileIndexLow&&
      now.nFileSizeHigh==b->nFileSizeHigh&&now.nFileSizeLow==b->nFileSizeLow&&
      CompareFileTime(&now.ftLastWriteTime,&b->ftLastWriteTime)==0;
  }
  return ok;
}
static void retained_post_guard_report(guint64 n,const gchar *stage,gboolean ok){
  fprintf(stderr,"C545D_POST_REJECT_GUARD_CHECK,stage=%s,count=%llu,pass=%u,hash_verified=0,publication=0\n",
    stage,(unsigned long long)n,(guint)ok);fflush(stderr);
}
static gboolean retained_post_guard_check(HANDLE guards[4],const BY_HANDLE_FILE_INFORMATION info[4],
    guint64 n,const gchar *stage){
  gboolean ok=retained_post_guard_metadata(guards,info,n);
  retained_post_guard_report(n,stage,ok);
  return ok;
}
static gchar *retained_guard_digest(HANDLE h,const BY_HANDLE_FILE_INFORMATION *before){
  BY_HANDLE_FILE_INFORMATION after={0};
  GChecksum *sum=g_checksum_new(G_CHECKSUM_SHA256);if(!sum)return NULL;
  guchar block[65536];DWORD got=0;guint64 total=0;
  gboolean ok=TRUE;
  do {
    if(!ReadFile(h,block,sizeof block,&got,NULL)){ok=FALSE;break;}
    if(got){g_checksum_update(sum,block,(gssize)got);total+=got;}
  }while(got);
  guint64 expected=((guint64)before->nFileSizeHigh<<32)|before->nFileSizeLow;
  ok=ok&&total==expected&&GetFileInformationByHandle(h,&after)&&
    before->dwVolumeSerialNumber==after.dwVolumeSerialNumber&&
    before->nFileIndexHigh==after.nFileIndexHigh&&before->nFileIndexLow==after.nFileIndexLow&&
    before->nFileSizeHigh==after.nFileSizeHigh&&before->nFileSizeLow==after.nFileSizeLow&&
    CompareFileTime(&before->ftLastWriteTime,&after.ftLastWriteTime)==0;
  gchar *digest=ok?g_strdup(g_checksum_get_string(sum)):NULL;g_checksum_free(sum);return digest;
}

/* The outer graph owner receives these handles only after clean new output
 * EOS/NULL. It verifies content after its actual input/old output NULL. */
typedef struct {
  guint count;
  gboolean refused,terminal_expiry,terminal_sr_refusal;
  HANDLE handles[4];
  BY_HANDLE_FILE_INFORMATION info[4];
} RetainedGuardAudit;
static gboolean retained_guard_finish(RetainedGuardAudit *a,gboolean quiesced){
  gboolean ok=quiesced&&a->count>0&&a->count<=4;
  fprintf(stderr,"C545D_WORKER_FILE_GUARD_AUDIT_BEGIN,graphs_null=%u,count=%u,publication=0\n",(guint)quiesced,a->count);fflush(stderr);
  for(guint i=0;i<a->count;i++){
    if(ok){
      gchar *digest=retained_guard_digest(a->handles[i],&a->info[i]);
      if(!digest)ok=FALSE;
      else{
        fprintf(stderr,"C545D_WORKER_FILE_GUARD_HASH,id=%u,sha256=%s,identity_unchanged=1,publication=0\n",i,digest);fflush(stderr);g_free(digest);
      }
    }
    if(!CloseHandle(a->handles[i]))ok=FALSE;
  }
  a->count=0;
  fprintf(stderr,"C545D_WORKER_FILE_GUARD_AUDIT_END,pass=%u,handles_retained=0,publication=0\n",(guint)ok);fflush(stderr);
  return ok;
}

static gboolean retained_input_ok(GstBus *bus,GstElement *sink[3],gboolean holding){
  GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
  if(m){
    if(!g_strcmp0(g_getenv("C545D_CI_NATURAL_CUSTODY"),"1"))
      fprintf(stderr,"C545D_NATURAL_INPUT_REFUSAL,bus_error=%u,bus_eos=%u,publication=0\n",
        (guint)(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR),(guint)(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS));
    gst_message_unref(m);return FALSE;
  }
  for(guint k=0;k<3;k++){
    guint64 dropped=0;g_object_get(sink[k],"dropped",&dropped,NULL);
    gboolean eos=!dropped&&gst_app_sink_is_eos(GST_APP_SINK(sink[k]));
    guint64 level=holding&&!dropped&&!eos?gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k])):0;
    if(dropped||eos||(holding&&level>=8)){
      if(!g_strcmp0(g_getenv("C545D_CI_NATURAL_CUSTODY"),"1"))
        fprintf(stderr,"C545D_NATURAL_INPUT_REFUSAL,track=%u,dropped=%llu,eos=%u,holding=%u,level=%llu,publication=0\n",
          k,(unsigned long long)dropped,(guint)eos,(guint)holding,(unsigned long long)level);
      return FALSE;
    }
  }
  return TRUE;
}
/* Pinned 1.28.8 TCP loop: EOF posts RESOURCE/READ warning; other
 * receive errors post RESOURCE/READ error. Require the exact owned RTSP
 * source and interleaved-loop diagnostic. A generic EOS or queue/drop
 * symptom alone does not authorize a transport retry. CI-only candidate. */
typedef struct {
  guint read_error_mask,transport_mask,followup_mask,other_errors,eos_mask,drop_mask;
} RetainedTransportEvidence;
static gint retained_postclaim_input(GstBus *bus,GstElement *w,GstElement *t,GstElement *sink[3],
    RetainedTransportEvidence *proof){
  GstMessage *m;gboolean changed=FALSE;
  while((m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS|GST_MESSAGE_WARNING))){
    GstMessageType type=GST_MESSAGE_TYPE(m);
    if(type==GST_MESSAGE_EOS){proof->eos_mask|=8;changed=TRUE;}
    else{
      GError *err=NULL;gchar *debug=NULL;
      if(type==GST_MESSAGE_ERROR)gst_message_parse_error(m,&err,&debug);
      else gst_message_parse_warning(m,&err,&debug);
      guint owner=GST_MESSAGE_SRC(m)==GST_OBJECT(w)?1u:GST_MESSAGE_SRC(m)==GST_OBJECT(t)?2u:0u;
      gboolean resource=err&&err->domain==GST_RESOURCE_ERROR&&err->code==GST_RESOURCE_ERROR_READ;
      gboolean tcp_loop=debug&&strstr(debug,"gst_rtspsrc_loop_interleaved");
      gboolean receive=debug&&strstr(debug,"Could not receive message.");
      gboolean eof=debug&&strstr(debug,"The server closed the connection.");
      gboolean read=owner&&resource&&tcp_loop&&(type==GST_MESSAGE_ERROR?receive:eof);
      const GstStructure *details=NULL;gint flow=0;
      if(type==GST_MESSAGE_ERROR)gst_message_parse_error_details(m,&details);
      gboolean flow_error=details&&gst_structure_get_int(details,"flow-return",&flow)&&flow==GST_FLOW_ERROR;
      /* gst_rtspsrc_loop posts STREAM/FAILED after its interleaved loop
       * returned FLOW_ERROR. Only correlate this exact secondary event with
       * a preceding qualified READ error from the SAME element. */
      gboolean follow=type==GST_MESSAGE_ERROR&&owner&&(proof->read_error_mask&owner)&&
        err&&err->domain==GST_STREAM_ERROR&&err->code==GST_STREAM_ERROR_FAILED&&flow_error&&
        debug&&strstr(debug,"gst_rtspsrc_loop (")!=NULL;
      if(read){
        proof->transport_mask|=owner;
        if(type==GST_MESSAGE_ERROR)proof->read_error_mask|=owner;
      }else if(follow)proof->followup_mask|=owner;
      else if(type==GST_MESSAGE_ERROR)proof->other_errors++;
      if(read||type==GST_MESSAGE_ERROR||resource){
        fprintf(stderr,"C545D_WORKER_POSTCLAIM_BUS,owner=%u,error=%u,resource_read=%u,tcp_loop=%u,receive=%u,eof=%u,flow_error=%u,followup=%u,qualified=%u,publication=0\n",
          owner,(guint)(type==GST_MESSAGE_ERROR),(guint)resource,(guint)tcp_loop,(guint)receive,(guint)eof,
          (guint)flow_error,(guint)follow,(guint)read);fflush(stderr);
        changed=TRUE;
      }
      g_clear_error(&err);g_free(debug);
    }
    gst_message_unref(m);
  }
  for(guint k=0;k<3;k++){
    guint64 dropped=0;g_object_get(sink[k],"dropped",&dropped,NULL);
    if(dropped&&!(proof->drop_mask&(1u<<k))){proof->drop_mask|=1u<<k;changed=TRUE;}
    if(gst_app_sink_is_eos(GST_APP_SINK(sink[k]))&&!(proof->eos_mask&(1u<<k))){
      proof->eos_mask|=1u<<k;changed=TRUE;
    }
  }
  if(changed)fprintf(stderr,"C545D_WORKER_POSTCLAIM_INPUT,transport_mask=%u,read_mask=%u,followup_mask=%u,other_errors=%u,eos_mask=%u,drop_mask=%u,publication=0\n",
    proof->transport_mask,proof->read_error_mask,proof->followup_mask,proof->other_errors,proof->eos_mask,proof->drop_mask);
  if(changed)fflush(stderr);
  if(proof->other_errors||proof->drop_mask)return -1;
  if(proof->transport_mask)return 1;
  return proof->eos_mask?-1:0;
}
static gboolean retained_stop(C545dSession *session,const gchar *path){
  if(path&&g_file_test(path,G_FILE_TEST_EXISTS))c545d_session_request_stop(session,session->id);
  return c545d_session_stopped(session);
}
static gboolean retained_validate(GstSample *sample,guint k,GstCaps *caps[3],GstSegment segs[3],
    const RtClock *clock,guint64 step,guint64 *ref,guint64 *run,gboolean *cadence_only){
  if(cadence_only)*cadence_only=FALSE;
  if(!sample)return FALSE;
  GstBuffer *buf=gst_sample_get_buffer(sample),*normal=NULL,*mapped=NULL;
  GstCaps *cap=gst_sample_get_caps(sample);const GstSegment *seg=gst_sample_get_segment(sample);
  if(!buf||!seg||!check_caps(cap,k)||!gst_caps_is_equal(cap,caps[k])||!same_segment(seg,&segs[k])||
     GST_BUFFER_FLAG_IS_SET(buf,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(buf,GST_BUFFER_FLAG_CORRUPTED)||
     !GST_CLOCK_TIME_IS_VALID(GST_BUFFER_DURATION(buf))||!GST_BUFFER_DURATION(buf)||
     (k==2&&GST_BUFFER_DURATION(buf)!=40*GST_MSECOND))return FALSE;
  RtClock trial=*clock;GstSegment zero;gst_segment_init(&zero,GST_FORMAT_TIME);
  RtResult rc=normalize_raw(seg,buf,&normal);
  if(rc==RT_OK)rc=rt_buffer(&trial,k,clock->generation,&zero,normal,&mapped);
  gboolean ok=rc==RT_OK&&mapped&&trial.last_ref[k]>clock->last_ref[k]&&
    rt_distance(trial.last_ref[k]-clock->last_ref[k],step)<=START_TOL;
  if(cadence_only&&!ok&&rc==RT_OK&&mapped&&trial.last_ref[k]>clock->last_ref[k]){
    *cadence_only=TRUE;*ref=trial.last_ref[k];*run=trial.last_run[k];
  }
  if(ok){*ref=trial.last_ref[k];*run=trial.last_run[k];}
  gst_clear_buffer(&normal);gst_clear_buffer(&mapped);return ok;
}
static gint retained_audio_id(GstSample *sample){
  GstBuffer *b=gst_sample_get_buffer(sample);GstMapInfo map;gint id=-1;
  if(b&&gst_buffer_map(b,&map,GST_MAP_READ)){
    id=c545d_audio_id_read(map.data,map.size);gst_buffer_unmap(b,&map);
  }
  return id;
}
/* One serialized synthetic recovery trial per process. Preserve only the
 * owned PCM payload, never an input pool reference or a reusable proposal.
 * No clock authority, replay, publication or disk I/O in the hold window. */
static struct {
  guint8 pcm[RETAIN_AUDIO_SLOTS][C545D_AUDIO_ID_BYTES];
  guint count;
  gboolean failed;
} refused_pcm;

static void refused_take(GstSample *sample){
  if(!sample)return;
  GstBuffer *b=gst_sample_get_buffer(sample);
  guint i=refused_pcm.count;
  if(i>=RETAIN_AUDIO_SLOTS||!check_caps(gst_sample_get_caps(sample),2)||!b||
     gst_buffer_get_size(b)!=C545D_AUDIO_ID_BYTES||
     gst_buffer_extract(b,0,refused_pcm.pcm[i],C545D_AUDIO_ID_BYTES)!=C545D_AUDIO_ID_BYTES){
    refused_pcm.failed=TRUE;
    return;
  }
  refused_pcm.count++;
}

static gboolean refused_finish(void){
  const gchar *file=g_getenv("C545D_CI_REFUSED_PCM");
  /* No custody at entry: leave independent fallback readback reachable.
   * The workflow still fails missing domain coverage and partial captures. */
  if(!file||(!refused_pcm.count&&!refused_pcm.failed))return TRUE;
  guint bytes=refused_pcm.count*C545D_AUDIO_ID_BYTES;
  gboolean saved=bytes&&!g_file_test(file,G_FILE_TEST_EXISTS)&&
    g_file_set_contents(file,(const gchar *)refused_pcm.pcm,bytes,NULL);
  gchar *digest=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(const guchar *)refused_pcm.pcm,bytes);
  fprintf(stderr,"C545D_REFUSED_PCM,blocks=%u,saved=%u,error=%u,sha256=%s,admitted=0,publication=0\n",
    refused_pcm.count,(guint)saved,(guint)refused_pcm.failed,digest);
  g_free(digest);
  if(!g_strcmp0(g_getenv("C545D_CI_WIRE_CROSS_REFUSE"),"1"))
    return saved&&!refused_pcm.failed&&refused_pcm.count>=1&&refused_pcm.count<=2;
  gboolean stale=!g_strcmp0(g_getenv("C545D_CI_STALE_TRACE"),"1");
  if(!g_strcmp0(g_getenv("C545D_CI_ROLLING_SR_REFUSE"),"1"))
    return saved&&!refused_pcm.failed&&refused_pcm.count==1; /* terminal fixture only */
  if(!g_strcmp0(g_getenv("C545D_CI_NATURAL_CUSTODY"),"1"))return FALSE; /* any isolated row fails recovery */
  if(!g_strcmp0(g_getenv("C545D_CI_REFUSED_TAIL"),"1"))
    return saved&&!refused_pcm.failed&&refused_pcm.count>2&&refused_pcm.count<=RETAIN_AUDIO_SLOTS;
  return saved&&!refused_pcm.failed&&(stale?refused_pcm.count>=3:refused_pcm.count==2);
}
/* Rejection-only preflight: actual held raw samples, new EMPTY clock.
 * No sender-domain or continuity proof is established by this function.
 * TRUE/TRUE is a counterfactual arithmetic control, never permission to
 * record. Neither the old clock, owner, source nor output is touched. */
static void retained_fresh_preflight(GstSample *held[3],guint64 generation){
  StartGate gate={0};StartBatch batch={0};RtClock fresh={0};
  GstSegment zero;gst_segment_init(&zero,GST_FORMAT_TIME);
  guint64 now=gst_util_get_timestamp();
  guint mask=0,domain_denied=0,continuity_denied=0,rows=0,inferred=0;
  RtResult rc=RT_WAIT;
  start_init(&gate,generation,now);
  for(guint k=0;k<3;k++){
    GstBuffer *normal=NULL;guint64 ref=GST_CLOCK_TIME_NONE;
    if(!held[k]){rc=RT_BUFFER;break;}
    rc=normalize_raw(gst_sample_get_segment(held[k]),gst_sample_get_buffer(held[k]),&normal);
    if(rc==RT_OK)rc=start_ref(normal,&ref);
    if(rc==RT_OK&&!GST_CLOCK_TIME_IS_VALID(ref))rc=RT_WAIT;
    if(rc==RT_OK)rc=start_add(&gate,k,generation,gst_util_get_timestamp(),&zero,normal);
    gst_clear_buffer(&normal);
    if(rc!=RT_OK)break;
    mask|=1u<<k;
  }
  if(mask==7){
    RtResult denied=start_activate(&gate,gst_util_get_timestamp(),FALSE,TRUE,&fresh,&batch);
    domain_denied=denied==RT_DOMAIN&&!fresh.ready&&!fresh.seen&&!batch.n[0]&&!batch.n[1]&&!batch.n[2]&&
      gate.n[0]==1&&gate.n[1]==1&&gate.n[2]==1;
    if(domain_denied){
      denied=start_activate(&gate,gst_util_get_timestamp(),TRUE,FALSE,&fresh,&batch);
      continuity_denied=denied==RT_DOMAIN&&!fresh.ready&&!fresh.seen&&!batch.n[0]&&!batch.n[1]&&!batch.n[2]&&
        gate.n[0]==1&&gate.n[1]==1&&gate.n[2]==1;
    }
    if(domain_denied&&continuity_denied){
      rc=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&fresh,&batch);
      rows=batch.n[0]+batch.n[1]+batch.n[2];inferred=batch.inferred;
    }else rc=RT_DOMAIN;
  }
  fprintf(stderr,"C545D_REJECT_FRESH_PREFLIGHT,mask=%u,domain_denied=%u,continuity_denied=%u,arithmetic_rc=%u,rows=%u,inferred=%u,independent_domain=0,continuity_proof=0,new_admissions=0,publication=0\n",
    mask,domain_denied,continuity_denied,(guint)rc,rows,inferred);
  start_batch_clear(&batch);start_clear(&gate);fflush(stderr);
}
/* Owned shared-clock loopback only: test a fresh multi-row transaction
 * within the ORIGINAL hold deadline. No old RtClock or handoff token reuse.
 * This is a dry run: samples are never pushed or claimed by a new owner.
 * Extra pulls are experimental and must not be compared as a gap fix. */
static gboolean retained_fresh_window(GstSample *held[3],RejectSource ids[3],Attr attr[2],
    RejectRtpTrace *audio,AudioIngressTrace *ingress,C545dSession *session,const gchar *stop_path,
    GstBus *ib,GstElement *sink[3],GstCaps *caps[3],GstSegment segs[3],guint64 generation,guint64 deadline,
    FreshProof *proof,GstSample *second_held[3],RtClock *initial,guint64 *new_origin,gboolean *audio_conflict,gboolean verify_raw){
  StartGate gate={0};StartBatch batch={0};RtClock fresh={0};GstSegment zero;
  guint mask=0,second=0,source_same=0,rows=0,inferred=0,reason=0,conflict_denied=0;
  RtResult rc=RT_WAIT;
  gst_segment_init(&zero,GST_FORMAT_TIME);
  start_init(&gate,generation,gst_util_get_timestamp());
  for(guint k=0;k<3;k++){
    GstBuffer *normal=NULL;guint64 ref=GST_CLOCK_TIME_NONE;
    if(gst_util_get_timestamp()>=deadline){reason=1;goto finish;}
    if(retained_stop(session,stop_path)){reason=2;goto finish;}
    if(!ids[k].valid||!held[k]){reason=3;goto finish;}
    rc=normalize_raw(gst_sample_get_segment(held[k]),gst_sample_get_buffer(held[k]),&normal);
    if(rc==RT_OK)rc=start_ref(normal,&ref);
    if(rc==RT_OK&&!GST_CLOCK_TIME_IS_VALID(ref))rc=RT_WAIT;
    if(rc==RT_OK)rc=start_add(&gate,k,generation,gst_util_get_timestamp(),&zero,normal);
    /* Actual held audio copied header only: conflicting duplicate NTP
     * must fail canonicalization, not be selected as a new trusted epoch. */
    if(k==2&&rc==RT_OK&&ref<GST_CLOCK_TIME_NONE-1){
      GstBuffer *bad=gst_buffer_copy(normal),*ignored=NULL;GstCaps *ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
      if(bad&&ntp&&gst_buffer_add_reference_timestamp_meta(bad,ntp,ref+1,GST_CLOCK_TIME_NONE))
        conflict_denied=normalize_raw(&zero,bad,&ignored)==RT_DOMAIN&&!ignored;
      gst_clear_buffer(&ignored);gst_clear_buffer(&bad);if(ntp)gst_caps_unref(ntp);
    }
    gst_clear_buffer(&normal);
    if(rc!=RT_OK){reason=4;goto finish;}
    mask|=1u<<k;
  }
  if(!conflict_denied){reason=5;goto finish;}
  while(second!=7){
    gboolean waited=FALSE;
    if(gst_util_get_timestamp()>=deadline){reason=1;goto finish;}
    if(retained_stop(session,stop_path)){reason=2;goto finish;}
    if(!retained_input_ok(ib,sink,TRUE)){reason=6;goto finish;}
    for(guint k=0;k<3;k++)if(!(second&(1u<<k))){
      if(gst_util_get_timestamp()>=deadline){reason=1;goto finish;}
      if(retained_stop(session,stop_path)){reason=2;goto finish;}
      /* Require both second video rows before evaluating the audio
       * proposal on the guarded independent-start path. */
      if(audio_conflict&&k==2&&(second&3)!=3)continue;
      gboolean from_early=proof&&second_held&&second_held[k];
      if(verify_raw&&!from_early){reason=11;goto finish;}
      /* In the guarded independent-source first window, wait on the
       * missing appsink itself, not on a separate Windows sleep. At most
       * one timed pull per sweep; all other pulls stay nonblocking.
       * Already owned rows and the owned-only recheck never wait. */
      guint64 timeout=0;
      if(audio_conflict&&!verify_raw&&!from_early&&!waited){
        guint64 now=gst_util_get_timestamp();
        if(now>=deadline){reason=1;goto finish;}
        timeout=MIN(GST_MSECOND,deadline-now);
        waited=TRUE;
      }
      GstSample *sample=from_early?second_held[k]:gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),timeout);
      if(!sample)continue;
      /* A proof borrows from the caller's slot. Failure must leave
       * the raw sample available for isolation in original FIFO order.
       * Only the observation-only path owns a temporary reference. */
      if(proof)second_held[k]=sample;
      second|=1u<<k;
      GstBuffer *b=gst_sample_get_buffer(sample),*normal=NULL;
      const GstSegment *seg=gst_sample_get_segment(sample);
      GstCaps *cap=gst_sample_get_caps(sample);
      if(k==2&&!from_early)audio_ingress_row(ingress,1,b);
      if(!b||!seg||!cap||!gst_caps_is_equal(cap,caps[k])||!same_segment(seg,&segs[k])){
        if(!proof)gst_sample_unref(sample);
        reason=7;goto finish;
      }
      RejectSource id=k<2?reject_video_source(&attr[k],sample):reject_rtp_held(audio,sample);
      /* Hosted negative only. Change the proposed identity in a local
       * copy after a real exact join, never the packet, SR or sample. */
      if(!verify_raw&&k==2&&proof&&staged_source_same(id,ids[k])&&
         !g_strcmp0(g_getenv("C545D_CI_SECOND_SOURCE_NEGATIVE"),"1")){
        id.ssrc^=1u;
        fprintf(stderr,"C545D_SECOND_SOURCE_NEGATIVE,exact_before=1,proposal_conflict=1,new_admissions=0,publication=0\n");
      }
      if(!id.valid||id.ssrc!=ids[k].ssrc||id.session!=ids[k].session||id.rate!=ids[k].rate){
        if(!proof)gst_sample_unref(sample);
        if(audio_conflict&&k==2&&source_same==3&&id.valid&&ids[k].valid&&
           id.rate==ids[k].rate&&id.session==ids[k].session&&id.ssrc!=ids[k].ssrc)
          *audio_conflict=TRUE;
        reason=8;goto finish;
      }
      source_same|=1u<<k;
      guint64 ref=GST_CLOCK_TIME_NONE;
      rc=normalize_raw(seg,b,&normal);
      if(rc==RT_OK)rc=start_ref(normal,&ref);
      if(rc==RT_OK&&!GST_CLOCK_TIME_IS_VALID(ref))rc=RT_WAIT;
      if(rc==RT_OK)rc=start_add(&gate,k,generation,gst_util_get_timestamp(),&zero,normal);
      gst_clear_buffer(&normal);
      if(!proof)gst_sample_unref(sample);
      if(rc!=RT_OK){reason=4;goto finish;}
    }
    if(second!=7&&!waited)g_usleep(1000);
  }
  if(gst_util_get_timestamp()>=deadline){reason=1;goto finish;}
  if(retained_stop(session,stop_path)){reason=2;goto finish;}
  if(!retained_input_ok(ib,sink,TRUE)){reason=6;goto finish;}
  /* Fixture trust is the same source-side shared clock assumption as
   * ordinary startup. All six explicit references and strict per-track
   * continuity are checked by start_activate; no duration inference. */
  if(proof){
    guint64 refs[3],runs[3];
    for(guint k=0;k<3;k++){
      if(gate.n[k]!=2){reason=10;goto finish;}
      refs[k]=gate.rows[k][0].ref;runs[k]=gate.rows[k][0].run;
      for(guint j=0;j<2;j++){
        proof->ref[k][j]=gate.rows[k][j].ref;
        proof->duration[k][j]=gate.rows[k][j].duration;
      }
    }
    if(rt_begin(initial,generation,refs,runs,TRUE)!=RT_OK){reason=10;goto finish;}
  }
  rc=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&fresh,&batch);
  rows=batch.n[0]+batch.n[1]+batch.n[2];inferred=batch.inferred;
  if(rc!=RT_OK||rows!=6||inferred){reason=9;goto finish;}
  if(proof){
    /* Reuse the exact raw samples, not already-mapped StartBatch buffers.
     * Verify the ordinary live mapping against all six preflight PTS. */
    RtClock check=*initial;*new_origin=GST_CLOCK_TIME_NONE;
    for(guint k=0;k<3;k++)for(guint j=0;j<2;j++){
      GstSample *s=j?second_held[k]:held[k];
      GstBuffer *normal=NULL,*mapped=NULL;
      RtResult r=normalize_raw(gst_sample_get_segment(s),gst_sample_get_buffer(s),&normal);
      if(r==RT_OK)r=rt_buffer(&check,k,generation,&zero,normal,&mapped);
      gboolean ok=r==RT_OK&&mapped&&GST_BUFFER_PTS(mapped)==GST_BUFFER_PTS(batch.buf[k][j])&&
        check.last_ref[k]==proof->ref[k][j];
      if(ok&&j==0)*new_origin=MIN(*new_origin,GST_BUFFER_PTS(mapped));
      gst_clear_buffer(&normal);gst_clear_buffer(&mapped);
      if(!ok){reason=10;goto finish;}
    }
    if(!GST_CLOCK_TIME_IS_VALID(*new_origin)){reason=10;goto finish;}
    proof->source_same_mask=source_same;proof->explicit_mask[0]=mask;proof->explicit_mask[1]=second;
    proof->conflict_free=conflict_denied!=0;
  }
  if(gst_util_get_timestamp()>=deadline){reason=1;goto finish;}
  if(retained_stop(session,stop_path)){reason=2;goto finish;}
finish:
  fprintf(stderr,"C545D_REJECT_FRESH_WINDOW,first=%u,second=%u,source_same=%u,conflict_denied=%u,rc=%u,rows=%u,inferred=%u,reason=%u,fixture_only=1,new_admissions=0,publication=0\n",
    mask,second,source_same,conflict_denied,(guint)rc,rows,inferred,reason);
  start_batch_clear(&batch);start_clear(&gate);fflush(stderr);
  return reason==0&&rc==RT_OK&&rows==6&&!inferred;
}
/* Fixture-only prospective source evidence. Exact old/new packet-SR joins
 * and old cadence are necessary, not proof of physical sender clock truth.
 * No sample is admitted; no output state, clock or token is changed. */
static gboolean retained_prospective(GstSample *held[3],const Handoff *h,
    C545dSession *session,GstBus *ib,GstElement *sink[3],const gchar *stop_path,
    GstCaps *caps[3],GstSegment segs[3],const RtClock *clock,const guint64 dur[3],
    gint injected,Attr attr[2],RejectRtpTrace *audio,const guint64 last_raw[3]){
  Evidence v={0};
  unsigned same=0;
  for(guint k=0;k<3;k++){
    guint64 run=GST_CLOCK_TIME_NONE;
    if(!held[k]||!retained_validate(held[k],k,caps,segs,clock,
       dur[k]+(k==2?40*GST_MSECOND:0),&v.first_ref[k],&run,NULL)){
      fprintf(stderr,"C545D_PROSPECTIVE_DENIED,stage=1,track=%u,owned=%u,publication=0\n",k,(guint)(held[k]!=NULL));fflush(stderr);
      return FALSE;
    }
    if(k==2&&retained_audio_id(held[k])!=injected+1){
      fprintf(stderr,"C545D_PROSPECTIVE_DENIED,stage=2,track=2,publication=0\n");fflush(stderr);
      return FALSE;
    }
    RejectSource prev=k<2?reject_video_key(&attr[k],last_raw[k],clock->last_ref[k]):
      reject_rtp_key(audio,last_raw[k],clock->last_ref[k]);
    RejectSource next=k<2?reject_video_source(&attr[k],held[k]):reject_rtp_held(audio,held[k]);
    if(!prev.valid||!next.valid||prev.session!=next.session||prev.ssrc!=next.ssrc||prev.rate!=next.rate){
      fprintf(stderr,"C545D_PROSPECTIVE_DENIED,stage=3,track=%u,prev_valid=%u,next_valid=%u,session_same=%u,source_same=%u,rate_same=%u,publication=0\n",
        k,(guint)prev.valid,(guint)next.valid,(guint)(prev.session==next.session),(guint)(prev.ssrc==next.ssrc),(guint)(prev.rate==next.rate));fflush(stderr);
      return FALSE;
    }
    same|=1u<<k;
  }
  v.input_id=1;v.domain_id=clock->generation;v.next_generation=h->generation+1;
  v.ready_mask=same;v.continuity_proven=same==7;
  v.input_healthy=retained_input_ok(ib,sink,TRUE)&&!retained_stop(session,stop_path);
  g_mutex_lock(&session->lock);
  v.now=gst_util_get_timestamp();v.stop=session->stopped;
  gboolean ok=session->state==C545D_SESSION_GRAPH_OWNED&&handoff_preflight(h,&session->epoch,&v);
  /* Capture the actual failed transaction while its epoch is locked.
   * Emit only after unlock and only on terminal refusal. */
  C545dEpochGate denied_epoch={0};guint denied_state=0;
  if(!ok){denied_epoch=session->epoch;denied_state=session->state;}
  g_mutex_unlock(&session->lock);
  if(!ok){
    guint overlap=0,invalid=0;guint64 deficit[3]={0};
    for(guint k=0;k<3;k++){
      if(v.first_ref[k]==UINT64_MAX)invalid|=1u<<k;
      else if(v.first_ref[k]<h->end_ref[k]){overlap|=1u<<k;deficit[k]=h->end_ref[k]-v.first_ref[k];}
    }
    fprintf(stderr,"C545D_PROSPECTIVE_DENIED,stage=4,state=%u,armed=%u,consumed=%u,epoch_same=%u,phase_same=%u,reason_same=%u,accepted_same=%u,stop=%u,healthy=%u,within=%u,ready=%u,input_same=%u,domain_same=%u,next_same=%u,overlap=%u,invalid=%u,deficit_ns=%llu/%llu/%llu,publication=0\n",
      denied_state,(guint)h->armed,(guint)h->consumed,(guint)(denied_epoch.generation==h->generation),
      (guint)(denied_epoch.phase==C545D_E_DRAINING),(guint)(denied_epoch.reason==h->reason),
      (guint)!memcmp(denied_epoch.accepted,h->accepted,sizeof h->accepted),(guint)(v.stop||denied_epoch.stop_latched),
      (guint)v.input_healthy,(guint)(v.now>=h->started&&v.now-h->started<h->budget),v.ready_mask,
      (guint)(v.input_id==h->input_id),(guint)(v.domain_id==h->domain_id),(guint)(v.next_generation==h->generation+1),
      overlap,invalid,(unsigned long long)deficit[0],(unsigned long long)deficit[1],(unsigned long long)deficit[2]);fflush(stderr);
  }
  return ok;
}
/* Bind a missing proposal field before spending the only fresh authority.
 * The packet spanning the deliberate cut is required too. Never infer a
 * source from the synthetic marker, or repair a conflicting source. */
static gboolean bind_audio_span(RejectRtpTrace *trace,guint64 pts,guint64 ref,
    GstSample *first,GstSample *second,const FreshProof *fresh,guint *verified){
  if(!trace||!first||!second)return FALSE;
  RejectSource old=reject_rtp_lookup(trace,pts,ref,verified);
  if(!old.valid||old.rate!=8000||
     !staged_source_same(reject_rtp_sample(trace,first,verified),old)||
     !staged_source_same(reject_rtp_sample(trace,second,verified),old))return FALSE;
  GstBuffer *a=gst_sample_get_buffer(first),*b=gst_sample_get_buffer(second);
  if(!a||!b)return FALSE;
  RejectRtpRow span[4]={0};guint matches=0;
  g_mutex_lock(&trace->lock);
  if(!trace->overflow&&!trace->lists)for(guint j=3;j<trace->n;j++){
    RejectRtpRow *r=&trace->row[j-3];
    if(r[0].pts==pts&&r[0].ref==ref&&r[2].pts==GST_BUFFER_PTS(a)&&
       r[3].pts==GST_BUFFER_PTS(b)&&r[2].ref==fresh->ref[2][0]&&r[3].ref==fresh->ref[2][1]){
      memcpy(span,r,sizeof span);matches++;
    }
  }
  g_mutex_unlock(&trace->lock);
  if(matches!=1)return FALSE;
  for(guint j=0;j<4;j++){
    RejectRtpRow *r=&span[j];
    if(!r->valid||r->ssrc!=old.ssrc||r->rate!=8000||r->bytes!=320||
       r->seq!=((span[0].seq+j)&65535u)||(guint32)(r->tick-span[0].tick)!=320u*j||
       (j&&r->ref<=span[j-1].ref))return FALSE;
  }
  return TRUE;
}

/* Strict source trial only. Earlier lookups can straddle a blocking audio
 * pull and the file guards. Rejoin the entire owned prefix to the live SR
 * history after both, then pin both SR revisions across the epoch swap.
 * No sample pulls, session calls or I/O while both SR locks are held. */
typedef struct { SrState *sr[2]; guint64 version[2]; } ReservationSr;

static gboolean reservation_rejoin(ReservationSr *proof,Attr attr[2],RejectRtpTrace *trace,
    const guint64 old_pts[3],const RtClock *old,RejectSource expected[3],
    GstSample *first[3],GstSample *second[3],RetainedAudioFifo *extra){
  if(!trace||!attr[0].sr||!attr[1].sr||trace->sr!=attr[0].sr||
     attr[0].sr==attr[1].sr||!extra->n||extra->n>RETAIN_AUDIO_SLOTS-2||
     extra->head||extra->retired||extra->discarded)return FALSE;
  for(guint k=0;k<2;k++){
    SrState *s=proof->sr[k]=attr[k].sr;
    g_mutex_lock(&s->lock);
    proof->version[k]=s->total;
    g_mutex_unlock(&s->lock);
  }
  guint verified=0;
  for(guint k=0;k<3;k++){
    RejectSource prev=k<2?reject_video_key(&attr[k],old_pts[k],old->last_ref[k]):
      reject_rtp_lookup(trace,old_pts[k],old->last_ref[k],&verified);
    if(!staged_source_same(prev,expected[k]))return FALSE;
    for(guint j=0;j<2u+(k==2?extra->n:0u);j++){
      GstSample *sample=j==0?first[k]:j==1?second[k]:extra->slot[j-2];
      RejectSource key=k<2?reject_video_source(&attr[k],sample):reject_rtp_sample(trace,sample,&verified);
      if(!staged_source_same(key,prev))return FALSE;
    }
  }
  return verified==3u+extra->n;
}

static gboolean reservation_sr_current(const ReservationSr *proof){
  for(guint k=0;k<2;k++){
    const SrState *s=proof->sr[k];
    if(!s->total||s->total!=proof->version[k]||s->failed||s->invalid)return FALSE;
  }
  return TRUE;
}

/* Snapshot currentness under the same lock order as reservation. Do not
 * hold observer locks over GStreamer state transitions or buffer pushes. */
static gboolean reservation_sr_snapshot_current(const ReservationSr *proof){
  if(!proof->sr[0]||!proof->sr[1]||proof->sr[0]==proof->sr[1])return FALSE;
  g_mutex_lock(&proof->sr[0]->lock);
  g_mutex_lock(&proof->sr[1]->lock);
  gboolean current=reservation_sr_current(proof);
  g_mutex_unlock(&proof->sr[1]->lock);
  g_mutex_unlock(&proof->sr[0]->lock);
  return current;
}

/* Numeric provenance of the actual accepted prefix plus still-owned rows.
 * No retained media reference, no replay and no authorization of a new clock. */
typedef struct {guint64 pts,ref;} PartialSrRow;
typedef struct {
  PartialSrRow row[3][RETAIN_AUDIO_SLOTS+1];
  guint n[3];
} PartialSrWitness;
typedef struct {
  ReservationSr snapshot;
  guint checked,bad_track,bad_row;
  gint result; /* 1 complete, 0 stable source denial, -1 incomplete/changed */
  guint64 at;
} PartialSrAudit;
static gboolean partial_sr_sample(PartialSrRow *row,GstSample *sample){
  GstBuffer *b=sample?gst_sample_get_buffer(sample):NULL;
  guint64 ref=GST_CLOCK_TIME_NONE;
  if(!b||!GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(b))||
     start_ref(b,&ref)!=RT_OK||!GST_CLOCK_TIME_IS_VALID(ref))return FALSE;
  *row=(PartialSrRow){GST_BUFFER_PTS(b),ref};
  return TRUE;
}
static void partial_sr_rejoin(PartialSrAudit *a,const PartialSrWitness *w,
    const ReservationSr *prior,Attr attr[2],RejectRtpTrace *trace,
    const RejectSource expected[3]){
  a->result=-1;a->checked=0;a->bad_track=3;a->bad_row=0;
  a->snapshot=*prior;
  if(!trace||!attr[0].sr||!attr[1].sr||trace->sr!=attr[0].sr||
     prior->sr[0]!=attr[0].sr||prior->sr[1]!=attr[1].sr||
     prior->sr[0]==prior->sr[1]||w->n[0]!=3||w->n[1]!=3||
     w->n[2]<4||w->n[2]>RETAIN_AUDIO_SLOTS+1)goto finish;
  for(guint k=0;k<2;k++){
    SrState *s=a->snapshot.sr[k];
    g_mutex_lock(&s->lock);a->snapshot.version[k]=s->total;g_mutex_unlock(&s->lock);
  }
  for(guint k=0;k<3;k++)for(guint j=0;j<w->n[k];j++){
    const PartialSrRow *row=&w->row[k][j];
    if(!GST_CLOCK_TIME_IS_VALID(row->pts)||!GST_CLOCK_TIME_IS_VALID(row->ref))goto finish;
    guint verified=0;
    RejectSource key=k<2?reject_video_key(&attr[k],row->pts,row->ref):
      reject_rtp_lookup(trace,row->pts,row->ref,&verified);
    a->checked++;
    if(!staged_source_same(key,expected[k])){
      a->bad_track=k;a->bad_row=j;
      if(reservation_sr_snapshot_current(&a->snapshot))a->result=0;
      goto finish;
    }
  }
  if(reservation_sr_snapshot_current(&a->snapshot))a->result=1;
 finish:
  a->at=gst_util_get_timestamp();
}

#include "c545d_prefix_sr_ci.h"

/* Finite fixture: rejoin the latest accepted raw key for each track and
 * the next candidate when the observer revision changes after FIFO retirement.
 * No old sample refs, new clock, or lock across enqueue. */
static void rolling_sr_rejoin(PartialSrAudit *a,const ReservationSr *prior,
    const PartialSrRow frontier[3],guint k,const PartialSrRow *candidate,
    Attr attr[2],RejectRtpTrace *trace,const RejectSource expected[3]){
  a->result=-1;a->checked=0;a->bad_track=3;a->bad_row=4;
  a->snapshot=*prior;
  ReservationSr *next=&a->snapshot;
  if(k>=3||!trace||!next->sr[0]||!next->sr[1]||
     next->sr[0]==next->sr[1]||trace->sr!=next->sr[0]||
     attr[0].sr!=next->sr[0]||attr[1].sr!=next->sr[1])goto finish;
  for(guint j=0;j<2;j++){
    SrState *s=next->sr[j];g_mutex_lock(&s->lock);
    next->version[j]=s->total;g_mutex_unlock(&s->lock);
  }
  for(guint j=0;j<4;j++){
    guint track=j<3?j:k;
    const PartialSrRow *row=j<3?&frontier[j]:candidate;
    if(!GST_CLOCK_TIME_IS_VALID(row->pts)||!GST_CLOCK_TIME_IS_VALID(row->ref))goto finish;
    guint verified=0;
    RejectSource id=track<2?reject_video_key(&attr[track],row->pts,row->ref):
      reject_rtp_lookup(trace,row->pts,row->ref,&verified);
    a->checked++;
    if(!staged_source_same(id,expected[track])){
      a->bad_track=track;a->bad_row=j;
      if(reservation_sr_snapshot_current(next))a->result=0;
      goto finish;
    }
  }
  if(reservation_sr_snapshot_current(next))a->result=1;
 finish:
  a->at=gst_util_get_timestamp();
}

#include "c545d_triplet_commit_ci.h"
#include "c545d_active_prefix_gate_ci.h"
typedef struct {
  C545dSession *session;
  const gchar *path;
  GstBus *bus;
  GstElement **sink;
} RetainedHealth;
static gboolean retained_healthy(gpointer data){
  RetainedHealth *h=data;
  return !retained_stop(h->session,h->path)&&retained_input_ok(h->bus,h->sink,TRUE);
}

/* Actual new audio SR relative to the reserved observer revision.
 * No SR synthesis or edit here. A sender request is not evidence. */
static gboolean late_sr_relation(const ReservationSr *p,RejectSource id,guint64 requested,
    guint64 deadline,SrRow *old,SrRow *late,guint64 *version,guint64 *residual,gboolean compatible){
  SrState *s=p->sr[0];gboolean found=FALSE;
  if(!s||!id.valid||id.rate!=8000||id.session!=1)return FALSE;
  g_mutex_lock(&s->lock);
  guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
  if(!s->failed&&!s->invalid&&p->version[0]>begin&&p->version[0]<s->total){
    for(guint64 i=p->version[0];!found&&i<s->total;i++){
      const SrRow *b=&s->rows[i%SR_CAP];
      if(b->ssrc!=id.ssrc||b->session!=id.session||b->arrival<requested||b->arrival>=deadline)continue;
      for(guint64 j=p->version[0];j>begin;){
        const SrRow *a=&s->rows[(--j)%SR_CAP];
        guint64 x=0,y=0;
        if(a->ssrc!=id.ssrc||a->session!=id.session||a->tick==b->tick||
           a->arrival>=requested||b->arrival<a->arrival||b->arrival-a->arrival>10*GST_SECOND)continue;
        if(sr_project_rate(a,b->tick,id.rate,&x)&&sr_project_rate(b,b->tick,id.rate,&y)&&
           ((rt_distance(x,y)<=START_TOL)==compatible)){
          *old=*a;*late=*b;*version=i+1;*residual=rt_distance(x,y);found=TRUE;break;
        }
      }
    }
  }
  g_mutex_unlock(&s->lock);return found;
}

static gboolean late_sr_conflict(const ReservationSr *p,RejectSource id,guint64 requested,
    guint64 deadline,SrRow *old,SrRow *late,guint64 *version,guint64 *residual){
  return late_sr_relation(p,id,requested,deadline,old,late,version,residual,FALSE);
}

/* Fixture only. The proposal and its single recheck are both terminal.
 * Start from raw samples, including a packet observed AFTER final refusal.
 * Nothing in this routine accepts or mutates a Handoff. */
static gboolean independent_start(GstSample *first[3],GstSample *second[3],
    RetainedAudioFifo *extra,RejectRtpTrace *trace,Attr attr[2],AudioIngressTrace *ingress,
    const guint64 old_pts[3],const RtClock *old,GstCaps *caps[3],GstSegment segs[3],
    C545dSession *session,const gchar *stop_path,GstBus *bus,GstElement *sink[3],
    guint64 refused,guint64 deadline,guint64 generation,gint first_id,
    RtClock *initial,guint64 *origin,RejectSource *source,guint64 *arrival,
    gboolean frozen_view,guint64 *missing_at){
  guint verified=0;guint64 wait_ns=0;
  StartGate gate={0};StartBatch batch={0};RtClock mapped={0},base={0};
  GstSegment zero;gst_segment_init(&zero,GST_FORMAT_TIME);
  gboolean ok=FALSE;
  guint64 refs[3],runs[3];FreshProof span={0};
  /* Negative fixture: present only packet observations available at the
   * refusal boundary. Keep the live receiver and its trace untouched.
   * A live lookup below is an audit only and cannot authorize startup. */
  RejectRtpTrace *snapshot=NULL,*live=trace;
  if(frozen_view){
    snapshot=g_new0(RejectRtpTrace,1);
    g_mutex_init(&snapshot->lock);
    g_mutex_lock(&live->lock);
    snapshot->sr=live->sr;snapshot->overflow=live->overflow;snapshot->lists=live->lists;
    for(guint i=0;i<live->n;i++)if(live->row[i].arrival<=refused)
      snapshot->row[snapshot->n++]=live->row[i];
    g_mutex_unlock(&live->lock);
    trace=snapshot;
  }
  start_init(&gate,generation,refused);
  for(guint k=0;k<3;k++){
    RejectSource prev=k<2?reject_video_key(&attr[k],old_pts[k],old->last_ref[k]):
      reject_rtp_lookup(trace,old_pts[k],old->last_ref[k],&verified);
    if(!prev.valid)goto finish;
    if(k==2)*source=prev;
    for(guint j=0;j<2||(k==2&&!*arrival);j++){
      if(gst_util_get_timestamp()>=deadline||retained_stop(session,stop_path)||
         !retained_input_ok(bus,sink,TRUE))goto finish;
      GstSample *s=j?second[k]:first[k];
      if(j>=2&&j-2<extra->n){
        /* Already owned at old output closure. Never repull or skip it. */
        s=extra->slot[j-2];
      }else if(j>=2){
        if(j>=RETAIN_AUDIO_SLOTS)goto finish;
        guint64 pull_start=gst_util_get_timestamp();
        do{
          if(gst_util_get_timestamp()>=deadline||retained_stop(session,stop_path)||
             !retained_input_ok(bus,sink,TRUE))goto finish;
          s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[2]),GST_MSECOND);
        }while(!s);
        wait_ns+=gst_util_get_timestamp()-pull_start;
        audio_ingress_row(ingress,1,gst_sample_get_buffer(s));
        if(!retained_audio_append(extra,&s)){gst_sample_unref(s);goto finish;}
        s=extra->slot[j-2]; /* empty on entry, no retire before claim */
      }
      if(!s||!gst_sample_get_caps(s)||!gst_caps_is_equal(gst_sample_get_caps(s),caps[k])||
         !gst_sample_get_segment(s)||!same_segment(gst_sample_get_segment(s),&segs[k]))goto finish;
      RejectSource key=k<2?reject_video_source(&attr[k],s):reject_rtp_sample(trace,s,&verified);
      if(!staged_source_same(key,prev)){
        if(snapshot&&k==2&&j>=2&&!key.valid&&staged_source_same(reject_rtp_held(live,s),prev)){
          GstBuffer *raw=gst_sample_get_buffer(s);
          guint64 rr=GST_CLOCK_TIME_NONE,at=0;guint n=0;
          if(raw&&start_ref(raw,&rr)==RT_OK){
            g_mutex_lock(&live->lock);
            for(guint i=0;i<live->n;i++){
              RejectRtpRow *r=&live->row[i];
              if(r->valid&&r->pts==GST_BUFFER_PTS(raw)&&r->ref==rr){at=r->arrival;n++;}
            }
            g_mutex_unlock(&live->lock);
          }
          if(n==1&&at>refused&&at<deadline){
            *missing_at=gst_util_get_timestamp();
            fprintf(stderr,"C545D_STALE_EVIDENCE,reason=missing_packet,live_exact=1,extra=%u,delta_ns=%llu,publication=0\n",
              extra->n,(unsigned long long)(at-refused));
          }
        }
        goto finish;
      }
      GstBuffer *b=gst_sample_get_buffer(s),*normal=NULL;
      if(!b||normalize_raw(&segs[k],b,&normal)!=RT_OK){gst_clear_buffer(&normal);goto finish;}
      RtResult rc=start_add(&gate,k,generation,gst_util_get_timestamp(),&zero,normal);
      gst_clear_buffer(&normal);
      if(rc!=RT_OK)goto finish;
      guint64 ref=gate.rows[k][j].ref;
      if(!GST_CLOCK_TIME_IS_VALID(ref))goto finish;
      if(!j){refs[k]=ref;runs[k]=gate.rows[k][j].run;}
      if(k!=2)continue;
      if(retained_audio_id(s)!=first_id+(gint)j||GST_BUFFER_DURATION(b)!=40*GST_MSECOND)goto finish;
      if(j<2){span.ref[2][j]=ref;continue;}
      guint found=0;guint64 at=0;
      g_mutex_lock(&trace->lock);
      if(!trace->overflow&&!trace->lists)for(guint i=1;i<trace->n;i++){
        RejectRtpRow *r=&trace->row[i],*p=r-1;
        if(r->pts==GST_BUFFER_PTS(b)&&r->ref==ref&&r->valid&&p->valid&&
           p->ref==gate.rows[k][j-1].ref&&p->ssrc==prev.ssrc&&r->ssrc==prev.ssrc&&
           r->rate==8000&&r->bytes==320&&r->seq==((p->seq+1u)&65535u)&&
           (guint32)(r->tick-p->tick)==320u&&r->ref>=p->ref&&r->ref-p->ref>=40*GST_MSECOND){
          found++;at=r->arrival;
        }
      }
      g_mutex_unlock(&trace->lock);
      if(found!=1)goto finish;
      if(at>refused&&at<deadline)*arrival=at;
    }
  }
  if(!*arrival||gate.n[2]!=2+extra->n||!bind_audio_span(trace,old_pts[2],old->last_ref[2],first[2],second[2],&span,&verified)||
     rt_begin(&base,generation,refs,runs,TRUE)!=RT_OK||
     start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&mapped,&batch)!=RT_OK||
     batch.inferred||batch.n[0]!=2||batch.n[1]!=2||batch.n[2]!=2+extra->n)goto finish;
  *origin=GST_CLOCK_TIME_NONE;
  for(guint k=0;k<3;k++)*origin=MIN(*origin,GST_BUFFER_PTS(batch.buf[k][0]));
  *initial=base;
  ok=GST_CLOCK_TIME_IS_VALID(*origin)&&gst_util_get_timestamp()<deadline;
finish:
  if(snapshot){g_mutex_clear(&snapshot->lock);g_free(snapshot);}
  fprintf(stderr,"C545D_FINAL_LOOKUPS,verified=%u,pull_us=%llu,publication=0\n",verified,(unsigned long long)(wait_ns/GST_USECOND));
  fprintf(stderr,"C545D_FINAL_WINDOW,pass=%u,extra=%u,post_packet=%u,rows=%u/%u/%u,elapsed_us=%llu,publication=0\n",
    (guint)ok,extra->n,(guint)(*arrival!=0),gate.n[0],gate.n[1],gate.n[2],
    (unsigned long long)((gst_util_get_timestamp()-refused)/GST_USECOND));
  start_batch_clear(&batch);start_clear(&gate);return ok;
}

/* A prepared graph is only a NULL, empty object tree, never a writer.
 * The owner moves its single reference into the worker, or destroys it unused. */
static gboolean retained_unstarted_output(GstElement *out){
  GstState state=GST_STATE_VOID_PENDING,pending=GST_STATE_VOID_PENDING;
  if(!out||gst_element_get_state(out,&state,&pending,0)!=GST_STATE_CHANGE_SUCCESS||
     state!=GST_STATE_NULL||pending!=GST_STATE_VOID_PENDING)return FALSE;
  const gchar *names[3]={"o0","o1","o2"};
  for(guint k=0;k<3;k++){
    GstElement *e=gst_bin_get_by_name(GST_BIN(out),names[k]);
    if(!e)return FALSE;
    gboolean empty=GST_IS_APP_SRC(e)&&!gst_app_src_get_current_level_buffers(GST_APP_SRC(e))&&
      !gst_app_src_get_current_level_bytes(GST_APP_SRC(e));
    gst_object_unref(e);if(!empty)return FALSE;
  }
  return TRUE;
}

/* Static NULL-graph configuration for the explicit late-wire fixture.
 * No file creation, caps derived from live input, ownership or state change.
 * Share the exact old output limits and re-read them on claim. */
static const guint64 retained_output_limits[3]={8,8,64};
static const guint64 retained_output_bytes[3]={16777216,16777216,262144};
static gboolean retained_prepare_late_static(GstElement *out,const gchar *old_path){
  if(!retained_unstarted_output(out)||!old_path||!g_str_has_suffix(old_path,"%010d.mp4"))return FALSE;
  gchar *dir=g_path_get_dirname(old_path),*root=g_path_get_dirname(dir);
  gchar *prefix=g_build_filename(root,"restored","segment-",NULL),*pattern=g_strconcat(prefix,"%010d.mp4",NULL);
  GstElement *mux=gst_bin_get_by_name(GST_BIN(out),"mux");
  gboolean ok=c545d_bind_native_output(mux,pattern);
  const gchar *names[3]={"o0","o1","o2"};
  for(guint k=0;ok&&k<3;k++){
    GstElement *e=gst_bin_get_by_name(GST_BIN(out),names[k]);
    if(!e||!GST_IS_APP_SRC(e))ok=FALSE;
    else{
      GstAppSrc *s=GST_APP_SRC(e);
      gst_app_src_set_max_buffers(s,retained_output_limits[k]);
      gst_app_src_set_max_bytes(s,retained_output_bytes[k]);
      ok=gst_app_src_get_max_buffers(s)==retained_output_limits[k]&&
        gst_app_src_get_max_bytes(s)==retained_output_bytes[k];
    }
    gst_clear_object(&e);
  }
  gst_clear_object(&mux);g_free(pattern);g_free(prefix);g_free(root);g_free(dir);
  return ok&&retained_unstarted_output(out);
}

/* Return 0: declined before ownership change (legacy fallback);
 * 1: new owner, actual AV output EOS/NULL and exact finite coverage;
 * guarded content audit remains mandatory in the outer cleanup;
 * 2: qualified transport cut, accepted prefix drained; outer owner must
 * prove NULL and seal before the ordinary session retry may run;
 * -1: ownership changed but trial failed (no automatic legacy retry). */
/* Fixed-size, first-triplet timing only. No media refs, no I/O until the
 * original hold has completed or the worker has already declined it. */
typedef struct {
  guint attempts,full,accepted;
  gint result;
  guint64 first_attempt_us,last_attempt_us,last_return_us,identity_done_us;
} RetainedFirstTiming;
static void retained_first_timing_report(const RetainedFirstTiming rows[3]){
  for(guint k=0;k<3;k++){
    const RetainedFirstTiming *r=&rows[k];
    fprintf(stderr,"C545D_NATURAL_FIRST_TIMING,track=%u,attempts=%u,full=%u,accepted=%u,result=%d,first_attempt_us=%llu,last_attempt_us=%llu,last_return_us=%llu,identity_done_us=%llu,publication=0\n",
      k,r->attempts,r->full,r->accepted,r->attempts?r->result:-1,
      (unsigned long long)r->first_attempt_us,(unsigned long long)r->last_attempt_us,
      (unsigned long long)r->last_return_us,(unsigned long long)r->identity_done_us);
  }
}
/* Capture actual admitted identity before releasing the sample, but do not
 * perform diagnostic stderr I/O during the original hold. Only the
 * independent-source fixture uses this bounded numeric journal.
 * Two rows per video and at most RETAIN_AUDIO_SLOTS audio rows. */
typedef struct {
  guint k,phase;
  gint id;
  guint64 generation,row,pts,duration;
} RetainedIdentityRow;
typedef struct {
  RetainedIdentityRow row[RETAIN_AUDIO_SLOTS+4];
  guint n;
} RetainedIdentityJournal;
static void retained_identity_capture(RetainedIdentityJournal *j,GstSample *sample,
    GstCaps *cap,guint k,guint64 generation,guint64 row,guint64 pts){
  GstBuffer *b=gst_sample_get_buffer(sample);
  RetainedIdentityRow *r=&j->row[j->n++];
  r->k=k;r->phase=row?1:0;r->id=-1;r->generation=generation;
  r->row=row;r->pts=pts;r->duration=GST_BUFFER_DURATION(b);
  if(k==2)r->id=retained_audio_id(sample);
  else{
    guint v=0;
    GstSample *probe=b&&cap?gst_sample_new(b,cap,NULL,NULL):NULL;
    if(probe){
      if(barcode(probe,k,&v))r->id=(gint)(v-k*512);
      gst_sample_unref(probe);
    }
  }
}
static void retained_identity_flush(RetainedIdentityJournal *j){
  for(guint i=0;i<j->n;i++){
    const RetainedIdentityRow *r=&j->row[i];
    if(r->k==2)fprintf(stderr,"C545D_AUDIO_ID_ADMITTED,generation=%llu,row=%llu,phase=%u,id=%d,pts_ns=%llu,duration_ns=%llu\n",
      (unsigned long long)r->generation,(unsigned long long)r->row,r->phase,r->id,
      (unsigned long long)r->pts,(unsigned long long)r->duration);
    else fprintf(stderr,"C545D_VIDEO_ID_ADMITTED,generation=%llu,track=%u,row=%llu,phase=%u,id=%d,pts_ns=%llu\n",
      (unsigned long long)r->generation,r->k,(unsigned long long)r->row,r->phase,r->id,(unsigned long long)r->pts);
  }
  if(j->n)fflush(stderr);
  j->n=0;
}
/* Successful ordinary independent reservation has a fixed two-line
 * diagnostic record. Its emission must not consume the remaining hold.
 * The actual decision, elapsed time and packet delta are immutable here. */
typedef struct {
  gboolean pending;
  guint extra;
  guint64 elapsed_us,packet_ns;
} RetainedReservationLog;
static void retained_reservation_flush(RetainedReservationLog *r){
  if(!r->pending)return;
  fprintf(stderr,"C545D_FINAL_RESERVATION,owner=1,stopped=0,epoch_same=1,ticket_same=1,within=1,elapsed_us=%llu,reserved=1,publication=0\n",
    (unsigned long long)r->elapsed_us);
  fprintf(stderr,"C545D_FINAL_START,spent=1,extra=%u,new_packet_ns=%llu,inferred=0,publication=0\n",
    r->extra,(unsigned long long)r->packet_ns);
  r->pending=FALSE;
}
/* Explicit wire audit only. Use actual receiver packet and SR rows under
 * their existing locks; no synthetic timestamp or change to clock authority.
 * The legacy controlled cadence arm and strict independent-source policy
 * remain separate. An absent/ambiguous anchor is not a contradiction pass. */
typedef struct {
  guint exact[2],legacy_mask,strict_denied_mask;
  guint64 residual_ns,arrival_delta_ns;
  gboolean compared,pass;
} RetainedWireCrossAudit;
static RetainedWireCrossAudit retained_wire_cross_audit(RejectRtpTrace *t,
    guint64 old_pts,guint64 old_ref,GstSample *held,RejectSource expected){
  RetainedWireCrossAudit a={0};
  GstBuffer *b=held?gst_sample_get_buffer(held):NULL;
  guint64 refs[2]={old_ref,GST_CLOCK_TIME_NONE};
  guint64 pts[2]={old_pts,b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE};
  if(!t||!t->sr||!b||!expected.valid||expected.session!=1||expected.rate!=8000||
     start_ref(b,&refs[1])!=RT_OK||!GST_CLOCK_TIME_IS_VALID(refs[0])||
     !GST_CLOCK_TIME_IS_VALID(refs[1])||!GST_CLOCK_TIME_IS_VALID(pts[0])||
     !GST_CLOCK_TIME_IS_VALID(pts[1]))return a;
  g_mutex_lock(&t->lock);g_mutex_lock(&t->sr->lock);
  SrState *s=t->sr;
  if(t->overflow||t->lists||s->invalid||s->failed||s->total>SR_CAP)goto finish;
  const SrRow *anchor[2]={0};
  for(guint k=0;k<2;k++){
    const RejectRtpRow *packet=NULL;guint packets=0;
    for(guint j=0;j<t->n;j++){
      const RejectRtpRow *r=&t->row[j];
      if(r->valid&&r->pts==pts[k]&&r->ref==refs[k]){packet=r;packets++;}
    }
    if(packets!=1||packet->ssrc!=expected.ssrc||packet->rate!=8000)goto finish;
    gboolean mixed=FALSE;
    for(guint64 i=0;i<s->total;i++){
      const SrRow *v=&s->rows[i];guint64 projected=0;
      if(v->ssrc!=packet->ssrc||v->arrival>packet->arrival||
         packet->arrival-v->arrival>10*GST_SECOND)continue;
      if(v->session!=expected.session){mixed=TRUE;continue;}
      if(sr_project_rate(v,packet->tick,packet->rate,&projected)&&projected==refs[k]){
        anchor[k]=v;a.exact[k]++;
      }
    }
    if(mixed||a.exact[k]!=1)goto finish;
    if(retained_sr_unambiguous(s,anchor[k],8000,FALSE))a.legacy_mask|=1u<<k;
    if(!retained_sr_unambiguous(s,anchor[k],8000,TRUE))a.strict_denied_mask|=1u<<k;
  }
  if(anchor[0]->tick!=anchor[1]->tick&&anchor[0]->arrival<=anchor[1]->arrival){
    guint64 p=0,q=0;
    a.arrival_delta_ns=anchor[1]->arrival-anchor[0]->arrival;
    a.compared=a.arrival_delta_ns<=10*GST_SECOND&&
      sr_project_rate(anchor[0],anchor[1]->tick,8000,&p)&&
      sr_project_rate(anchor[1],anchor[1]->tick,8000,&q);
    if(a.compared)a.residual_ns=rt_distance(p,q);
  }
  a.pass=a.compared&&a.residual_ns>START_TOL&&a.legacy_mask==3&&a.strict_denied_mask==3;
finish:
  g_mutex_unlock(&t->sr->lock);g_mutex_unlock(&t->lock);
  return a;
}
static gint worker_retained_output(const gchar *old_path,const gchar *stop_path,
    C545dSession *session,Handoff *handoff,GstBus *ib,GstElement *w,GstElement *t,GstElement *sink[3],
    GstCaps *caps[3],GstSegment segs[3],RtClock *clock,const guint64 old_dur[3],
    gint injected,C545dEpochGate *old_epoch,RetainedGuardAudit *deferred,GstElement **prepared,AudioIngressTrace *ingress,RejectRtpTrace *reject_rtp,Attr attr[2],const guint64 last_committed_raw[3],GstSample *prospective[3],GstSample *entry_second[3],GstSample *early_first[3],GstSample *early_second[3],PendingForwardHandoff *forward_ticket,RetainedAudioFifo *forward_extra){
  GstElement *out=NULL,*mux=NULL;GstBus *ob=NULL;GstAppSrc *src[3]={0};
  gboolean prebuilt=prepared&&*prepared;
  if(prebuilt){out=*prepared;*prepared=NULL;}
  GstSample *held[3]={0},*second_held[3]={0};gchar *hashes[4]={0};
  if(prospective)for(guint k=0;k<3;k++){held[k]=prospective[k];prospective[k]=NULL;}
  if(early_first&&early_second&&!prospective)for(guint k=0;k<3;k++){
    held[k]=early_first[k];early_first[k]=NULL;
    second_held[k]=early_second[k];early_second[k]=NULL;
  }
  /* This borrowed identity is valid only while held[2] owns the sample.
   * No alternate pull can substitute the original pending audio. */
  GstSample *forward_original=forward_ticket?held[2]:NULL;
  RejectSource forward_source={0};
  gint first_audio_id=injected+(forward_ticket?0:1);
  HANDLE guards[4]={INVALID_HANDLE_VALUE,INVALID_HANDLE_VALUE,INVALID_HANDLE_VALUE,INVALID_HANDLE_VALUE};
  BY_HANDLE_FILE_INFORMATION guard_info[4]={{0}};
  gboolean guard_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_FILE_GUARD"),"1");
  gboolean forward_guard_trial=!g_strcmp0(g_getenv("C545D_CI_FORWARD_GUARD"),"1");
  gboolean guard_preflight_refused=FALSE,guard_expired=FALSE,guard_sr_refused=FALSE;
  guint64 sent[3]={0},dur[3],ref[3],run[3],origin=GST_CLOCK_TIME_NONE;
  const guint64 *limits=retained_output_limits,*bytes=retained_output_bytes;
  guint64 n=session->epoch.closed_fragments,deadline=handoff->started+handoff->budget;
  gboolean reject_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_REJECT"),"1");
  gboolean fast_reject=reject_trial&&!g_strcmp0(g_getenv("C545D_CI_FAST_REJECT"),"1");
  gboolean post_reject=!g_strcmp0(g_getenv("C545D_CI_POST_REJECT"),"1");
  RetainedAudioFifo restart_rows={0};
  ReservationSr sr_proof={0},preplay_proof={0};
  RejectSource reservation_ids[3]={0};
  guint preplay_sr_result=0;gboolean preplay_sr_checked=FALSE;
  gboolean preplay_forced=FALSE,preplay_initial_current=FALSE;
  const gchar *late_sr_path=g_getenv("C545D_CI_LATE_SR_REQUEST");
  gboolean postact_wire=!g_strcmp0(g_getenv("C545D_CI_POSTACTIVATION_WIRE_REFUSE"),"1");
  gboolean partial_compatible=!g_strcmp0(g_getenv("C545D_CI_PARTIAL_WIRE_COMPATIBLE"),"1");
  gboolean partial_compatible_pass=FALSE;
  gboolean rolling_sr=partial_compatible&&!g_strcmp0(g_getenv("C545D_CI_ROLLING_SR"),"1");
  PartialSrRow rolling_frontier[3]={{GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE},
    {GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE},{GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE}};
  ReservationSr rolling_snapshot={0};
  guint rolling_rows=0,rolling_changes=0,rolling_crossed=0;
  gboolean rolling_refuse=rolling_sr&&!g_strcmp0(g_getenv("C545D_CI_ROLLING_SR_REFUSE"),"1");
  gboolean rolling_natural=rolling_refuse&&!g_strcmp0(g_getenv("C545D_CI_ROLLING_SR_NATURAL"),"1");
  gboolean rolling_observe=rolling_natural&&!g_strcmp0(g_getenv("C545D_CI_ROLLING_SR_OBSERVE"),"1");
  guint64 rolling_fault_arrival=0,rolling_fault_decision=0,rolling_fault_version=0;
  const gchar *rolling_path=g_getenv("C545D_CI_ROLLING_SR_REQUEST");
  ReservationSr rolling_arm_snapshot={0};
  guint64 rolling_request=0,rolling_request_return=0;
  gboolean rolling_denied=FALSE;
  gboolean partial_wire=partial_compatible||!g_strcmp0(g_getenv("C545D_CI_PARTIAL_WIRE_REFUSE"),"1");
  gboolean four_wire=partial_wire&&!partial_compatible&&!g_strcmp0(g_getenv("C545D_CI_FOUR_WIRE"),"1");
  guint64 four_us=0;
  gboolean partial_wire_denied=FALSE,partial_wire_current=TRUE;
  guint partial_waits=0,partial_wakes=0;
  gboolean partial_wait_installed=FALSE;
  PartialSrWitness partial_witness={0},prefix_keys={0};
  gboolean prefix_denied=FALSE;
  C545dPrefixProbe *active_prefix[3]={NULL};
  C545dPrefixKey prefix_first[3]={{0}};
  PartialSrAudit partial_before={0},partial_after={0};
  partial_before.result=partial_after.result=-1;
  gboolean partial_final_guard_pending=FALSE,partial_final_guard_ok=FALSE;
  guint partial_arm_fifo=0;
  guint64 partial_health_done=0,partial_levels_done=0,partial_guard_done=0,partial_request_return=0;
  ReservationSr postact_proof={0};
  gboolean postact_checked=FALSE,postact_initial_current=FALSE,postact_abort=FALSE,postact_zero=FALSE;
  guint postact_result=0;
  guint64 activation_return=0;
  GstStateChangeReturn activation_rc=GST_STATE_CHANGE_FAILURE,activation_observed_rc=GST_STATE_CHANGE_FAILURE;
  GstState activation_state=GST_STATE_VOID_PENDING,activation_pending=GST_STATE_VOID_PENDING;
  gboolean late_sr_requested=FALSE,late_sr_found=FALSE;
  guint64 late_sr_request_time=0,late_sr_check_time=0,late_sr_decision_time=0,late_sr_version=0,late_sr_residual=0;
  SrRow late_sr_old={0},late_sr_new={0};
  guint rejoined=0;
  gboolean sr_current=FALSE;
  gboolean natural=!g_strcmp0(g_getenv("C545D_CI_NATURAL_CUSTODY"),"1");
  gboolean restart=!g_strcmp0(g_getenv("C545D_CI_FINAL_START"),"1");
  gboolean bind_source=!g_strcmp0(g_getenv("C545D_CI_BIND_SOURCE"),"1");
  gboolean post_reject_negative=!g_strcmp0(g_getenv("C545D_CI_POST_REJECT_NEGATIVE"),"1");
  gboolean post_reject_entry=!g_strcmp0(g_getenv("C545D_CI_POST_REJECT_ENTRY"),"1");
  gboolean post_guard=guard_trial&&post_reject&&post_reject_negative&&restart&&natural;
  gboolean fresh_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_FRESH"),"1");
  gboolean cadence_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_CADENCE"),"1"),six_complete=FALSE;
  gboolean six_mode=cadence_trial||post_reject;
  FreshProof proof={0};
  gboolean cadence_control=cadence_trial&&!g_strcmp0(g_getenv("C545D_CI_WORKER_CADENCE_CONTROL"),"1");
  RtClock fresh_clock={0};RtClock *live_clock=clock;
  gboolean continue_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_CONTINUE"),"1");
  /* Exercise the existing ordinary split interval after ownership transfer.
   * The finite source and original hold/live deadlines remain unchanged. */
  gboolean retry_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_POSTCLAIM_RETRY"),"1"),retry_ready=FALSE,retry_cut=FALSE;
  gboolean stop_trial=!g_strcmp0(g_getenv("C545D_CI_WORKER_POSTCLAIM_STOP"),"1"),operator_cut=FALSE;
  const guint64 target_audio=(continue_trial||retry_trial||stop_trial)?125:50;
  guint retained=0,stage=1;gboolean reserved=FALSE,playing=FALSE,covered=FALSE,closed=FALSE,first_triplet=FALSE;
  guint64 take_us=0,first_us=0,six_us=0,final_us=0;
  guint final_extra=0,final_spent=0;
  gboolean natural_reported=FALSE;
  TripletStatus batch_status=TRIPLET_PENDING;
  RetainedFirstTiming first_timing[3]={{0}};
  /* Attribution only: fixed scalar checkpoints, emitted after terminal
   * cleanup, never from inside the timed qualification or reservation. */
  guint64 claim_timing[10]={0};
  /* Deferred diagnostic: record only already-evaluated predicates.
   * The census is emitted only in the explicit rolling-sr-observe fixture;
   * a generic graph run does not exercise this observation. */
  guint observation_gate=0,observation_proposal=0,observation_outcomes=0;
  guint observation_old=0,observation_new=0,observation_same=0;
  gboolean claim_timing_on=post_guard&&!g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1");
  /* Only the light-entry independent-source fixture may import these
   * existing video proof slots. Audio custody remains the original path. */
  gboolean early_video=claim_timing_on&&early_first&&early_second&&!prospective&&
    !cadence_trial&&!forward_ticket&&!held[2]&&!second_held[2]&&
    (!second_held[0]||held[0])&&(!second_held[1]||held[1])&&
    (held[0]||held[1]);
  RetainedIdentityJournal identity_journal={0};
  RetainedReservationLog reservation_log={0};
  gboolean wire_cross_trial=!g_strcmp0(g_getenv("C545D_CI_WIRE_CROSS_AUDIT"),"1");
  RetainedWireCrossAudit wire_cross={0};
  gboolean wire_cross_refuse=!g_strcmp0(g_getenv("C545D_CI_WIRE_CROSS_REFUSE"),"1"),wire_denied=FALSE;
  gboolean journal_identity=claim_timing_on&&!g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1");
  const gchar *hold_abort=NULL;
  SplitAudit audit={0};C545dBusGate busgate={0};C545dEpochGate next={0};
  C545dEpochReason drain_reason=C545D_E_STALL;
  RetainedTransportEvidence transport_proof={0};
  gchar *old_prefix=g_strndup(old_path,strlen(old_path)-strlen("%010d.mp4"));
  gchar *old_dir=g_path_get_dirname(old_path),*root=g_path_get_dirname(old_dir);
  gchar *prefix=g_build_filename(root,"restored","segment-",NULL),*path=g_strconcat(prefix,"%010d.mp4",NULL);
  memcpy(dur,old_dur,sizeof dur);
  if(!handoff->armed||injected<0||n<1||n>4||(forward_ticket&&
       (handoff!=&forward_ticket->hold||!cadence_trial||cadence_control||!forward_original||
        prospective||!early_first||!early_second||!forward_extra||forward_extra->n>RETAIN_AUDIO_SLOTS-2||
        (forward_extra->n&&!second_held[2])))||(!forward_ticket&&forward_extra)||(guard_trial&&((reject_trial&&!post_guard)||!deferred||deferred->count))||
     ((retry_trial||stop_trial)&&(!guard_trial||continue_trial||reject_trial))||
     ((early_first||early_second)&&!early_video&&(!early_first||!early_second||!cadence_trial||prospective))||
     (forward_guard_trial&&(!guard_trial||!forward_ticket||!cadence_trial||cadence_control))||
     (retry_trial&&stop_trial)||((fresh_trial||cadence_trial)&&(reject_trial||(guard_trial&&!forward_guard_trial)||continue_trial||retry_trial||stop_trial))||(fresh_trial&&cadence_trial)||retained_stop(session,stop_path))goto done;
  gboolean claim_abort=!g_strcmp0(g_getenv("C545D_CI_NATURAL_CLAIM_ABORT"),"1");
  gboolean claim_expiry=!g_strcmp0(g_getenv("C545D_CI_NATURAL_CLAIM_EXPIRY"),"1");
  gboolean partial_expiry=!g_strcmp0(g_getenv("C545D_CI_NATURAL_PARTIAL_EXPIRY"),"1");
  if((claim_abort&&(!natural||!restart))||(claim_expiry&&!claim_abort)||
     (partial_expiry&&(!natural||!restart||claim_abort||claim_expiry)))goto done;
  gboolean natural_entry=natural&&restart&&(!claim_abort||claim_expiry)&&
    !g_strcmp0(g_getenv("C545D_CI_NATURAL_ENTRY"),"1");
  if(restart&&(!post_reject_negative||bind_source||post_reject_entry||(prospective&&!natural_entry)))goto done;
  if(bind_source&&(!post_reject||post_reject_negative||post_reject_entry))goto done;
  if(post_reject_negative&&!post_reject)goto done;
  if(post_reject_entry&&(!post_reject||post_reject_negative||!prospective||
     g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_SPLIT"),"1")))goto done;
  if(post_guard&&((claim_abort&&!claim_expiry)||bind_source||post_reject_entry||
     g_getenv("C545D_CI_STALE_TRACE")))goto done;
  if(post_reject&&(!reject_trial||fast_reject||fresh_trial||cadence_trial||(guard_trial&&!post_guard)||
      continue_trial||retry_trial||stop_trial||(prospective&&!post_reject_entry&&!natural_entry)||
      ((early_first||early_second)&&!early_video)||forward_ticket))
    goto done;
  /* Natural post-EOS backlog only. Before hashing/building, move the
   * snapshot prefix once, without waiting for pressure or adding slots.
   * Reserve at least one slot for genuinely post-refusal evidence. */
  if(natural){
    guint prior=prospective?1u:0u;
    guint pair_mask=0;
    if(entry_second)for(guint k=0;k<3;k++)if(entry_second[k]){
      if(!prior||!natural_entry||second_held[k])goto done;
      second_held[k]=entry_second[k];entry_second[k]=NULL;
      pair_mask|=1u<<k;
      if(k==2)prior=2;
    }
    if(pair_mask)fprintf(stderr,"C545D_ENTRY_PAIR_TRANSFER,mask=%u,new_admissions=0,publication=0\n",pair_mask);
    if(!restart||(second_held[2]&&prior!=2)||
       (prior?(!natural_entry||!held[0]||!held[1]||!held[2]):held[2]!=NULL)||
       !retained_input_ok(ib,sink,TRUE))goto done;
    guint64 queued=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[2]));
    if(queued>=RETAIN_AUDIO_SLOTS-prior)goto done;
    guint64 level=queued+prior;
    for(guint j=prior;j<level;j++){
      if(retained_stop(session,stop_path)||gst_util_get_timestamp()>=deadline||
         !retained_input_ok(ib,sink,TRUE))goto done;
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[2]),0);
      if(!s)goto done;
      audio_ingress_row(ingress,1,gst_sample_get_buffer(s));
      if(!j)held[2]=s;
      else if(j==1)second_held[2]=s;
      else if(!retained_audio_append(&restart_rows,&s)){gst_sample_unref(s);goto done;}
    }
    if(prior)fprintf(stderr,"C545D_NATURAL_ENTRY_CARRY,preowned=%u,post_eos_pulled=%u,total=%u,publication=0\n",
      prior,(guint)queued,(guint)level);
    fprintf(stderr,"C545D_NATURAL_CUSTODY,level=%u,first=%u,second=%u,fifo=%u,remaining=%llu,elapsed_us=%llu,publication=0\n",
      (guint)level,(guint)(held[2]!=NULL),(guint)(second_held[2]!=NULL),restart_rows.n,
      (unsigned long long)gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[2])),
      (unsigned long long)((gst_util_get_timestamp()-handoff->started)/GST_USECOND));
  }
  for(guint i=0;i<n;i++){
    if(guard_trial){
      if(gst_util_get_timestamp()>=deadline||!retained_guard_open(old_prefix,i,&guards[i],&guard_info[i]))goto done;
    }else{
      hashes[i]=closed_fixture_hash(old_prefix,i);if(!hashes[i])goto done;
      fprintf(stderr,"C545D_WORKER_TRANSFER_OLD_HASH,id=%u,sha256=%s,publication=0\n",i,hashes[i]);
    }
  }
  if(claim_timing_on)claim_timing[0]=gst_util_get_timestamp();
  stage=2;
  if(prebuilt){
    if(!post_guard||(claim_abort&&!claim_expiry)||!retained_unstarted_output(out)||
       gst_util_get_timestamp()>=deadline)goto done;
    fprintf(stderr,"C545D_RETAINED_PREBUILD_TAKE,output_null=1,queues_empty=1,elapsed_us=%llu,publication=0\n",
      (unsigned long long)((gst_util_get_timestamp()-handoff->started)/GST_USECOND));
  }else{out=build_output();if(!out)goto done;}
  mux=gst_bin_get_by_name(GST_BIN(out),"mux");ob=gst_element_get_bus(out);
  if(!mux||!ob)goto done;
  if(continue_trial){
    guint64 split_time=0;
    g_object_set(mux,"max-size-time",4*GST_SECOND,NULL);
    g_object_get(mux,"max-size-time",&split_time,NULL);
    if(split_time!=4*GST_SECOND)goto done;
  }
  gboolean prebound_static=prebuilt&&late_sr_path&&*late_sr_path;
  if(prebound_static){
    gchar *actual=NULL;
    if(!c545d_binding_null_factory(mux,"splitmuxsink"))goto done;
    g_object_get(mux,"location",&actual,NULL);
    gboolean match=!g_strcmp0(actual,path);g_free(actual);
    if(!match)goto done;
  }else if(!c545d_bind_native_output(mux,path))goto done;
  const gchar *names[3]={"o0","o1","o2"};
  for(guint k=0;k<3;k++){
    src[k]=GST_APP_SRC(gst_bin_get_by_name(GST_BIN(out),names[k]));if(!src[k])goto done;
    if(prebound_static){
      if(gst_app_src_get_max_buffers(src[k])!=limits[k]||gst_app_src_get_max_bytes(src[k])!=bytes[k])goto done;
    }else{
      gst_app_src_set_max_buffers(src[k],limits[k]);gst_app_src_set_max_bytes(src[k],bytes[k]);
    }
  }
  gst_app_src_set_caps(src[2],caps[2]);
  if(claim_timing_on)claim_timing[1]=gst_util_get_timestamp();
  stage=3;
  guint collected=0,cadence_mask=0,processed=0;
  while(collected<3){
    if(gst_util_get_timestamp()>=deadline||retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE))goto done;
    for(guint k=0;k<3;k++)if(!(processed&(1u<<k))){
      gboolean newly_pulled=!held[k];
      if(newly_pulled)held[k]=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
      if(held[k]){
        if(newly_pulled&&(reject_trial||cadence_trial)&&k==2)audio_ingress_row(ingress,1,gst_sample_get_buffer(held[k]));
        gboolean cadence_only=FALSE;
        guint64 expected=dur[k]+(k==2&&!forward_ticket?40*GST_MSECOND:0);
        gboolean valid=retained_validate(held[k],k,caps,segs,clock,expected,&ref[k],&run[k],
          (reject_trial||cadence_trial)&&k==2?&cadence_only:NULL);
        if(k==2&&retained_audio_id(held[k])!=first_audio_id)goto done;
        guint64 comparison_last_ref=clock->last_ref[k];
        if(cadence_control&&k==2){
          /* Deterministic negative comparator only. The real old clock,
           * accepted endpoint, source metadata and raw samples stay intact.
           * A genuine natural refusal is NOT this positive control. */
          const guint64 shift=20*GST_MSECOND;
          if(!valid||clock->last_ref[k]<shift||clock->last_run[k]<shift)goto done;
          guint64 normal_delta=ref[k]-clock->last_ref[k];
          RtClock shadow=*clock;
          shadow.last_ref[k]-=shift;shadow.last_run[k]-=shift;
          comparison_last_ref=shadow.last_ref[k];
          valid=retained_validate(held[k],k,caps,segs,&shadow,expected,&ref[k],&run[k],&cadence_only);
          if(valid||!cadence_only||ref[k]<handoff->end_ref[k]||
             ref[k]-comparison_last_ref!=normal_delta+shift)goto done;
          fprintf(stderr,"C545D_WORKER_CADENCE_CONTROL,track=2,normal_delta_ns=%llu,shadow_delta_ns=%llu,shift_ns=%llu,actual_clock_unchanged=1,media_unchanged=1,fixture_only=1,publication=0\n",
            (unsigned long long)normal_delta,(unsigned long long)(ref[k]-comparison_last_ref),(unsigned long long)shift);fflush(stderr);
        }
        if(!valid){
          /* Only a pure old-anchor audio cadence refusal with explicit
           * non-overlap may enter a separate fixture-only DRY RUN.
           * The original stage3 decision remains a refusal. */
          if((!reject_trial&&!cadence_trial)||k!=2||!cadence_only)goto done;
          gboolean nonoverlap=ref[k]>=handoff->end_ref[k];
          fprintf(stderr,"C545D_REJECT_OLD_CADENCE,track=2,delta_ns=%llu,expected_ns=%llu,nonoverlap=%u,old_accept=0,publication=0\n",
            (unsigned long long)(ref[k]-comparison_last_ref),(unsigned long long)expected,(guint)nonoverlap);
          fflush(stderr);
          if(!nonoverlap)goto done;
          cadence_mask|=1u<<k;
        }else{retained++;origin=MIN(origin,run[k]);}
        collected++;processed|=1u<<k;
      }
    }
    if(collected<3)g_usleep(1000);
  }
  if(claim_timing_on)claim_timing[2]=gst_util_get_timestamp();
  if(cadence_mask){
    if(cadence_mask!=4||retained!=2||gst_util_get_timestamp()>=deadline||
       retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE))goto done;
    for(guint k=0;k<3;k++)if(ref[k]<handoff->end_ref[k])goto done;
    g_mutex_lock(&session->lock);
    gboolean unchanged=session->state==C545D_SESSION_GRAPH_OWNED&&
      session->epoch.generation==handoff->generation&&!session->stopped&&
      !memcmp(session->epoch.accepted,handoff->accepted,sizeof handoff->accepted);
    g_mutex_unlock(&session->lock);
    GstState state=GST_STATE_VOID_PENDING;
    gboolean empty=gst_element_get_state(out,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL;
    for(guint k=0;k<3;k++)if(sent[k]||gst_app_src_get_current_level_buffers(src[k])||
       gst_app_src_get_current_level_bytes(src[k]))empty=FALSE;
    if(unchanged&&empty&&handoff->generation<G_MAXUINT64){
      fprintf(stderr,"C545D_REJECT_STAGE3_FRESH_SCOPE,cadence_mask=4,old_owner_unchanged=1,nonoverlap=1,new_output_null=1,new_admissions=0,publication=0\n");
      RejectSource ids[3]={0};reject_triplet_cname(attr,reject_rtp,held,ids);
      if(cadence_trial){
        /* Bind the held window to the last actually admitted raw sample
         * in each old track, not merely the two new rows to each other.
         * Exact packet/SR lookup is fail-closed on absent/ambiguous evidence. */
        guint old_mask=0,same_mask=0;
        for(guint k=0;k<3;k++){
          RejectSource prev=k<2?reject_video_key(&attr[k],last_committed_raw[k],clock->last_ref[k]):
            reject_rtp_key(reject_rtp,last_committed_raw[k],clock->last_ref[k]);
          if(prev.valid)old_mask|=1u<<k;
          if(prev.valid&&ids[k].valid&&prev.session==ids[k].session&&prev.ssrc==ids[k].ssrc&&prev.rate==ids[k].rate)same_mask|=1u<<k;
        }
        fprintf(stderr,"C545D_WORKER_CADENCE_OLD_SOURCE,old=%u,same=%u,exact_key=1,clock_truth=0,publication=0\n",old_mask,same_mask);fflush(stderr);
        if(old_mask!=7||same_mask!=7||gst_util_get_timestamp()>=deadline)goto done;
        if(wire_cross_trial){
          if(cadence_control||forward_ticket||g_strcmp0(g_getenv("C545D_CI_WORKER_SR_STEP"),"1"))goto done;
          wire_cross=retained_wire_cross_audit(reject_rtp,last_committed_raw[2],clock->last_ref[2],held[2],ids[2]);
          /* Explicit terminal control: missing evidence also stops, but
           * cannot qualify the strict contradiction refusal. */
          if(wire_cross_refuse){
            gboolean qualified=wire_cross.pass&&gst_util_get_timestamp()<deadline&&
              !retained_stop(session,stop_path)&&retained_input_ok(ib,sink,TRUE);
            g_mutex_lock(&session->lock);
            wire_denied=qualified&&session->state==C545D_SESSION_GRAPH_OWNED&&
              !session->stopped&&handoff->armed&&!handoff->consumed&&
              session->epoch.generation==handoff->generation&&
              !memcmp(session->epoch.accepted,handoff->accepted,sizeof handoff->accepted);
            handoff->armed=FALSE;handoff->consumed=TRUE;
            g_mutex_unlock(&session->lock);
            goto done;
          }
          /* Audit result never grants or changes recording ownership. The
           * parent requires it separately from the existing media oracle. */
        }
        proof.input_id=handoff->input_id;proof.domain_id=handoff->domain_id;
        proof.generation=handoff->generation+1;proof.old_cadence_mask=cadence_mask;
        /* Only the already-established owned shared-clock loopback fixture.
         * Source IDs must be independently matched on each of both rows. */
        proof.fixture_only=TRUE;proof.domain_verified=TRUE;
        if(!retained_fresh_window(held,ids,attr,reject_rtp,ingress,session,stop_path,ib,sink,caps,segs,proof.generation,deadline,
            &proof,second_held,&fresh_clock,&origin,NULL,FALSE))goto done;
        if(retained_audio_id(second_held[2])!=first_audio_id+1)goto done;
        if(forward_ticket)forward_source=ids[2];
        retained=3; /* complete first triplet; second separately accounted */
        fprintf(stderr,"C545D_WORKER_CADENCE_PREPARED,old_cadence_mask=4,rows=6,source_same=7,inferred=0,fixture_only=1,new_admissions=0,publication=0\n");fflush(stderr);
      }else retained_fresh_window(held,ids,attr,reject_rtp,ingress,session,stop_path,ib,sink,caps,segs,handoff->generation+1,deadline,NULL,NULL,NULL,NULL,NULL,FALSE);
    }
    if(!cadence_trial||retained!=3)goto done;
  }else if(cadence_trial){
    fprintf(stderr,"C545D_WORKER_CADENCE_NOT_REACHED,old_cadence_mask=0,publication=0\n");fflush(stderr);
    goto done;
  }
  if(prospective){
    gboolean rechecked=retained_prospective(held,handoff,session,ib,sink,stop_path,caps,segs,clock,dur,
      injected,attr,reject_rtp,last_committed_raw);
    fprintf(stderr,"C545D_PROSPECTIVE_RECHECK,pass=%u,fixture_only=1,new_admissions=0,publication=0\n",(guint)rechecked);fflush(stderr);
    if(!rechecked)goto done;
  }
  /* All already-owned extra audio must be checked BEFORE granting a
   * new owner, not only after the six proof rows have been admitted.
   * The FIFO is frozen in this serialized worker; use a private clock
   * and borrow the original samples. Keep the live checks at admission. */
  if(forward_ticket){
    RtClock check=fresh_clock;GstSegment zero;gst_segment_init(&zero,GST_FORMAT_TIME);
    guint verified=0;
    gboolean valid=forward_extra&&forward_extra->n<=RETAIN_AUDIO_SLOTS-2&&
      forward_extra->head<RETAIN_AUDIO_SLOTS&&forward_extra->bytes==640u*forward_extra->n;
    if(valid&&forward_extra->n){
      for(guint j=0;valid&&j<2+forward_extra->n;j++){
        if(gst_util_get_timestamp()>=deadline||retained_stop(session,stop_path)){valid=FALSE;break;}
        GstSample *sample=j==0?held[2]:j==1?second_held[2]:
          forward_extra->slot[(forward_extra->head+j-2)%RETAIN_AUDIO_SLOTS];
        if(!sample||retained_audio_id(sample)!=first_audio_id+(gint)j){valid=FALSE;break;}
        guint64 rr=0,ru=0;
        if(j>=2&&(!staged_source_same(reject_rtp_held(reject_rtp,sample),forward_source)||
           !retained_validate(sample,2,caps,segs,&check,40*GST_MSECOND,&rr,&ru,NULL))){
          valid=FALSE;break;
        }
        GstBuffer *normal=NULL,*mapped=NULL;
        RtResult rc=normalize_raw(gst_sample_get_segment(sample),gst_sample_get_buffer(sample),&normal);
        if(rc==RT_OK)rc=rt_buffer(&check,2,check.generation,&zero,normal,&mapped);
        valid=rc==RT_OK&&mapped&&GST_BUFFER_PTS(mapped)>=origin&&
          (j<2||(check.last_ref[2]==rr&&check.last_run[2]==ru));
        gst_clear_buffer(&normal);gst_clear_buffer(&mapped);
        if(valid&&j>=2)verified++;
      }
    }
    valid=valid&&verified==forward_extra->n&&gst_util_get_timestamp()<deadline&&
      !retained_stop(session,stop_path)&&retained_input_ok(ib,sink,TRUE);
    if(valid&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_PREFLIGHT_REJECT"),"1")){
      /* Hosted negative: all actual rows must first pass the real preflight.
       * Invalidate a COPY of the first extra's source proof, not its media.
       * The same source comparator must then refuse the transaction. */
      GstSample *head=retained_audio_head(forward_extra);
      GstState state=GST_STATE_VOID_PENDING;
      gboolean empty=gst_element_get_state(out,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL;
      for(guint k=0;k<3;k++)if(sent[k]||gst_app_src_get_current_level_buffers(src[k])||
         gst_app_src_get_current_level_bytes(src[k]))empty=FALSE;
      if(head&&empty){
        RejectSource actual=reject_rtp_held(reject_rtp,head);
        RejectSource proposed=actual;proposed.valid=FALSE;
        if(staged_source_same(actual,forward_source)&&!staged_source_same(proposed,forward_source)){
          fprintf(stderr,"C545D_FORWARD_PREFLIGHT_NEGATIVE,id=%d,actual_valid=1,proposed_valid=0,output_null=1,new_admissions=0,publication=0\n",retained_audio_id(head));fflush(stderr);
        }
      }
      /* No positive transfer in the negative arm, even if coverage missed. */
      valid=FALSE;
    }
    fprintf(stderr,"C545D_FORWARD_EXTRA_PREFLIGHT,rows=%u,verified=%u,pass=%u,new_admissions=0,publication=0\n",
      forward_extra->n,verified,(guint)valid);fflush(stderr);
    if(!valid){
      guard_preflight_refused=forward_guard_trial;
      g_mutex_lock(&session->lock);
      handoff->armed=FALSE;handoff->consumed=TRUE;
      g_mutex_unlock(&session->lock);
      goto done;
    }
  }
  stage=4;
  if(!retained_input_ok(ib,sink,TRUE)||retained_stop(session,stop_path)||
     !c545d_epoch_begin(&next,session->epoch.generation+1)||
     !c545d_bus_bind(&busgate,&next,out,mux,prefix))goto done;
  /* Same already-qualified sender domain, new mapping generation.
   * Old cadence and ownership checks remain mandatory. No recovery
   * from an untrusted domain or a stage3 refusal is authorized here. */
  if(fresh_trial){
    GstSegment zero;gst_segment_init(&zero,GST_FORMAT_TIME);
    guint64 raw[3],refs[3];guint mask=0;
    for(guint k=0;k<3;k++){
      GstBuffer *normal=NULL;
      RtResult rc=normalize_raw(gst_sample_get_segment(held[k]),gst_sample_get_buffer(held[k]),&normal);
      if(rc==RT_OK)rc=start_ref(normal,&refs[k]);
      raw[k]=normal?GST_BUFFER_PTS(normal):GST_CLOCK_TIME_NONE;
      gst_clear_buffer(&normal);
      if(rc!=RT_OK||refs[k]!=ref[k]||!GST_CLOCK_TIME_IS_VALID(raw[k]))goto done;
    }
    if(rt_begin(&fresh_clock,next.generation,refs,raw,TRUE)!=RT_OK)goto done;
    RtClock checked=fresh_clock;
    origin=GST_CLOCK_TIME_NONE;
    for(guint k=0;k<3;k++){
      GstBuffer *normal=NULL,*mapped=NULL;
      RtResult rc=normalize_raw(gst_sample_get_segment(held[k]),gst_sample_get_buffer(held[k]),&normal);
      if(rc==RT_OK)rc=rt_buffer(&checked,k,next.generation,&zero,normal,&mapped);
      if(rc==RT_OK&&mapped&&checked.last_ref[k]==refs[k]){
        origin=MIN(origin,GST_BUFFER_PTS(mapped));mask|=1u<<k;
      }
      gst_clear_buffer(&normal);gst_clear_buffer(&mapped);
      if(!(mask&(1u<<k)))goto done;
    }
    if(mask!=7||!GST_CLOCK_TIME_IS_VALID(origin)||gst_util_get_timestamp()>=deadline||
       retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE))goto done;
    fprintf(stderr,"C545D_WORKER_FRESH_ANCHOR,mask=7,old_cadence=1,old_generation=%llu,new_generation=%llu,same_domain_fixture=1,old_clock_unchanged=1,new_admissions=0,publication=0\n",
      (unsigned long long)clock->generation,(unsigned long long)fresh_clock.generation);fflush(stderr);
  }
  Evidence v={0};
  v.input_id=1;v.domain_id=clock->generation;v.now=gst_util_get_timestamp();
  v.next_generation=next.generation;v.ready_mask=7;v.input_healthy=TRUE;
  v.continuity_proven=!cadence_trial;v.output_empty=TRUE;v.output_null=TRUE;
  if(post_guard&&((observation_gate=1,!retained_post_guard_check(guards,guard_info,n,"initial"))||
     (observation_gate=2,!retained_input_ok(ib,sink,TRUE))||
     (observation_gate=3,retained_stop(session,stop_path))))goto done;
  observation_gate=4;
  v.hash_verified=!guard_trial;v.closed_files_guarded=guard_trial;
  memcpy(v.first_ref,ref,sizeof ref);
  /* Same session mutex/claim as the isolated positive and stop probes. */
  g_mutex_lock(&session->lock);
  v.stop=session->stopped;
  if(post_guard)v.now=gst_util_get_timestamp();
  if(reject_trial){
    /* Hosted negative control only: change the proposed domain evidence,
     * never the actual input clock or timestamps. The otherwise identical
     * proposal must pass so another failed condition cannot fake coverage. */
    Handoff control=*handoff;
    gboolean eligible=session->state==C545D_SESSION_GRAPH_OWNED&&
      handoff_take_impl(&control,&session->epoch,&v,post_guard);
    Evidence invalid=v;invalid.domain_id=0;
    gboolean accepted=handoff_take_impl(handoff,&session->epoch,&invalid,post_guard);
    gboolean unchanged=session->epoch.generation==handoff->generation&&
      session->state==C545D_SESSION_GRAPH_OWNED&&
      !memcmp(session->epoch.accepted,handoff->accepted,sizeof handoff->accepted);
    g_mutex_unlock(&session->lock);
    GstState state=GST_STATE_VOID_PENDING;
    gboolean empty=gst_element_get_state(out,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL;
    for(guint k=0;k<3;k++)if(sent[k]||gst_app_src_get_current_level_buffers(src[k])||
       gst_app_src_get_current_level_bytes(src[k]))empty=FALSE;
    observation_gate=5;
    observation_proposal=(eligible?1u:0u)|(accepted?2u:0u)|(handoff->consumed?4u:0u)|
      (unchanged?8u:0u)|(empty?16u:0u)|(v.stop?32u:0u);
    observation_outcomes=((guint)control.outcome&255u)|(((guint)handoff->outcome&255u)<<8);
    if(eligible&&!accepted&&handoff->consumed&&unchanged&&empty){
      observation_gate=6;
      fprintf(stderr,"C545D_WORKER_TRANSFER_REJECT,domain_mismatch=1,otherwise_eligible=1,consumed=1,old_owner_unchanged=1,new_output_null=1,new_admissions=0,publication=0\n");
      fprintf(stderr,"C545D_WORKER_REJECT_HELD_AUDIO,generation=%llu,id=%d,validated=1,admitted=0,tick_ms=%llu,publication=0\n",
        (unsigned long long)session->epoch.generation,retained_audio_id(held[2]),(unsigned long long)GetTickCount64());
      if(post_reject){
        /* The rejected token stays consumed. Same serialized receiver and
         * original owned triplet; qualify a new mapping only in this
         * shared-clock hosted fixture. No real changed-domain recovery. */
        if((observation_gate=7,handoff->outcome!=HANDOFF_REJECTED_DOMAIN_PROPOSAL)||
           (observation_gate=8,gst_util_get_timestamp()>=deadline)||
           (observation_gate=9,retained_stop(session,stop_path))||
           (observation_gate=10,!retained_input_ok(ib,sink,TRUE)))goto done;
        observation_gate=11;
        PostRejectProof recheck={0};
        GstSample *original[3]={held[0],held[1],held[2]};
        RejectSource ids[3]={0};reject_triplet_cname(attr,reject_rtp,held,ids);
        for(guint k=0;k<3;k++){
          RejectSource prev=k<2?reject_video_key(&attr[k],last_committed_raw[k],clock->last_ref[k]):
            reject_rtp_key(reject_rtp,last_committed_raw[k],clock->last_ref[k]);
          if(rolling_observe){
            if(prev.valid)observation_old|=1u<<k;
            if(ids[k].valid)observation_new|=1u<<k;
          }
          if(prev.valid&&ids[k].valid&&prev.session==ids[k].session&&
             prev.ssrc==ids[k].ssrc&&prev.rate==ids[k].rate)recheck.old_source_mask|=1u<<k;
        }
        observation_same=recheck.old_source_mask;
        if(recheck.old_source_mask!=7)goto done;
        observation_gate=12;
        recheck.fresh.input_id=handoff->input_id;
        recheck.fresh.domain_id=handoff->domain_id;
        recheck.fresh.generation=next.generation;
        /* Only the already-owned loopback shared-clock fixture. Exact
         * old and both new source joins are mandatory, not clock truth. */
        recheck.fresh.fixture_only=TRUE;recheck.fresh.domain_verified=TRUE;
        gboolean conflict=FALSE;
        gboolean isolate_sources=post_guard&&restart&&natural&&
          !g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1");
        if(claim_timing_on)claim_timing[3]=gst_util_get_timestamp();
        gboolean mapped_window=retained_fresh_window(held,ids,attr,reject_rtp,ingress,session,stop_path,ib,sink,
             caps,segs,next.generation,deadline,&recheck.fresh,second_held,&fresh_clock,&origin,
             isolate_sources?&conflict:NULL,FALSE);
        if(claim_timing_on)claim_timing[4]=gst_util_get_timestamp();
        if(!mapped_window){
          /* A conflicting proposal never establishes a mapping. Require
           * a separate exact lookup against the live trace, not the
           * proposed key. Actual source changes fail here. */
          if(!conflict||!isolate_sources||!second_held[2]||
             !staged_source_same(reject_rtp_held(reject_rtp,second_held[2]),ids[2]))goto done;
          /* Rebuild all six rows on a clean gate using only the owned
           * samples. The comparison below must still prove every original
           * candidate condition. No authority or admission from this pass. */
          mapped_window=retained_fresh_window(held,ids,attr,reject_rtp,ingress,session,stop_path,ib,sink,
            caps,segs,next.generation,deadline,&recheck.fresh,second_held,&fresh_clock,&origin,NULL,TRUE);
          if(!mapped_window)goto done;
        }else if(isolate_sources)goto done; /* missing negative coverage */
        if(claim_timing_on)claim_timing[5]=gst_util_get_timestamp();
        for(guint k=0;k<3;k++){
          if(held[k]&&held[k]==original[k])recheck.retained_first_mask|=1u<<k;
          if(second_held[k]&&second_held[k]!=held[k])recheck.retained_second_mask|=1u<<k;
        }
        if(recheck.retained_first_mask!=7||recheck.retained_second_mask!=7||
           retained_audio_id(second_held[2])!=first_audio_id+1)goto done;
        guint packet_mask=0;
        if(bind_source){
          /* Same missing audio field as the destructive negative. Validate
           * the malformed draft on a disposable token. Never retry a spent
           * live ticket. Only the independent packet chain can supply it. */
          recheck.old_source_mask&=~4u;
          if(recheck.old_source_mask!=3)goto done;
          if(bind_audio_span(reject_rtp,last_committed_raw[2],
              clock->last_ref[2],held[2],second_held[2],&recheck.fresh,NULL))packet_mask=4u;
          if(!packet_mask)goto done;
        }
        GstState ws=GST_STATE_VOID_PENDING,ts=GST_STATE_VOID_PENDING;
        recheck.receiver_unchanged=w&&t&&
          gst_element_get_state(w,&ws,NULL,0)==GST_STATE_CHANGE_SUCCESS&&ws==GST_STATE_PLAYING&&
          gst_element_get_state(t,&ts,NULL,0)==GST_STATE_CHANGE_SUCCESS&&ts==GST_STATE_PLAYING;
        recheck.fresh_mapping_verified=mapped_window;
        recheck.checked_at=gst_util_get_timestamp();
        if(retained_stop(session,stop_path))goto done;
        v.input_healthy=retained_input_ok(ib,sink,TRUE);
        v.output_null=gst_element_get_state(out,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL;
        v.output_empty=TRUE;
        for(guint k=0;k<3;k++)if(sent[k]||gst_app_src_get_current_level_buffers(src[k])||
          gst_app_src_get_current_level_bytes(src[k]))v.output_empty=FALSE;
        v.continuity_proven=FALSE; /* never substitute old proof */
        if(post_guard&&!retained_post_guard_check(guards,guard_info,n,"recheck"))goto done;
        g_mutex_lock(&session->lock);
        v.stop=session->stopped;v.now=gst_util_get_timestamp();
        gboolean control_ok=FALSE;
        C545dEpochGate before=session->epoch;
        if(bind_source){
          Handoff draft=*handoff;
          gboolean denied=!post_reject_candidate_once(&draft,&session->epoch,&v,&recheck)&&
            draft.requalification_spent&&!handoff->requalification_spent&&
            handoff_epoch_same(&before,&session->epoch);
          if(!denied){g_mutex_unlock(&session->lock);goto done;}
          recheck.old_source_mask|=packet_mask;
          v.now=gst_util_get_timestamp();
        }
        if(conflict&&(!recheck.receiver_unchanged||!v.input_healthy||!v.output_null||
           !v.output_empty||v.pressure||v.stop||v.now>=deadline)){g_mutex_unlock(&session->lock);goto done;}
        if(post_reject_negative){
          /* Paired comparison on a disposable copy only. No actual media,
           * sender metadata or clock alteration. Reject the subsequent
           * proposed proof of audio source provenance, not the source. */
          Handoff comparison=*handoff;
          control_ok=session->state==C545D_SESSION_GRAPH_OWNED&&
            post_reject_candidate_once_impl(&comparison,&session->epoch,&v,&recheck,post_guard);
          recheck.old_source_mask&=~4u;
        }
        gboolean qualified=session->state==C545D_SESSION_GRAPH_OWNED&&
          post_reject_candidate_once_impl(handoff,&session->epoch,&v,&recheck,post_guard);
        if(post_reject_negative){
          guint64 refused=gst_util_get_timestamp(),arrival=0;
          if(claim_timing_on)claim_timing[6]=refused;
          gboolean unchanged=session->state==C545D_SESSION_GRAPH_OWNED&&
            handoff_epoch_same(&before,&session->epoch);
          gboolean spent=handoff->consumed&&!handoff->armed&&handoff->requalification_spent&&
            handoff->outcome==HANDOFF_REJECTED_DOMAIN_PROPOSAL;
          g_mutex_unlock(&session->lock);
          if(conflict)fprintf(stderr,"C545D_SOURCE_PROPOSAL_DENIED,verified_live=1,control=%u,accepted=%u,old_unchanged=%u,spent=%u,new_admissions=0,publication=0\n",
            (guint)control_ok,(guint)qualified,(guint)unchanged,(guint)spent);
          else fprintf(stderr,"C545D_POST_REJECT_PROVENANCE_NEGATIVE,control=%u,proposed_mask=%u,accepted=%u,old_unchanged=%u,spent=%u,output_null=%u,output_empty=%u,new_admissions=0,publication=0\n",
            (guint)control_ok,recheck.old_source_mask,(guint)qualified,(guint)unchanged,(guint)spent,
            (guint)v.output_null,(guint)v.output_empty);fflush(stderr);
          if(!restart||!control_ok||qualified||!unchanged||!spent||recheck.old_source_mask!=3)goto done;
          /* Sole terminal path. No retry of either proposal. The successful
           * disposable control only establishes the isolated fault type. */
          Handoff frozen=*handoff;
          gboolean refresh=!g_strcmp0(g_getenv("C545D_CI_REFRESH_TRACE"),"1");
          gboolean stale=!g_strcmp0(g_getenv("C545D_CI_STALE_TRACE"),"1");
          guint64 missing=0;
          gboolean ready=independent_start(held,second_held,&restart_rows,reject_rtp,attr,ingress,
               last_committed_raw,clock,caps,segs,session,stop_path,ib,sink,refused,deadline,
               next.generation,first_audio_id,&fresh_clock,&origin,&forward_source,&arrival,
               stale||refresh,&missing);
          if(refresh){
            /* Only a missing post-cut observation can leave qualification
             * pending. No claim, no replay of an accepted row, no new
             * ticket. Require another packet AFTER the failed lookup.
             * Rebuild on the same raw FIFO, with the original deadline. */
            guint pending=restart_rows.n;
            if(stale||!post_guard||ready||arrival||missing<=refused||missing>=deadline||
               !pending||pending>=RETAIN_AUDIO_SLOTS-2||restart_rows.retired||restart_rows.discarded||
               !handoff_ticket_same(&frozen,handoff)||retained_stop(session,stop_path)||
               !retained_input_ok(ib,sink,TRUE))goto done;
            guint64 unused=0;
            if(!independent_start(held,second_held,&restart_rows,reject_rtp,attr,ingress,
                 last_committed_raw,clock,caps,segs,session,stop_path,ib,sink,missing,deadline,
                 next.generation,first_audio_id,&fresh_clock,&origin,&forward_source,&arrival,
                 FALSE,&unused)||arrival<=missing||restart_rows.n<=pending||unused)goto done;
            fprintf(stderr,"C545D_REFRESH_TRACE,pending=%u,total=%u,missing_ns=%llu,next_ns=%llu,spent=1,new_admissions=0,publication=0\n",
              pending,restart_rows.n,(unsigned long long)(missing-refused),(unsigned long long)(arrival-refused));
          }else if(!ready)goto done;
          if(claim_timing_on)claim_timing[7]=gst_util_get_timestamp();
          if(retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE)||
             gst_element_get_state(w,&ws,NULL,0)!=GST_STATE_CHANGE_SUCCESS||ws!=GST_STATE_PLAYING||
             gst_element_get_state(t,&ts,NULL,0)!=GST_STATE_CHANGE_SUCCESS||ts!=GST_STATE_PLAYING||
             gst_element_get_state(out,&state,NULL,0)!=GST_STATE_CHANGE_SUCCESS||state!=GST_STATE_NULL)goto done;
          if(partial_wire)partial_health_done=gst_util_get_timestamp();
          for(guint k=0;k<3;k++)if(sent[k]||gst_app_src_get_current_level_buffers(src[k])||
             gst_app_src_get_current_level_bytes(src[k]))goto done;
          if(partial_wire)partial_levels_done=gst_util_get_timestamp();
          if(post_guard){
            if(!handoff->rejected_guard_mode)goto done;
            if(partial_wire&&(!partial_compatible||rolling_observe)){
              /* Same metadata predicate and handles, but no synchronous
               * diagnostic I/O between final health check and admission.
               * Observation arm: measure actual guard completion and
               * defer the report through the original FIFO retirement. */
              partial_final_guard_ok=retained_post_guard_metadata(guards,guard_info,n);
              partial_guard_done=gst_util_get_timestamp();
              partial_final_guard_pending=TRUE;
              if(!partial_final_guard_ok)goto done;
            }else if(!retained_post_guard_check(guards,guard_info,n,"final"))goto done;
          }
          if(claim_timing_on)claim_timing[8]=gst_util_get_timestamp();
          if(isolate_sources){
            if(!reservation_rejoin(&sr_proof,attr,reject_rtp,last_committed_raw,clock,ids,
                 held,second_held,&restart_rows))goto done;
            rejoined=9u+restart_rows.n;
          }
          g_mutex_lock(&session->lock);
          gboolean owner=session->state==C545D_SESSION_GRAPH_OWNED;
          gboolean stopped=session->stopped;
          gboolean epoch_same=handoff_epoch_same(&before,&session->epoch);
          gboolean ticket_same=handoff_ticket_same(&frozen,handoff);
          if(isolate_sources){
            g_mutex_lock(&sr_proof.sr[0]->lock);
            g_mutex_lock(&sr_proof.sr[1]->lock);
            sr_current=reservation_sr_current(&sr_proof);
          }
          guint64 reservation_now=gst_util_get_timestamp();
          if(claim_timing_on)claim_timing[9]=reservation_now;
          gboolean within=reservation_now>=handoff->started&&reservation_now<deadline;
          if(owner&&!stopped&&epoch_same&&ticket_same&&within&&(!isolate_sources||sr_current)){
            *old_epoch=session->epoch;session->epoch=next;session->state=C545D_SESSION_STARTING;
            reserved=TRUE;forward_extra=&restart_rows;
            if(isolate_sources)memcpy(reservation_ids,ids,sizeof reservation_ids);
          }
          if(isolate_sources){
            g_mutex_unlock(&sr_proof.sr[1]->lock);
            g_mutex_unlock(&sr_proof.sr[0]->lock);
          }
          g_mutex_unlock(&session->lock);
          /* Keep negative/explicit expiry controls on their original
           * immediate diagnostic path. Only a real successful reservation
           * with the bounded held identity journal may defer these rows. */
          if(reserved&&journal_identity&&!claim_abort&&!partial_expiry){
            reservation_log.pending=TRUE;
            reservation_log.extra=restart_rows.n;
            reservation_log.elapsed_us=(reservation_now-handoff->started)/GST_USECOND;
            reservation_log.packet_ns=arrival-refused;
            goto claim;
          }
          fprintf(stderr,"C545D_FINAL_RESERVATION,owner=%u,stopped=%u,epoch_same=%u,ticket_same=%u,within=%u,elapsed_us=%llu,reserved=%u,publication=0\n",
             (guint)owner,(guint)stopped,(guint)epoch_same,(guint)ticket_same,(guint)within,
             (unsigned long long)(reservation_now>=handoff->started?(reservation_now-handoff->started)/GST_USECOND:0),(guint)reserved);
          if(!reserved)goto done;
          fprintf(stderr,"C545D_FINAL_START,spent=1,extra=%u,new_packet_ns=%llu,inferred=0,publication=0\n",
             restart_rows.n,(unsigned long long)(arrival-refused));
          goto claim;
        }
        if(qualified){
          *old_epoch=session->epoch;session->epoch=next;session->state=C545D_SESSION_STARTING;reserved=TRUE;
        }
        g_mutex_unlock(&session->lock);
        if(bind_source)fprintf(stderr,"C545D_BOUND_SOURCE,draft_mask=3,draft_denied=1,span=4,live_attempts=1,publication=0\n");
        fprintf(stderr,"C545D_POST_REJECT_ACTUAL_CANDIDATE,pass=%u,old_source=%u,first=%u,second=%u,receiver=%u,consumed=%u,spent=%u,new_admissions=0,publication=0\n",
          (guint)qualified,recheck.old_source_mask,recheck.retained_first_mask,recheck.retained_second_mask,
          (guint)recheck.receiver_unchanged,(guint)handoff->consumed,(guint)handoff->requalification_spent);fflush(stderr);
        if(!reserved)goto done;
        goto claim;
      }else if(fast_reject){
        /* The proposal has already been denied and consumed. No extra
         * pulls or clock dry runs before the existing sealed reconnect. */
        fprintf(stderr,"C545D_FAST_REJECT_FALLBACK,consumed=1,extra_pulls=0,new_admissions=0,publication=0\n");
      }else{
        retained_fresh_preflight(held,next.generation);
        RejectSource ids[3]={0};reject_triplet_cname(attr,reject_rtp,held,ids);
        retained_fresh_window(held,ids,attr,reject_rtp,ingress,session,stop_path,ib,sink,caps,segs,next.generation,deadline,NULL,NULL,NULL,NULL,NULL,FALSE);
      }
      fflush(stderr);
    }
    goto done;
  }
  gboolean eligible=FALSE;
  if(session->state==C545D_SESSION_GRAPH_OWNED){
    if(forward_ticket){
      PendingForwardProof current=forward_ticket->pending;
      gint first_id=retained_audio_id(held[2]),second_id=retained_audio_id(second_held[2]);
      GstBuffer *pending_buf=held[2]?gst_sample_get_buffer(held[2]):NULL;
      current.pending_id=first_id>=0?(guint64)first_id:G_MAXUINT64;
      current.pending_ref=ref[2];current.pending_duration=pending_buf?GST_BUFFER_DURATION(pending_buf):0;
      current.owned_unadmitted=held[2]&&held[2]==forward_original&&!sent[2];
      current.exact_source=proof.source_same_mask==7;
      current.domain_verified=proof.domain_verified;
      eligible=pending_forward_take_impl(forward_ticket,&session->epoch,&v,&proof,&current,
          second_id>=0?(guint64)second_id:G_MAXUINT64,forward_guard_trial);
    }else eligible=cadence_trial?handoff_take_fresh(handoff,&session->epoch,&v,&proof):
      handoff_take_impl(handoff,&session->epoch,&v,guard_trial);
  }
  if(eligible){
    *old_epoch=session->epoch;session->epoch=next;session->state=C545D_SESSION_STARTING;reserved=TRUE;
  }
  g_mutex_unlock(&session->lock);
claim:
  if(!reserved)goto done;
  if(fresh_trial||six_mode)live_clock=&fresh_clock;
  stage=5;
  /* Explicit hosted cancellation after reservation, before graph claim or
   * any enqueue. Exercise the early terminal path without waiting for an
   * accidental deadline miss or changing the original hold budget. */
  if(claim_abort){
    GstState abort_state=GST_STATE_VOID_PENDING;
    if(gst_element_get_state(out,&abort_state,NULL,0)!=GST_STATE_CHANGE_SUCCESS||
       abort_state!=GST_STATE_NULL||gst_util_get_timestamp()>=deadline||
       sent[0]||sent[1]||sent[2])goto done;
    if(claim_expiry){
      /* Explicit fault control: wait for the ORIGINAL monotonic deadline.
       * No clock substitution, extension, extra pulls or queue changes. */
      guint64 before=gst_util_get_timestamp();
      if(before>=deadline||handoff->budget!=240*GST_MSECOND)goto done;
      fprintf(stderr,"C545D_NATURAL_CLAIM_EXPIRY_ARM,reserved=1,playing=0,extra=%u,elapsed_us=%llu,new_admissions=0,publication=0\n",
        restart_rows.n,(unsigned long long)((before-handoff->started)/GST_USECOND));
      guint64 now;
      while((now=gst_util_get_timestamp())<deadline)
        g_usleep((gulong)((deadline-now+GST_USECOND-1)/GST_USECOND));
    }else{
      fprintf(stderr,"C545D_NATURAL_CLAIM_ABORT,reserved=1,playing=0,extra=%u,elapsed_us=%llu,new_admissions=0,publication=0\n",
        restart_rows.n,(unsigned long long)((gst_util_get_timestamp()-handoff->started)/GST_USECOND));
      goto done;
    }
  }
  /* Reject an already expired natural reservation before claiming a graph.
   * Retain the original post-claim deadline check as well. */
  if(natural&&gst_util_get_timestamp()>=deadline){
    guard_expired=post_guard;
    retained_reservation_flush(&reservation_log);
    fprintf(stderr,"C545D_NATURAL_CLAIM_EXPIRED,reserved=1,playing=0,extra=%u,elapsed_us=%llu,new_admissions=0,publication=0\n",
      restart_rows.n,(unsigned long long)((gst_util_get_timestamp()-handoff->started)/GST_USECOND));
    goto done;
  }
  if(!c545d_session_claim_graph(session,next.generation)||retained_stop(session,stop_path))goto done;
  if(gst_util_get_timestamp()>=deadline){
    guard_expired=post_guard;
    goto done;
  }
  /* Check again after graph claim, while all source proof samples are
   * still owned and the output is NULL. A changed revision is not itself
   * a contradiction: permit one full exact rejoin against current evidence.
   * This is a pre-PLAYING check, NOT atomic with subsequent enqueue. */
  if(claim_timing_on&&sr_current){
    preplay_sr_checked=TRUE;preplay_proof=sr_proof;
    /* Explicit negative fixture only: after actual reservation and claim,
     * request a real sender report. Wait at most one 40ms audio interval
     * inside the original deadline. No pull, queue or clock authority.
     * Failure to observe contradiction is missing coverage, never PASS. */
    if(late_sr_path&&!postact_wire&&!partial_wire){
      late_sr_request_time=gst_util_get_timestamp();
      guint64 limit=MIN(deadline,late_sr_request_time+40*GST_MSECOND);
      late_sr_requested=!g_file_test(late_sr_path,G_FILE_TEST_EXISTS)&&
        g_file_set_contents(late_sr_path,"1",1,NULL);
      while(late_sr_requested&&gst_util_get_timestamp()<limit&&
          !retained_stop(session,stop_path)&&retained_input_ok(ib,sink,TRUE)){
        if(late_sr_conflict(&sr_proof,reservation_ids[2],late_sr_request_time,limit,
             &late_sr_old,&late_sr_new,&late_sr_version,&late_sr_residual)){
          late_sr_found=TRUE;break;
        }
        g_usleep(1000);
      }
      late_sr_check_time=gst_util_get_timestamp();
      if(!late_sr_found||late_sr_check_time>=limit)goto done;
    }
    preplay_initial_current=reservation_sr_snapshot_current(&preplay_proof);
    /* Explicit positive control: exercise the full live rejoin even if
     * the real revision is unchanged. Never modify SR data or versions. */
    preplay_forced=!g_strcmp0(g_getenv("C545D_CI_PREPLAY_REJOIN_CONTROL"),"1");
    if(preplay_initial_current&&!preplay_forced)preplay_sr_result=1;
    else if(reservation_rejoin(&preplay_proof,attr,reject_rtp,last_committed_raw,clock,
             reservation_ids,held,second_held,&restart_rows)&&
            reservation_sr_snapshot_current(&preplay_proof))preplay_sr_result=2;
    if(late_sr_path&&!postact_wire&&!partial_wire)late_sr_decision_time=gst_util_get_timestamp();
    if(!preplay_sr_result){guard_sr_refused=TRUE;goto done;}
    /* The original pre-activation negative must never request PLAYING. */
    if(late_sr_path&&!postact_wire&&!partial_wire)goto done;
    if(gst_util_get_timestamp()>=deadline){guard_expired=post_guard;goto done;}
  }
  /* The state request can be ASYNC; it is not proof that PLAYING
   * has completed. Recheck the still-owned evidence after it returns. */
  activation_rc=gst_element_set_state(out,GST_STATE_PLAYING);
  if(activation_rc==GST_STATE_CHANGE_FAILURE)goto done;
  playing=TRUE;
  if(claim_timing_on&&sr_current){
    activation_return=gst_util_get_timestamp();
    postact_checked=TRUE;postact_abort=TRUE;postact_proof=preplay_proof;
    if(postact_wire){
      /* A distinct real-wire control, with no enqueue before the request.
       * Retain the original reservation revision for the independent join. */
      activation_observed_rc=gst_element_get_state(out,&activation_state,&activation_pending,0);
      if(!late_sr_path||!*late_sr_path||preplay_sr_result!=1||
         activation_observed_rc==GST_STATE_CHANGE_FAILURE||
         (activation_state!=GST_STATE_PLAYING&&activation_pending!=GST_STATE_PLAYING)||
         retained_stop(session,stop_path)||gst_util_get_timestamp()>=deadline||
         !retained_input_ok(ib,sink,TRUE))goto done;
      late_sr_request_time=gst_util_get_timestamp();
      guint64 limit=MIN(deadline,late_sr_request_time+40*GST_MSECOND);
      late_sr_requested=!g_file_test(late_sr_path,G_FILE_TEST_EXISTS)&&
        g_file_set_contents(late_sr_path,"1",1,NULL);
      while(late_sr_requested&&gst_util_get_timestamp()<limit&&
          !retained_stop(session,stop_path)&&retained_input_ok(ib,sink,TRUE)){
        if(late_sr_conflict(&postact_proof,reservation_ids[2],late_sr_request_time,limit,
             &late_sr_old,&late_sr_new,&late_sr_version,&late_sr_residual)){
          late_sr_found=TRUE;break;
        }
        g_usleep(1000);
      }
      late_sr_check_time=gst_util_get_timestamp();
      if(!late_sr_found||late_sr_check_time>=limit)goto done;
    }
    postact_initial_current=reservation_sr_snapshot_current(&postact_proof);
    if(postact_initial_current)postact_result=1;
    else if(reservation_rejoin(&postact_proof,attr,reject_rtp,last_committed_raw,clock,
             reservation_ids,held,second_held,&restart_rows)&&
            reservation_sr_snapshot_current(&postact_proof))postact_result=2;
    if(postact_wire)late_sr_decision_time=gst_util_get_timestamp();
    if(!postact_result){guard_sr_refused=TRUE;goto done;}
    /* Unexpected accept in this negative control is coverage failure,
     * not permission to enqueue. Ordinary valid admissions are unchanged. */
    if(postact_wire)goto done;
    if(natural&&six_mode&&!prefix_sr_capture(&prefix_keys,last_committed_raw,clock,
         held,second_held,&restart_rows)){guard_sr_refused=TRUE;goto done;}
    postact_abort=FALSE;
  }else if(postact_wire)goto done;
  if(retained_stop(session,stop_path)){hold_abort="stop_after_playing";goto drain;}
  if(gst_util_get_timestamp()>=deadline){hold_abort="deadline_after_playing";goto drain;}
  if(!retained_input_ok(ib,sink,TRUE)){hold_abort="input_after_playing";goto drain;}
  take_us=(gst_util_get_timestamp()-handoff->started)/GST_USECOND;
  /* Preserve the measured take time, but do not flush a diagnostic between
   * claim and the first enqueue under natural pressure. */
  if(!natural){fprintf(stderr,"C545D_WORKER_TRANSFER_TAKE,old=1,new=2,elapsed_us=%llu,clock_generation=%llu,publication=0\n",
    (unsigned long long)take_us,(unsigned long long)live_clock->generation);fflush(stderr);}
  /* First owned triplet is a committed held batch, not a second RTSP
   * startup; subsequent admissions use the same live clock and caps. */
  guint64 live_deadline=gst_util_get_timestamp()+8*GST_SECOND;
  while(sent[2]<target_audio){
    if(retained_stop(session,stop_path)){operator_cut=first_triplet;goto drain;}
    gboolean holding_rows=!first_triplet||(six_mode&&!six_complete)||(forward_extra&&forward_extra->n);
    if(gst_util_get_timestamp()>=live_deadline){hold_abort="live_deadline";goto drain;}
    if(holding_rows&&gst_util_get_timestamp()>=deadline){hold_abort="hold_deadline";goto drain;}
    if((!retry_trial||!first_triplet)&&!retained_input_ok(ib,sink,holding_rows)){hold_abort="input_health";goto drain;}
    GstMessage *m;
    while((m=gst_bus_pop(ob))){
      gboolean ok=output_message(m,&audit,&session->epoch,&busgate);
      gst_message_unref(m);if(!ok||audit.eos||audit.refusal){drain_reason=C545D_E_MUX_REFUSAL;goto drain;}
    }
    if(retry_trial&&first_triplet){
      gboolean pressure=FALSE;
      for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(src[k])>=limits[k]||
         gst_app_src_get_current_level_bytes(src[k])>=bytes[k])pressure=TRUE;
      gint health=retained_postclaim_input(ib,w,t,sink,&transport_proof);
      if(health){
        fprintf(stderr,"C545D_WORKER_POSTCLAIM_DECISION,health=%d,ready=%u,pressure=%u,opened=%u,phase=%u,reason=%u,publication=0\n",
          health,(guint)retry_ready,(guint)pressure,audit.opened,(guint)session->epoch.phase,(guint)session->epoch.reason);fflush(stderr);
        if(health==1&&retry_ready&&!pressure&&audit.opened&&!audit.refusal&&
           session->epoch.phase==C545D_E_ACTIVE&&session->epoch.reason==C545D_E_NONE){
          retry_cut=TRUE;drain_reason=C545D_E_TRANSPORT;
          fprintf(stderr,"C545D_WORKER_POSTCLAIM_TRANSPORT,qualified=1,source_read=1,pressure=0,new_audio=%llu,publication=0\n",(unsigned long long)sent[2]);fflush(stderr);
        }
        goto drain;
      }
      if(!retry_ready&&sent[2]>=50&&sent[0]>=20&&sent[1]>=20&&audit.opened&&!pressure){
        retry_ready=TRUE;
        fprintf(stderr,"C545D_WORKER_POSTCLAIM_READY,new_audio=%llu,publication=0\n",(unsigned long long)sent[2]);fflush(stderr);
      }
    }
    if(stop_trial&&first_triplet&&!retry_ready&&sent[2]>=50&&sent[0]>=20&&sent[1]>=20&&audit.opened){
      retry_ready=TRUE;
      fprintf(stderr,"C545D_WORKER_POSTCLAIM_STOP_READY,new_audio=%llu,publication=0\n",(unsigned long long)sent[2]);fflush(stderr);
    }
    gboolean progress=FALSE;
    if(postact_checked&&natural&&six_mode&&!first_triplet){
      /* Fresh, exclusively owned outputs. No retry or per-track fallback
       * once a control slot may have been submitted. */
      postact_abort=TRUE;
      if(sent[0]||sent[1]||sent[2]||!held[2]||retained_audio_id(held[2])!=first_audio_id||
         live_clock->generation!=next.generation||
         (journal_identity&&identity_journal.n+3>G_N_ELEMENTS(identity_journal.row)))goto done;
      RetainedHealth input={session,stop_path,ib,sink};
      guint64 stamp=0,begin=gst_util_get_timestamp();
      batch_status=triplet_commit(session,live_clock,segs,held,origin,src,limits,bytes,
        deadline,&prefix_keys,&postact_proof,attr,reject_rtp,reservation_ids,
        retained_healthy,&input,&stamp);
      guint64 returned=gst_util_get_timestamp();
      if(batch_status!=TRIPLET_COMMITTED){
        guard_sr_refused=batch_status==TRIPLET_SR;
        guard_expired=batch_status==TRIPLET_TIMEOUT;
        goto done;
      }
      postact_abort=FALSE;
      first_triplet=TRUE;
      first_us=(stamp-handoff->started)/GST_USECOND;
      if(!journal_identity)retained_reservation_flush(&reservation_log);
      /* Publication already advanced all three epoch counters. Finish
       * bookkeeping even if stop or expiry occurs during identity capture. */
      for(guint i=0;i<3;i++){
        guint k=(i+2)%3;
        GstBuffer *buf=gst_sample_get_buffer(held[k]);
        guint64 pts=live_clock->last_run[k]-origin;
        dur[k]=GST_BUFFER_DURATION(buf);
#ifdef C545D_ACTIVE_PREFIX_GATE_CI_H
        prefix_first[k]=(C545dPrefixKey){pts,dur[k],gst_buffer_get_size(buf)};
#endif
        if(partial_wire)partial_witness.row[k][1]=prefix_keys.row[k][1];
        if(rolling_sr)rolling_frontier[k]=prefix_keys.row[k][1];
        if(journal_identity)retained_identity_capture(&identity_journal,held[k],caps[k],k,next.generation,0,pts);
        else if(k==2)audio_identity_admitted(buf,next.generation,0,0,pts,dur[k]);
        else video_identity_admitted(buf,caps[k],k,next.generation,0,0,pts);
        first_timing[k]=(RetainedFirstTiming){1,0,1,C545D_RT_PUSHED,
          (begin-handoff->started)/GST_USECOND,(begin-handoff->started)/GST_USECOND,
          (returned-handoff->started)/GST_USECOND,(gst_util_get_timestamp()-handoff->started)/GST_USECOND};
        sent[k]=1;
        gst_sample_unref(held[k]);held[k]=NULL;
      }
      if(gst_util_get_timestamp()>=deadline){hold_abort="after_first_enqueue";goto drain;}
      continue;
    }
    for(guint slot=0;slot<3;slot++){
      /* Audio first for the held batch. No extra pushes or time changes. */
      guint k=natural&&holding_rows?(slot+2)%3:slot;
      if(k==2&&sent[2]>=target_audio)continue;
      if(six_mode&&!six_complete&&sent[k]>=2)continue;
      /* A third live video pull must not preempt already-owned audio.
       * Leave it at appsink until this bounded FIFO retires. The next
       * iteration still checks stop, deadline, input and output buses. */
      if(natural&&six_complete&&k!=2&&forward_extra&&forward_extra->n)continue;
      if(six_mode&&sent[k]==1&&!held[k]&&second_held[k]){held[k]=second_held[k];second_held[k]=NULL;}
      /* Extra FIFO owns its samples until successful enqueue AND epoch accounting.
       * First/second proof rows retain their existing ownership and ordering. */
      GstSample *extra_head=k==2&&sent[k]>=2&&!held[k]&&forward_extra?retained_audio_head(forward_extra):NULL;
      if(!held[k]&&!extra_head){
        if(gst_app_src_get_current_level_buffers(src[k])>=limits[k])continue;
        held[k]=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);if(!held[k])continue;
      }
      GstSample *sample=extra_head?extra_head:held[k];
      if(retained_stop(session,stop_path)){operator_cut=first_triplet;goto drain;}
      PartialSrRow rolling_candidate={0};
      ReservationSr rolling_next=rolling_snapshot;
      gboolean rolling_live=rolling_sr&&six_complete&&forward_extra&&!forward_extra->n;
      gboolean rolling_changed=FALSE,rolling_unstable=FALSE;
      guint64 rolling_checked=0;
      if(rolling_sr&&!partial_sr_sample(&rolling_candidate,sample)){
        hold_abort="rolling_key";drain_reason=C545D_E_DOMAIN;goto drain;
      }
      if(rolling_live){
        if(!partial_compatible_pass||!rolling_next.sr[0]||!rolling_next.sr[1]){
          hold_abort="rolling_snapshot";drain_reason=C545D_E_DOMAIN;goto drain;
        }
        if(!reservation_sr_snapshot_current(&rolling_next)){
          PartialSrAudit join={0};
          rolling_sr_rejoin(&join,&rolling_snapshot,rolling_frontier,k,&rolling_candidate,attr,reject_rtp,reservation_ids);
          rolling_next=join.snapshot;
          SrRow wire_old={0},wire_new={0};
          guint64 wire_version=0,wire_residual=0;
          /* Separate natural report coverage, not retrospective acceptance
           * of a missed early-send window. The original forced arm remains
           * 40ms. The natural arm is bounded by the finite live fixture. */
          guint64 wire_limit=rolling_natural?MIN(live_deadline,rolling_request+1500*GST_MSECOND):
            rolling_request+40*GST_MSECOND;
          gboolean wire_conflict=rolling_refuse&&rolling_request&&
            late_sr_conflict(&rolling_arm_snapshot,reservation_ids[2],rolling_request,
              wire_limit,&wire_old,&wire_new,&wire_version,&wire_residual);
          if(wire_conflict){
            guint64 decided=gst_util_get_timestamp();
            rolling_denied=join.result==0&&join.bad_track==2&&
              (join.bad_row==2||(join.bad_row==3&&k==2))&&join.checked==join.bad_row+1&&
              rolling_next.version[0]>=wire_version&&
              rolling_next.version[0]>=rolling_snapshot.version[0]&&
              rolling_next.version[1]>=rolling_snapshot.version[1]&&
              reservation_sr_snapshot_current(&rolling_next)&&!rolling_crossed&&
              !retained_stop(session,stop_path)&&
              decided<(rolling_natural?wire_new.arrival:rolling_request)+100*GST_MSECOND;
            if(rolling_denied){
              rolling_fault_arrival=wire_new.arrival;
              rolling_fault_decision=decided;
              rolling_fault_version=wire_version;
            }
            if(rolling_natural)fprintf(stderr,"C545D_ROLLING_SR_NATURAL_DECISION,arrival_ns=%llu,decision_ns=%llu,publication=0\n",
              (unsigned long long)wire_new.arrival,(unsigned long long)decided);
            fprintf(stderr,"C545D_ROLLING_SR_WIRE_DENIAL,qualified=%u,request_ns=%llu,decision_ns=%llu,version=%llu,ssrc=%u,old_tick=%u,old_ntp=%llu,old_arrival_ns=%llu,new_tick=%u,new_ntp=%llu,new_arrival_ns=%llu,residual_ns=%llu,publication=0\n",
              (guint)rolling_denied,(unsigned long long)rolling_request,(unsigned long long)decided,
              (unsigned long long)wire_version,wire_new.ssrc,wire_old.tick,(unsigned long long)wire_old.ntp,
              (unsigned long long)wire_old.arrival,wire_new.tick,(unsigned long long)wire_new.ntp,
              (unsigned long long)wire_new.arrival,(unsigned long long)wire_residual);
          }
          if(wire_conflict||join.result!=1||join.checked!=4||
             rolling_next.version[0]<rolling_snapshot.version[0]||
             rolling_next.version[1]<rolling_snapshot.version[1]||
             (rolling_next.version[0]==rolling_snapshot.version[0]&&rolling_next.version[1]==rolling_snapshot.version[1])){
            /* Stable lookup refusal is not by itself wire contradiction.
             * Keep a separate numeric witness; this row was not pushed. */
            fprintf(stderr,"C545D_ROLLING_SR_REFUSED,track=%u,row=%llu,result=%d,checked=%u,bad=%u/%u,old=%llu/%llu,new=%llu/%llu,at_ns=%llu,pushed=0,publication=0\n",
              k,(unsigned long long)sent[k],join.result,join.checked,join.bad_track,join.bad_row,
              (unsigned long long)rolling_snapshot.version[0],(unsigned long long)rolling_snapshot.version[1],
              (unsigned long long)rolling_next.version[0],(unsigned long long)rolling_next.version[1],
              (unsigned long long)join.at);
            hold_abort="rolling_rejoin";drain_reason=C545D_E_DOMAIN;goto drain;
          }
          rolling_changed=TRUE;
        }
      }
      /* The first held rows already passed old cadence and fresh mapping. */
      if(((!(fresh_trial||six_mode)||sent[k])&&!retained_validate(sample,k,caps,segs,live_clock,dur[k]+(k==2&&!sent[k]?40*GST_MSECOND:0),&ref[k],&run[k],NULL))||
         (k==2&&retained_audio_id(sample)!=first_audio_id+(gint)sent[k])){drain_reason=C545D_E_DOMAIN;goto drain;}
      if(extra_head){
        /* Bound this control to a current verified snapshot throughout
         * FIFO retirement. No observer lock across a GStreamer push. */
        if(partial_compatible&&(!partial_compatible_pass||
           !reservation_sr_snapshot_current(&partial_after.snapshot))){
          hold_abort="partial_compatible_revision";drain_reason=C545D_E_DOMAIN;goto drain;
        }
        RejectSource id=reject_rtp_held(reject_rtp,sample);
        if(!forward_source.valid||!id.valid||id.ssrc!=forward_source.ssrc||id.session!=forward_source.session||id.rate!=forward_source.rate){
          drain_reason=C545D_E_DOMAIN;goto drain;
        }
      }
      RetainedFirstTiming *timing=natural&&!sent[k]&&!first_triplet?&first_timing[k]:NULL;
      gboolean defer_identity=journal_identity&&(!first_triplet||(six_mode&&!six_complete)||(forward_extra&&forward_extra->n));
      /* Check the fixed evidence capacity BEFORE enqueue. Ordinary live
       * rows after the held FIFO use the unmodified diagnostic path. */
      if(defer_identity&&(identity_journal.n>=G_N_ELEMENTS(identity_journal.row)||
         (k==2?sent[k]>=RETAIN_AUDIO_SLOTS:sent[k]>=2))){hold_abort="identity_capacity";goto drain;}
      guint64 before=0;
      if(!first_triplet||(six_mode&&!six_complete)||(forward_extra&&forward_extra->n)){
        before=gst_util_get_timestamp();
        if(before>=deadline){hold_abort="before_enqueue";goto drain;}
      }
      if(timing){
        timing->last_attempt_us=(before-handoff->started)/GST_USECOND;
        if(!timing->attempts)timing->first_attempt_us=timing->last_attempt_us;
        timing->attempts++;
      }
      GstBuffer *buf=gst_sample_get_buffer(sample);RtResult why;GstFlowReturn flow;
      /* Record the exact raw key of each proposed first/second sample.
       * A slot counts only after the existing actual enqueue/epoch accept.
       * FULL can overwrite its own still-unaccepted slot on retry. */
      if(partial_wire&&!six_complete&&(sent[k]>=2||
          !partial_sr_sample(&partial_witness.row[k][sent[k]+1],sample))){
        hold_abort="partial_witness";goto drain;
      }
      /* All three tracks have accepted data. A late denial must drain
       * them, never take the zero-admission cleanup or retire FIFO audio. */
      if(postact_checked&&natural&&six_mode&&first_triplet&&!six_complete){
        if(!prefix_sr_current(&prefix_keys,&postact_proof,attr,reject_rtp,
             reservation_ids,k,sent[k],sample)){
          if(four_wire&&partial_arm_fifo){
            late_sr_decision_time=gst_util_get_timestamp();
            partial_wire_denied=partial_wire_denied&&k==0&&sent[0]==1&&sent[1]==1&&sent[2]==2&&
              late_sr_decision_time<deadline;
          }
          prefix_denied=TRUE;hold_abort="prefix_sr";drain_reason=C545D_E_DOMAIN;goto drain;
        }
        /* A missed negative control must not push the challenged row. */
        if(four_wire&&partial_arm_fifo){hold_abort="four_not_refused";goto drain;}
        if(gst_util_get_timestamp()>=deadline){hold_abort="before_enqueue";goto drain;}
      }
      if(rolling_live){
        if(!reservation_sr_snapshot_current(&rolling_next)||retained_stop(session,stop_path)){
          hold_abort="rolling_changed";drain_reason=C545D_E_DOMAIN;goto drain;
        }
        rolling_checked=gst_util_get_timestamp();
      }
      /* Bus processing and input checks can outlive the post-activation
       * proof. Only before the first successful push is the whole prefix
       * still available for reservation_rejoin and zero-prefix cleanup.
       * FULL leaves sent[] unchanged, so the next attempt checks again.
       * Never hold an SR mutex over normalization or an appsrc push. */
      if(postact_checked&&!sent[0]&&!sent[1]&&!sent[2]){
        ReservationSr first_proof=postact_proof;
        if(!reservation_sr_snapshot_current(&first_proof)&&
           (!reservation_rejoin(&first_proof,attr,reject_rtp,last_committed_raw,clock,
               reservation_ids,held,second_held,&restart_rows)||
            !reservation_sr_snapshot_current(&first_proof))){
          postact_abort=TRUE;
          guard_sr_refused=TRUE;
          goto done;
        }
        if(gst_util_get_timestamp()>=deadline){hold_abort="before_enqueue";goto drain;}
      }
      /* New worker path only. The historical extracted pre-check fixtures
       * do not include the active adapter; they retain their original scope. */
#ifdef C545D_ACTIVE_PREFIX_GATE_CI_H
      gboolean atomic_prefix=postact_checked&&natural&&six_mode&&first_triplet&&!six_complete&&
        batch_status==TRIPLET_COMMITTED;
      gboolean atomic_sr_refused=FALSE;
      RetainedHealth atomic_health={session,stop_path,ib,sink};
#endif
      C545dRtAdmission ar=
#ifdef C545D_ACTIVE_PREFIX_GATE_CI_H
        atomic_prefix?active_prefix_admit(&active_prefix[k],session,live_clock,k,&segs[k],sample,
          origin,src[k],limits[k],bytes[k],prefix_first[k],deadline,&prefix_keys,
          &postact_proof,attr,reject_rtp,reservation_ids,retained_healthy,&atomic_health,
          &why,&flow,&atomic_sr_refused):
#endif
        c545d_retime_admit(live_clock,k,live_clock->generation,&segs[k],buf,origin,src[k],limits[k],bytes[k],&why,&flow);
      if(timing){
        timing->last_return_us=(gst_util_get_timestamp()-handoff->started)/GST_USECOND;
        timing->result=(gint)ar;
        if(ar==C545D_RT_FULL)timing->full++;
      }
      if(ar==C545D_RT_FULL)continue;
      if(ar!=C545D_RT_PUSHED||
         (!atomic_prefix&&!c545d_epoch_accept(&session->epoch,next.generation,k))){
        if(atomic_prefix){
          if(atomic_sr_refused){prefix_denied=TRUE;hold_abort="prefix_sr";}
          else if(ar==C545D_RT_WAIT_EXPIRED)hold_abort="before_enqueue";
          else hold_abort="active_prefix";
          if(retained_stop(session,stop_path))operator_cut=first_triplet;
        }
        if(ar==C545D_RT_REJECT)drain_reason=C545D_E_DOMAIN;
        goto drain;
      }
      if(rolling_sr)rolling_frontier[k]=rolling_candidate;
      if(rolling_live){
        /* Count only actual successful enqueues. A revision crossing the
         * push is recorded, never undone or silently treated as atomic. */
        guint64 returned=gst_util_get_timestamp();
        gboolean stable=reservation_sr_snapshot_current(&rolling_next);
        rolling_rows++;
        if(!stable){rolling_crossed++;rolling_unstable=TRUE;}
        if(rolling_refuse)fprintf(stderr,"C545D_ROLLING_SR_ACCEPTED,track=%u,row=%llu,versions=%llu/%llu,check_ns=%llu,return_ns=%llu,stable=%u,publication=0\n",
          k,(unsigned long long)sent[k],(unsigned long long)rolling_next.version[0],
          (unsigned long long)rolling_next.version[1],(unsigned long long)rolling_checked,
          (unsigned long long)returned,(guint)stable);
        if(rolling_changed){
          rolling_changes++;
          fprintf(stderr,"C545D_ROLLING_SR_REJOIN,track=%u,row=%llu,old=%llu/%llu,new=%llu/%llu,checked=4,check_ns=%llu,return_ns=%llu,stable=%u,publication=0\n",
            k,(unsigned long long)sent[k],(unsigned long long)rolling_snapshot.version[0],
            (unsigned long long)rolling_snapshot.version[1],(unsigned long long)rolling_next.version[0],
            (unsigned long long)rolling_next.version[1],(unsigned long long)rolling_checked,
            (unsigned long long)returned,(guint)stable);
          if(stable)rolling_snapshot=rolling_next;
        }
      }
      if(defer_identity)retained_identity_capture(&identity_journal,sample,caps[k],k,next.generation,sent[k],live_clock->last_run[k]-origin);
      else{
        /* Preserve actual admission order even if the loop reaches a
         * live video row immediately after retiring the final held audio. */
        if(rolling_observe&&partial_final_guard_pending){
          retained_post_guard_report(n,"final",partial_final_guard_ok);
          partial_final_guard_pending=FALSE;
        }
        retained_reservation_flush(&reservation_log);
        retained_identity_flush(&identity_journal);
        if(k==2)audio_identity_admitted(buf,next.generation,sent[k],sent[k]?1:0,live_clock->last_run[k]-origin,GST_BUFFER_DURATION(buf));
        else video_identity_admitted(buf,caps[k],k,next.generation,sent[k],sent[k]?1:0,live_clock->last_run[k]-origin);
      }
      if(timing){
        timing->accepted=1;
        timing->identity_done_us=(gst_util_get_timestamp()-handoff->started)/GST_USECOND;
      }
      dur[k]=GST_BUFFER_DURATION(buf);sent[k]++;
      if(extra_head){
        if(!retained_audio_retire(forward_extra,extra_head,ar))goto drain;
        if(restart&&!forward_extra->n){
          final_us=(gst_util_get_timestamp()-handoff->started)/GST_USECOND;
          final_extra=forward_extra->retired;
          final_spent=(guint)(handoff->consumed&&!handoff->armed&&handoff->requalification_spent);
          if(!natural)fprintf(stderr,"C545D_FINAL_ADMIT,extra=%u,elapsed_us=%llu,spent=%u,publication=0\n",
            final_extra,(unsigned long long)final_us,final_spent);
        }
        if(gst_util_get_timestamp()>=deadline){hold_abort="after_fifo_enqueue";goto drain;}
      }else{gst_sample_unref(held[k]);held[k]=NULL;}
      /* The push already succeeded: account for this exact row and release
       * its ownership first. Do not replay/undo it or admit another row
       * once a snapshot crossing (including observer invalidity) is seen. */
      if(rolling_unstable){
        fprintf(stderr,"C545D_ROLLING_SR_CROSS_STOP,track=%u,row=%llu,sent=%llu/%llu/%llu,pushed=1,publication=0\n",
          k,(unsigned long long)(sent[k]-1),(unsigned long long)sent[0],
          (unsigned long long)sent[1],(unsigned long long)sent[2]);
        hold_abort="rolling_cross";drain_reason=C545D_E_DOMAIN;goto drain;
      }
      /* Separate post-FIFO arm: no extra buffering or waiting for the
       * requested report; continue ordinary admission checks. */
      if(rolling_refuse&&rolling_live&&!rolling_request&&natural_reported&&
         rolling_rows>=10&&sent[0]>2&&sent[1]>2&&sent[2]>2+final_extra&&
         reservation_sr_snapshot_current(&rolling_snapshot)){
        rolling_arm_snapshot=rolling_snapshot;
        rolling_request=gst_util_get_timestamp();
        gboolean published=rolling_path&&*rolling_path&&!g_file_test(rolling_path,G_FILE_TEST_EXISTS)&&
          g_file_set_contents(rolling_path,"1",1,NULL);
        rolling_request_return=gst_util_get_timestamp();
        fprintf(stderr,"C545D_ROLLING_SR_ARM,published=%u,rows=%u,sent=%llu/%llu/%llu,versions=%llu/%llu,request_ns=%llu,return_ns=%llu,publication=0\n",
          (guint)published,rolling_rows,(unsigned long long)sent[0],(unsigned long long)sent[1],
          (unsigned long long)sent[2],(unsigned long long)rolling_arm_snapshot.version[0],
          (unsigned long long)rolling_arm_snapshot.version[1],(unsigned long long)rolling_request,
          (unsigned long long)rolling_request_return);
        if(!published){hold_abort="rolling_request";drain_reason=C545D_E_DOMAIN;goto drain;}
      }
      progress=TRUE;
      gboolean at_four=four_wire&&sent[0]==1&&sent[1]==1&&sent[2]==2;
      if(six_mode&&!six_complete&&(at_four||(sent[0]==2&&sent[1]==2&&sent[2]==2))){
        guint64 now=gst_util_get_timestamp();if(now>=deadline){hold_abort="after_six_enqueue";goto drain;}
        if(at_four)four_us=(now-handoff->started)/GST_USECOND;
        else{six_complete=TRUE;six_us=(now-handoff->started)/GST_USECOND;}
        /* Distinct hosted negative: after four or six actual accepted samples,
         * before retiring any extra audio, ask for a real contradictory
         * SR. Never continue this arm, even if coverage is missing.
         * This is not a general mid-stream SR revision policy. */
        if(partial_wire){
          if(!late_sr_path||!*late_sr_path||!post_guard||!natural||!journal_identity||
             preplay_sr_result!=1||postact_result!=1||!forward_extra||!forward_extra->n||
             forward_extra->retired||held[0]||held[1]||held[2]||
             (at_four?(!second_held[0]||!second_held[1]):(second_held[0]||second_held[1]))||
             second_held[2]||!reservation_sr_snapshot_current(&postact_proof))goto drain;
          /* Include the two untouched video keys in the full rejoin. */
          if(at_four)partial_witness=prefix_keys;
          /* The original old clock is distinct from the fresh live clock.
           * Complete the witness with old endpoints and untouched FIFO. */
          for(guint j=0;j<3;j++){
            partial_witness.row[j][0]=(PartialSrRow){last_committed_raw[j],clock->last_ref[j]};
            partial_witness.n[j]=3;
          }
          if(forward_extra->head||forward_extra->discarded||
             forward_extra->n>RETAIN_AUDIO_SLOTS-2)goto drain;
          for(guint j=0;j<forward_extra->n;j++){
            if(!partial_sr_sample(&partial_witness.row[2][j+3],forward_extra->slot[j]))goto drain;
            partial_witness.n[2]++;
          }
          partial_sr_rejoin(&partial_before,&partial_witness,&postact_proof,attr,reject_rtp,reservation_ids);
          if(partial_before.result!=1||partial_before.checked!=9+forward_extra->n||
             partial_before.snapshot.version[0]!=postact_proof.version[0]||
             partial_before.snapshot.version[1]!=postact_proof.version[1]||
             retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE)||
             gst_util_get_timestamp()>=deadline)goto drain;
          late_sr_request_time=gst_util_get_timestamp();
          guint64 limit=MIN(deadline,late_sr_request_time+40*GST_MSECOND);
          /* Freeze the arm evidence before request publication; emit it
           * only after the terminal decision. Keep the original timestamp
           * and deadline (publication itself counts toward the window). */
          partial_arm_fifo=forward_extra->n;
          late_sr_requested=!g_file_test(late_sr_path,G_FILE_TEST_EXISTS)&&
            g_file_set_contents(late_sr_path,"1",1,NULL);
          partial_request_return=gst_util_get_timestamp();
          /* Wake on actual receiver-ring insertion instead of relying
           * on a Windows sleep tick. The original request deadline stays
           * absolute; the 1ms slice still bounds nominal health polling.
           * Snapshot BEFORE lookup and compare under lock before waiting
           * so a revision arriving between lookup and wait cannot be lost. */
          SrState *wait_sr=postact_proof.sr[0];
          GCond revision_cond;g_cond_init(&revision_cond);
          gboolean installed=FALSE;
          g_mutex_lock(&wait_sr->lock);
          if(!wait_sr->revision_waiter){
            wait_sr->revision_waiter=&revision_cond;installed=TRUE;
          }
          g_mutex_unlock(&wait_sr->lock);
          guint waits=0,wakes=0;
          while(installed&&late_sr_requested&&gst_util_get_timestamp()<limit&&
                !retained_stop(session,stop_path)&&retained_input_ok(ib,sink,TRUE)){
            guint64 observed;
            g_mutex_lock(&wait_sr->lock);
            observed=wait_sr->total;
            gboolean valid=!wait_sr->invalid&&!wait_sr->failed;
            g_mutex_unlock(&wait_sr->lock);
            if(!valid)break;
            if(late_sr_relation(&postact_proof,reservation_ids[2],late_sr_request_time,limit,
                 &late_sr_old,&late_sr_new,&late_sr_version,&late_sr_residual,partial_compatible)){
              late_sr_found=TRUE;break;
            }
            g_mutex_lock(&wait_sr->lock);
            guint64 now=gst_util_get_timestamp();
            if(wait_sr->total==observed&&!wait_sr->invalid&&!wait_sr->failed&&now<limit){
              /* Use a relative bounded duration to form the GLib clock
               * deadline; no assumption that clock epochs are identical. */
              gint64 until=g_get_monotonic_time()+(gint64)((MIN(GST_MSECOND,limit-now)+999)/1000);
              waits++;
              if(g_cond_wait_until(&revision_cond,&wait_sr->lock,until))wakes++;
            }
            g_mutex_unlock(&wait_sr->lock);
          }
          late_sr_check_time=gst_util_get_timestamp();
          g_mutex_lock(&wait_sr->lock);
          if(installed)wait_sr->revision_waiter=NULL;
          g_mutex_unlock(&wait_sr->lock);
          g_cond_clear(&revision_cond);
          partial_waits=waits;partial_wakes=wakes;partial_wait_installed=installed;
          partial_wire_current=reservation_sr_snapshot_current(&postact_proof);
          if(late_sr_found&&late_sr_check_time<limit&&!partial_wire_current)
            partial_sr_rejoin(&partial_after,&partial_witness,&postact_proof,attr,reject_rtp,reservation_ids);
          /* A changed revision alone cannot establish denial. Require a
           * stable rejoin failure at the same previously qualified old
           * audio key, after both video prefixes have joined. */
          partial_wire_denied=!partial_compatible&&late_sr_found&&late_sr_check_time<limit&&
            !partial_wire_current&&partial_after.result==0&&partial_after.checked==7&&
            partial_after.bad_track==2&&partial_after.bad_row==0&&
            partial_after.snapshot.version[0]>=late_sr_version&&
            !retained_stop(session,stop_path);
          late_sr_decision_time=gst_util_get_timestamp();
          partial_wire_denied=partial_wire_denied&&late_sr_decision_time<deadline;
          if(at_four){
            if(!partial_wire_denied||slot!=0){hold_abort="four_unqualified";goto drain;}
            /* Next slot must exercise the ordinary pre-push guard. */
            continue;
          }
          if(partial_compatible){
            /* Require a complete strict rejoin, not merely a normal
             * report or changed version, before retiring the FIFO. */
            partial_compatible_pass=late_sr_found&&late_sr_check_time<limit&&
              !partial_wire_current&&partial_after.result==1&&
              partial_after.checked==9+forward_extra->n&&
              partial_after.snapshot.version[0]>=late_sr_version&&
              reservation_sr_snapshot_current(&partial_after.snapshot)&&
              !retained_stop(session,stop_path)&&retained_input_ok(ib,sink,TRUE);
            late_sr_decision_time=gst_util_get_timestamp();
            partial_compatible_pass=partial_compatible_pass&&late_sr_decision_time<limit;
            if(!partial_compatible_pass){hold_abort="partial_compatible";drain_reason=C545D_E_DOMAIN;goto drain;}
            if(rolling_sr)rolling_snapshot=partial_after.snapshot;
          }else{hold_abort="partial_wire";drain_reason=C545D_E_DOMAIN;goto drain;}
        }
        /* Hosted-only expiry after a real accepted prefix, before any
         * further pull or enqueue. Keep the original deadline and FIFO. */
        if(partial_expiry&&forward_extra&&forward_extra->n){
          if(handoff->budget!=240*GST_MSECOND||forward_extra->retired||
             held[0]||held[1]||held[2]||second_held[0]||second_held[1]||second_held[2])
            goto drain;
          fprintf(stderr,"C545D_NATURAL_PARTIAL_EXPIRY_ARM,take_us=%llu,first_us=%llu,six_us=%llu,sent=2/2/2,fifo=%u,publication=0\n",
            (unsigned long long)take_us,(unsigned long long)first_us,(unsigned long long)six_us,forward_extra->n);
          while((now=gst_util_get_timestamp())<deadline){
            if(retained_stop(session,stop_path)){operator_cut=first_triplet;goto drain;}
            g_usleep((gulong)((deadline-now+GST_USECOND-1)/GST_USECOND));
          }
          if(retained_stop(session,stop_path)){operator_cut=first_triplet;goto drain;}
          fprintf(stderr,"C545D_NATURAL_PARTIAL_EXPIRY,elapsed_us=%llu,remaining=%u,appsink=%llu/%llu/%llu,publication=0\n",
            (unsigned long long)((now-handoff->started)/GST_USECOND),forward_extra->n,
            (unsigned long long)gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[0])),
            (unsigned long long)gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[1])),
            (unsigned long long)gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[2])));
          hold_abort="hold_deadline";goto drain;
        }
        if(!natural){fprintf(stderr,post_reject?"C545D_POST_REJECT_SIX_ADMITTED,rows=6,elapsed_us=%llu,clock_generation=%llu,publication=0\n":
          "C545D_WORKER_CADENCE_SIX_ADMITTED,rows=6,elapsed_us=%llu,clock_generation=%llu,publication=0\n",
          (unsigned long long)six_us,(unsigned long long)live_clock->generation);fflush(stderr);}
      }
      if(!first_triplet&&sent[0]&&sent[1]&&sent[2]){
        guint64 now=gst_util_get_timestamp();if(now>=deadline){hold_abort="after_first_enqueue";goto drain;}
        first_triplet=TRUE;
        first_us=(now-handoff->started)/GST_USECOND;
        if(!natural){fprintf(stderr,"C545D_WORKER_TRANSFER_FIRST_TRIPLET,elapsed_us=%llu,clock_generation=%llu,publication=0\n",
          (unsigned long long)first_us,(unsigned long long)live_clock->generation);fflush(stderr);}
      }
    }
    /* Emit captured timestamps after all held rows retire, not between
     * first triplet, six-row admission and the last FIFO enqueue. */
    if(natural&&!natural_reported&&first_triplet&&six_complete&&forward_extra&&!forward_extra->n){
      if(rolling_observe&&partial_final_guard_pending){
        retained_post_guard_report(n,"final",partial_final_guard_ok);
        partial_final_guard_pending=FALSE;
      }
      retained_reservation_flush(&reservation_log);
      retained_identity_flush(&identity_journal);
      fprintf(stderr,"C545D_WORKER_TRANSFER_TAKE,old=1,new=2,elapsed_us=%llu,clock_generation=%llu,publication=0\n",
        (unsigned long long)take_us,(unsigned long long)live_clock->generation);
      fprintf(stderr,"C545D_WORKER_TRANSFER_FIRST_TRIPLET,elapsed_us=%llu,clock_generation=%llu,publication=0\n",
        (unsigned long long)first_us,(unsigned long long)live_clock->generation);
      fprintf(stderr,"C545D_POST_REJECT_SIX_ADMITTED,rows=6,elapsed_us=%llu,clock_generation=%llu,publication=0\n",
        (unsigned long long)six_us,(unsigned long long)live_clock->generation);
      fprintf(stderr,"C545D_FINAL_ADMIT,extra=%u,elapsed_us=%llu,spent=%u,publication=0\n",
        final_extra,(unsigned long long)final_us,final_spent);
      retained_first_timing_report(first_timing);
      natural_reported=TRUE;fflush(stderr);
    }
    if(!progress)g_usleep(1000);
  }
  covered=!retry_trial&&!stop_trial&&first_triplet&&(!six_mode||six_complete)&&sent[0]>=20&&sent[1]>=20&&sent[2]==target_audio&&!held[0]&&!held[1]&&!held[2]&&(!forward_extra||(!forward_extra->n&&forward_extra->received==forward_extra->retired));
drain:
  if(partial_final_guard_pending){
    retained_post_guard_report(n,"final",partial_final_guard_ok);
    partial_final_guard_pending=FALSE;
  }
  if(four_wire&&partial_arm_fifo){
    fprintf(stderr,"C545D_FOUR_WIRE_ARM,take_us=%llu,first_us=%llu,four_us=%llu,sent=1/1/2,fifo=%u,publication=0\n",
      (unsigned long long)take_us,(unsigned long long)first_us,(unsigned long long)four_us,partial_arm_fifo);
    fprintf(stderr,"C545D_FOUR_WIRE_DECISION,denied=%u,sent=1/1/2,fifo=%u,publication=0\n",
      (guint)(partial_wire_denied&&prefix_denied),partial_arm_fifo);
  }else if(partial_arm_fifo){
    fprintf(stderr,"C545D_PARTIAL_WIRE_ARM,take_us=%llu,first_us=%llu,six_us=%llu,sent=2/2/2,fifo=%u,publication=0\n",
      (unsigned long long)take_us,(unsigned long long)first_us,(unsigned long long)six_us,partial_arm_fifo);
    if(partial_compatible)fprintf(stderr,"C545D_PARTIAL_COMPATIBLE_DECISION,pass=%u,sent=2/2/2,fifo=%u,publication=0\n",
      (guint)partial_compatible_pass,partial_arm_fifo);
    else fprintf(stderr,"C545D_PARTIAL_WIRE_DECISION,denied=%u,sent=2/2/2,fifo=%u,publication=0\n",
      (guint)partial_wire_denied,partial_arm_fifo);
  }
  retained_reservation_flush(&reservation_log);
  retained_identity_flush(&identity_journal);
  stage=6;
  if(natural&&!covered){
    if(!natural_reported)retained_first_timing_report(first_timing);
    fprintf(stderr,"C545D_NATURAL_ABORT_POINT,point=%s,take_us=%llu,first_us=%llu,six_us=%llu,final_us=%llu,sent=%llu/%llu/%llu,reported=%u,publication=0\n",
      hold_abort?hold_abort:"other",(unsigned long long)take_us,(unsigned long long)first_us,
      (unsigned long long)six_us,(unsigned long long)final_us,(unsigned long long)sent[0],
      (unsigned long long)sent[1],(unsigned long long)sent[2],(guint)natural_reported);
  }
  /* A test reaching its intended coverage requests a finite fixture stop.
   * An actual Stop is separately latched. Unexpected faults must NOT be
   * relabelled as operator Stop; unknown input health remains terminal.
   * Freeze admission, explicitly release unadmitted samples, drain the
   * accepted prefix. Do not grant retry on an unqualified transport guess. */
  if(covered)c545d_session_request_stop(session,session->id);
  gboolean stopped=retained_stop(session,stop_path);
  if(stopped){drain_reason=C545D_E_OPERATOR;retry_cut=FALSE;}
  operator_cut=operator_cut&&stopped&&first_triplet&&sent[0]&&sent[1]&&sent[2]&&!audit.refusal;
  if(operator_cut){
    fprintf(stderr,"C545D_WORKER_POSTCLAIM_OPERATOR_CUT,new_audio=%llu,publication=0\n",(unsigned long long)sent[2]);fflush(stderr);
  }
  if(natural&&!covered){
    /* No replay. Retire unaccepted audio to the same bounded isolation
     * sink even when the old epoch can no longer be resumed. */
    refused_take(held[2]);refused_take(second_held[2]);
    for(guint i=0;i<restart_rows.n;i++)
      refused_take(restart_rows.slot[(restart_rows.head+i)%RETAIN_AUDIO_SLOTS]);
    fprintf(stderr,"C545D_NATURAL_DRAIN,expired=%u,elapsed_us=%llu,audio_sent=%llu,isolated=%u,publication=0\n",
      (guint)(gst_util_get_timestamp()>=deadline),(unsigned long long)((gst_util_get_timestamp()-handoff->started)/GST_USECOND),
      (unsigned long long)sent[2],refused_pcm.count);
  }
  guint unadmitted=0;
  for(guint k=0;k<3;k++){
    if(held[k]){gst_sample_unref(held[k]);held[k]=NULL;unadmitted++;}
    if(second_held[k]){gst_sample_unref(second_held[k]);second_held[k]=NULL;unadmitted++;}
  }
  if(forward_extra){unadmitted+=forward_extra->n;retained_audio_clear(forward_extra);}
  fprintf(stderr,"C545D_WORKER_POSTCLAIM_DRAIN,reason=%u,operator_latched=%u,target_reached=%u,unadmitted=%u,publication=0\n",
    (guint)drain_reason,(guint)stopped,(guint)covered,unadmitted);fflush(stderr);
  if(!c545d_epoch_request(&session->epoch,drain_reason))goto done;
  for(guint k=0;k<3;k++)if(gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK||
    !c545d_epoch_track_eos(&session->epoch,next.generation,k))goto done;
  guint64 eos_deadline=gst_util_get_timestamp()+60*GST_SECOND;
  while(!audit.eos&&gst_util_get_timestamp()<eos_deadline){
    GstMessage *m=gst_bus_timed_pop(ob,GST_SECOND);
    if(m){gboolean ok=output_message(m,&audit,&session->epoch,&busgate);gst_message_unref(m);if(!ok)goto done;}
  }
  closed=audit.eos&&!audit.refusal&&(operator_cut?audit.opened>0:audit.opened==(continue_trial?2u:1u))&&audit.closed==audit.opened&&
    c545d_fragment_complete(&busgate.fragments,&session->epoch);
  for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(src[k])||
    gst_app_src_get_current_level_bytes(src[k])||session->epoch.accepted[k]!=sent[k]||
    !active_prefix_drained(active_prefix[k]))closed=FALSE;
  if(partial_expiry||partial_wire||prefix_denied){
    for(guint k=0;k<3;k++)
      fprintf(stderr,"C545D_PARTIAL_QUEUE,track=%u,sent=%llu,accepted=%llu,level=%llu,bytes=%llu,publication=0\n",
        k,(unsigned long long)sent[k],(unsigned long long)session->epoch.accepted[k],
        (unsigned long long)gst_app_src_get_current_level_buffers(src[k]),
        (unsigned long long)gst_app_src_get_current_level_bytes(src[k]));
  }
  if(closed)closed=gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
    gst_element_get_state(out,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
  if(partial_expiry||partial_wire||prefix_denied){
    GstState actual=GST_STATE_VOID_PENDING;
    gboolean is_null=gst_element_get_state(out,&actual,NULL,0)==GST_STATE_CHANGE_SUCCESS&&actual==GST_STATE_NULL;
    fprintf(stderr,"C545D_PARTIAL_CLOSURE,closed=%u,eos=%u,opened=%u,fragments=%u,null=%u,publication=0\n",
      (guint)closed,(guint)audit.eos,audit.opened,audit.closed,(guint)is_null);
  }
  if(retry_cut&&retained_postclaim_input(ib,w,t,sink,&transport_proof)!=1){
    retry_cut=FALSE;closed=FALSE;
  }
  /* A timed-out writer is terminal even after a clean partial EOS.
   * Keep the old guards until both graphs stop, independently of how
   * the deadline was reached. Never promote a partial prefix to success. */
  if(post_guard&&natural&&reserved&&playing&&closed&&!covered&&!retry_cut&&!stopped&&
     hold_abort&&gst_util_get_timestamp()>=deadline&&
     (!strcmp(hold_abort,"hold_deadline")||!strcmp(hold_abort,"before_enqueue")||
      !strcmp(hold_abort,"after_fifo_enqueue")||!strcmp(hold_abort,"after_six_enqueue")||
      !strcmp(hold_abort,"after_first_enqueue"))){
    GstState actual=GST_STATE_VOID_PENDING;
    if(gst_element_get_state(out,&actual,NULL,0)==GST_STATE_CHANGE_SUCCESS&&actual==GST_STATE_NULL&&
       retained_post_guard_check(guards,guard_info,n,"expired")){
      for(guint i=0;i<n;i++){
        deferred->handles[i]=guards[i];deferred->info[i]=guard_info[i];
        guards[i]=INVALID_HANDLE_VALUE;deferred->count++;
      }
      deferred->terminal_expiry=TRUE;
      fprintf(stderr,"C545D_POST_REJECT_GUARD_PARTIAL_CUSTODY,count=%u,candidate_null=1,reserved=1,audio=%llu,publication=0\n",
        deferred->count,(unsigned long long)sent[2]);
    }
  }
  if(((partial_wire_denied&&sent[0]==2&&sent[1]==2&&sent[2]==2)||
      (prefix_denied&&sent[0]&&sent[1]&&sent[2]&&sent[0]<=2&&sent[1]<=2&&sent[2]<=2&&
       sent[0]+sent[1]+sent[2]<6))&&post_guard&&natural&&reserved&&playing&&closed&&!covered&&
     !retry_cut&&!stopped&&
     deferred&&!deferred->count&&n>=1&&n<=4){
    GstState actual=GST_STATE_VOID_PENDING;
    if(gst_element_get_state(out,&actual,NULL,0)==GST_STATE_CHANGE_SUCCESS&&actual==GST_STATE_NULL&&
       retained_post_guard_check(guards,guard_info,n,"sr_refused")){
      for(guint i=0;i<n;i++){
        deferred->handles[i]=guards[i];deferred->info[i]=guard_info[i];
        guards[i]=INVALID_HANDLE_VALUE;deferred->count++;
      }
      deferred->terminal_sr_refusal=TRUE;
      if(prefix_denied)fprintf(stderr,"C545D_PREFIX_SR_CUSTODY,count=%u,sent=%llu/%llu/%llu,publication=0\n",
        deferred->count,(unsigned long long)sent[0],(unsigned long long)sent[1],(unsigned long long)sent[2]);
      else fprintf(stderr,"C545D_POST_REJECT_GUARD_PARTIAL_SR_CUSTODY,count=%u,candidate_null=1,reserved=1,audio=2,publication=0\n",deferred->count);
    }
  }
  if(rolling_denied&&post_guard&&natural&&reserved&&playing&&closed&&!covered&&
     !retry_cut&&!stopped&&!rolling_crossed&&forward_extra&&!forward_extra->n&&
     !refused_pcm.failed&&refused_pcm.count<=1&&
     deferred&&!deferred->count&&n>=1&&n<=4){
    GstState actual=GST_STATE_VOID_PENDING;
    if(gst_element_get_state(out,&actual,NULL,0)==GST_STATE_CHANGE_SUCCESS&&actual==GST_STATE_NULL&&
       retained_post_guard_check(guards,guard_info,n,"sr_refused")){
      for(guint i=0;i<n;i++){
        deferred->handles[i]=guards[i];deferred->info[i]=guard_info[i];
        guards[i]=INVALID_HANDLE_VALUE;deferred->count++;
      }
      deferred->terminal_sr_refusal=TRUE;
      fprintf(stderr,"C545D_ROLLING_SR_CUSTODY,count=%u,candidate_null=1,reserved=1,sent=%llu/%llu/%llu,publication=0\n",
        deferred->count,(unsigned long long)sent[0],(unsigned long long)sent[1],(unsigned long long)sent[2]);
    }
  }
  /* Hosted observation only AFTER clean terminal closure and custody.
   * Never pull, enqueue, reopen, or alter timestamps. Use existing input
   * queues, not extra media storage; stop at observed capacity or budget.
   * A late or missing SR supplies no recovery authorization. */
  if(rolling_observe&&rolling_denied&&deferred&&deferred->terminal_sr_refusal&&
     rolling_fault_arrival&&rolling_fault_version&&rolling_snapshot.sr[0]){
    SrState *s=rolling_snapshot.sr[0];
    guint64 began=gst_util_get_timestamp(),ended=began;
    guint64 limit=rolling_fault_arrival+240*GST_MSECOND;
    guint64 initial[3]={0},levels[3]={0},peak[3]={0},version=0;
    guint samples=0,reason=0;
    gboolean healthy=FALSE;
    do{
      for(guint k=0;k<3;k++){
        levels[k]=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]));
        if(!samples)initial[k]=levels[k];
        peak[k]=MAX(peak[k],levels[k]);
      }
      samples++;
      healthy=retained_input_ok(ib,sink,FALSE);
      g_mutex_lock(&s->lock);
      version=s->total;
      gboolean valid=!s->invalid&&!s->failed&&version>=rolling_fault_version&&
        version-rolling_fault_version<SR_CAP;
      g_mutex_unlock(&s->lock);
      ended=gst_util_get_timestamp();
      if(retained_stop(session,stop_path)){reason=3;break;}
      if(!healthy||!valid){reason=4;break;}
      if(levels[0]>=8||levels[1]>=8||levels[2]+refused_pcm.count>=8){reason=2;break;}
      if(ended>=limit){reason=1;break;}
      g_usleep((gulong)MIN(G_GUINT64_CONSTANT(1000),(limit-ended+GST_USECOND-1)/GST_USECOND));
    }while(TRUE);
    fprintf(stderr,"C545D_ROLLING_SR_OBSERVATION,reason=%u,healthy=%u,samples=%u,arrival_ns=%llu,decision_ns=%llu,begin_ns=%llu,end_ns=%llu,limit_ns=%llu,version=%llu/%llu,initial=%llu/%llu/%llu,levels=%llu/%llu/%llu,peak=%llu/%llu/%llu,isolated=%u,pulled=0,pushed=0,publication=0\n",
      reason,(guint)healthy,samples,(unsigned long long)rolling_fault_arrival,
      (unsigned long long)rolling_fault_decision,(unsigned long long)began,(unsigned long long)ended,
      (unsigned long long)limit,(unsigned long long)rolling_fault_version,(unsigned long long)version,
      (unsigned long long)initial[0],(unsigned long long)initial[1],(unsigned long long)initial[2],
      (unsigned long long)levels[0],(unsigned long long)levels[1],(unsigned long long)levels[2],
      (unsigned long long)peak[0],(unsigned long long)peak[1],(unsigned long long)peak[2],refused_pcm.count);
  }
  if(post_guard&&closed&&covered&&!retained_post_guard_check(guards,guard_info,n,"closed"))closed=FALSE;
  if(closed&&(covered||retry_cut||operator_cut)){
    for(guint i=0;i<n;i++){
      if(guard_trial){
        deferred->handles[i]=guards[i];deferred->info[i]=guard_info[i];
        guards[i]=INVALID_HANDLE_VALUE;deferred->count++;
      }else{
        gchar *after=closed_fixture_hash(old_prefix,i);
        gboolean same=after&&!strcmp(after,hashes[i]);g_free(after);if(!same){closed=FALSE;break;}
      }
    }
  }
  if(closed&&(covered||retry_cut||operator_cut))for(guint k=0;k<3;k++)
    fprintf(stderr,"C545D_WORKER_NEXT_QUEUE,track=%u,startup=1,cursor=1,sent=%llu,eos=1,level=0,bytes=0,pending=0\n",k,(unsigned long long)sent[k]);
done:
  if(rolling_observe)fprintf(stderr,"C545D_OBSERVE_STAGE4_GATE,gate=%u,proposal_bits=%u,outcomes=%u,old_valid=%u,new_valid=%u,same=%u,publication=0\n",
    observation_gate,observation_proposal,observation_outcomes,observation_old,observation_new,observation_same);
  if(partial_final_guard_pending)
    retained_post_guard_report(n,"final",partial_final_guard_ok);
  if(rolling_sr)fprintf(stderr,"C545D_ROLLING_SR_SUMMARY,rows=%u,changes=%u,crossed=%u,versions=%llu/%llu,publication=0\n",
    rolling_rows,rolling_changes,rolling_crossed,(unsigned long long)rolling_snapshot.version[0],
    (unsigned long long)rolling_snapshot.version[1]);
  if(partial_wire)fprintf(stderr,"C545D_PARTIAL_REVISION_WAIT,installed=%u,waits=%u,wakes=%u,publication=0\n",
    (guint)partial_wait_installed,partial_waits,partial_wakes);
  if(partial_wire)fprintf(stderr,"C545D_PARTIAL_REJOIN,baseline=%d,checked=%u,versions=%llu/%llu,at_ns=%llu,recheck=%d,rechecked=%u,bad=%u/%u,new_versions=%llu/%llu,after_ns=%llu,publication=0\n",
    partial_before.result,partial_before.checked,(unsigned long long)partial_before.snapshot.version[0],
    (unsigned long long)partial_before.snapshot.version[1],(unsigned long long)partial_before.at,
    partial_after.result,partial_after.checked,partial_after.bad_track,partial_after.bad_row,
    (unsigned long long)partial_after.snapshot.version[0],(unsigned long long)partial_after.snapshot.version[1],
    (unsigned long long)partial_after.at);
  if(partial_wire)fprintf(stderr,"C545D_PARTIAL_TIMING_DETAIL,hold_ns=%llu,health_done_ns=%llu,levels_done_ns=%llu,guard_done_ns=%llu,request_return_ns=%llu,publication=0\n",
    (unsigned long long)handoff->started,(unsigned long long)partial_health_done,
    (unsigned long long)partial_levels_done,(unsigned long long)partial_guard_done,
    (unsigned long long)partial_request_return);
  retained_reservation_flush(&reservation_log);
  retained_identity_flush(&identity_journal);
  /* Capture zero accepted/queued evidence BEFORE NULL can flush queues.
   * Only a never-enqueued activated graph can take this terminal path. */
  if(postact_abort&&reserved&&playing){
    postact_zero=!sent[0]&&!sent[1]&&!sent[2]&&!audit.opened;
    for(guint k=0;k<3;k++)if(!src[k]||gst_app_src_get_current_level_buffers(src[k])||
      gst_app_src_get_current_level_bytes(src[k])||session->epoch.accepted[k])postact_zero=FALSE;
  }
  if(batch_status!=TRIPLET_PENDING)fprintf(stderr,"C545D_FIRST_BATCH,status=%d,publication=0\n",(int)batch_status);
  if(postact_checked)fprintf(stderr,"C545D_POST_ACTIVATION_SR,checked=1,initial_current=%u,result=%u,activation_return_ns=%llu,set_rc=%u,observed_rc=%u,state=%u,pending=%u,zero_before_null=%u,publication=0\n",
    (guint)postact_initial_current,postact_result,(unsigned long long)activation_return,
    (guint)activation_rc,(guint)activation_observed_rc,(guint)activation_state,(guint)activation_pending,(guint)postact_zero);
  if(late_sr_path)fprintf(stderr,"%s,requested=%u,%s=%u,initial_current=%u,result=%u,hold_ns=%llu,request_ns=%llu,check_ns=%llu,decision_ns=%llu,old_version=%llu,new_version=%llu,session=%u,ssrc=%u,old_tick=%u,old_ntp=%llu,old_arrival_ns=%llu,new_tick=%u,new_ntp=%llu,new_arrival_ns=%llu,residual_ns=%llu,publication=0\n",
    partial_compatible?"C545D_PARTIAL_WIRE_COMPATIBLE":partial_wire?"C545D_PARTIAL_WIRE_REFUSAL":postact_wire?"C545D_POST_ACTIVATION_WIRE_REFUSAL":"C545D_PREPLAY_WIRE_REFUSAL",
    (guint)late_sr_requested,partial_compatible?"observed":"conflict",(guint)late_sr_found,(guint)(partial_wire?partial_wire_current:postact_wire?postact_initial_current:preplay_initial_current),partial_compatible?(guint)partial_compatible_pass:partial_wire?0u:postact_wire?postact_result:preplay_sr_result,
    (unsigned long long)handoff->started,(unsigned long long)late_sr_request_time,
    (unsigned long long)late_sr_check_time,(unsigned long long)late_sr_decision_time,
    (unsigned long long)sr_proof.version[0],(unsigned long long)late_sr_version,
    late_sr_new.session,late_sr_new.ssrc,late_sr_old.tick,(unsigned long long)late_sr_old.ntp,
    (unsigned long long)late_sr_old.arrival,late_sr_new.tick,(unsigned long long)late_sr_new.ntp,
    (unsigned long long)late_sr_new.arrival,(unsigned long long)late_sr_residual);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  for(guint k=0;k<3;k++)if(active_prefix[k])active_prefix_unref(active_prefix[k]);
  /* Keep the old closed-file guards through terminal audit even when the
   * final FIFO preflight refuses. This is not a new owner or a retry.
   * Candidate output has never played; verify its actual NULL state. */
  if(guard_preflight_refused&&!reserved&&!playing&&out&&deferred&&!deferred->count&&n>=1&&n<=4){
    GstState state=GST_STATE_VOID_PENDING;
    gboolean all=gst_element_get_state(out,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL;
    for(guint i=0;i<n;i++)if(guards[i]==INVALID_HANDLE_VALUE)all=FALSE;
    if(all){
      for(guint i=0;i<n;i++){
        deferred->handles[i]=guards[i];deferred->info[i]=guard_info[i];
        guards[i]=INVALID_HANDLE_VALUE;deferred->count++;
      }
      deferred->refused=TRUE;
      fprintf(stderr,"C545D_FORWARD_GUARD_REFUSED_CUSTODY,count=%u,candidate_null=1,reserved=0,publication=0\n",deferred->count);fflush(stderr);
    }
  }
  /* Keep terminal custody for pre-activation refusal, or the distinct
   * post-activation SR refusal with a proven empty accepted prefix.
   * No recovery, epoch revival or hash claim. */
  if((guard_expired||guard_sr_refused)&&reserved&&(!playing||((guard_sr_refused||batch_status==TRIPLET_TIMEOUT)&&postact_zero))&&out&&deferred&&!deferred->count&&n>=1&&n<=4){
    GstState state=GST_STATE_VOID_PENDING;
    gboolean all=gst_element_get_state(out,&state,NULL,0)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL&&
      !sent[0]&&!sent[1]&&!sent[2];
    for(guint k=0;k<3;k++)if(!src[k]||gst_app_src_get_current_level_buffers(src[k])||
      gst_app_src_get_current_level_bytes(src[k])||session->epoch.accepted[k])all=FALSE;
    if(all&&retained_post_guard_check(guards,guard_info,n,guard_sr_refused?"sr_refused":"expired")){
      for(guint i=0;i<n;i++){
        deferred->handles[i]=guards[i];deferred->info[i]=guard_info[i];
        guards[i]=INVALID_HANDLE_VALUE;deferred->count++;
      }
      deferred->terminal_sr_refusal=guard_sr_refused;
      deferred->terminal_expiry=!guard_sr_refused;
      fprintf(stderr,"%s,count=%u,candidate_null=1,reserved=1,new_admissions=0,publication=0\n",
        guard_sr_refused?"C545D_POST_REJECT_GUARD_SR_REFUSED_CUSTODY":"C545D_POST_REJECT_GUARD_EXPIRED_CUSTODY",deferred->count);fflush(stderr);
    }
  }
  /* A failed batch can leave a control ticket queued before NULL. Its
   * raw samples still belong to us. Isolate them independently of the
   * stricter empty-queue evidence above, without granting any retry. */
  gboolean batch_owned=postact_abort&&batch_status!=TRIPLET_PENDING&&
    batch_status!=TRIPLET_COMMITTED&&!sent[0]&&!sent[1]&&!sent[2];
  if(natural&&reserved&&(!playing||postact_zero||batch_owned)&&g_getenv("C545D_CI_REFUSED_PCM")){
    guint before_count=refused_pcm.count;
    refused_take(held[2]);refused_take(second_held[2]);
    for(guint i=0;i<restart_rows.n;i++)
      refused_take(restart_rows.slot[(restart_rows.head+i)%RETAIN_AUDIO_SLOTS]);
    fprintf(stderr,"C545D_NATURAL_EARLY_CLEANUP,owned=%u,isolated=%u,sent=%llu,publication=0\n",
      (guint)(held[2]!=NULL)+(guint)(second_held[2]!=NULL)+restart_rows.n,
      refused_pcm.count-before_count,(unsigned long long)sent[2]);
  }
  if(wire_cross_refuse){
    GstState actual=GST_STATE_VOID_PENDING;
    gboolean candidate_null=out&&gst_element_get_state(out,&actual,NULL,0)==GST_STATE_CHANGE_SUCCESS&&actual==GST_STATE_NULL;
    gboolean no_admissions=!reserved&&!playing&&!sent[0]&&!sent[1]&&!sent[2];
    guint owned=(guint)(held[2]!=NULL)+(guint)(second_held[2]!=NULL),prior=refused_pcm.count;
    for(guint k=0;k<3;k++)if(!src[k]||gst_app_src_get_current_level_buffers(src[k])||
      gst_app_src_get_current_level_bytes(src[k]))no_admissions=FALSE;
    if(no_admissions&&g_getenv("C545D_CI_REFUSED_PCM")){
      refused_take(held[2]);refused_take(second_held[2]);
    }
    fprintf(stderr,"C545D_WIRE_CROSS_REFUSAL,denied=%u,candidate_null=%u,new_admissions=%u,owned=%u,isolated=%u,consumed=%u,publication=0\n",
      (guint)wire_denied,(guint)candidate_null,(guint)!no_admissions,owned,refused_pcm.count-prior,
      (guint)(handoff->consumed&&!handoff->armed));
  }
  if(post_reject_negative&&!reserved&&g_getenv("C545D_CI_REFUSED_PCM")){
    refused_take(held[2]);
    refused_take(second_held[2]);
    for(guint i=0;i<restart_rows.n;i++)
      refused_take(restart_rows.slot[(restart_rows.head+i)%RETAIN_AUDIO_SLOTS]);
    /* Rejected evidence cannot authorize recording. Before input teardown,
     * isolate only the already queued prefix, never wait for another block.
     * This is the existing PCM budget, not extra admission capacity. */
    if(!g_strcmp0(g_getenv("C545D_CI_REFUSED_TAIL"),"1")&&
       !restart&&refused_pcm.count==2&&!refused_pcm.failed&&sink[2]){
      guint64 queued=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[2]));
      guint limit=(guint)MIN(queued,(guint64)(RETAIN_AUDIO_SLOTS-refused_pcm.count));
      guint taken=0;
      while(taken<limit&&!retained_stop(session,stop_path)&&gst_util_get_timestamp()<deadline){
        GstSample *tail=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[2]),0);
        if(!tail)break;
        GstBuffer *raw=gst_sample_get_buffer(tail);
        if(raw)audio_ingress_row(ingress,1,raw);
        refused_take(tail);
        gst_sample_unref(tail);
        if(refused_pcm.failed)break;
        taken++;
      }
      fprintf(stderr,"C545D_REFUSED_TAIL,queued=%llu,taken=%u,total=%u,new_admissions=0,publication=0\n",
        (unsigned long long)queued,taken,refused_pcm.count);
    }
  }
  retained_audio_clear(&restart_rows);
  if(restart&&!reserved)fprintf(stderr,"C545D_FINAL_DECLINE,received=%u,retired=%u,released=%u,isolated=%u,spent=%u,publication=0\n",
    restart_rows.received,restart_rows.retired,restart_rows.discarded,refused_pcm.count,
    (guint)(handoff->consumed&&!handoff->armed&&handoff->requalification_spent));
  guint cleanup_held=0;
  for(guint k=0;k<3;k++){if(held[k]){gst_sample_unref(held[k]);cleanup_held++;}if(second_held[k]){gst_sample_unref(second_held[k]);cleanup_held++;}if(src[k])gst_object_unref(src[k]);}
  if(post_reject)fprintf(stderr,"C545D_POST_REJECT_CLEANUP,unadmitted_held=%u,reserved=%u,publication=0\n",cleanup_held,(guint)reserved);
  if(cadence_trial)fprintf(stderr,"C545D_WORKER_CADENCE_CLEANUP,unadmitted_held=%u,reserved=%u,publication=0\n",cleanup_held,(guint)reserved);
  if(ob)gst_object_unref(ob);if(mux)gst_object_unref(mux);if(out)gst_object_unref(out);
  guint local_closed=0,local_close_errors=0;
  for(guint i=0;i<4;i++){
    if(guards[i]!=INVALID_HANDLE_VALUE){if(CloseHandle(guards[i]))local_closed++;else local_close_errors++;}
    g_free(hashes[i]);
  }
  if(post_guard)fprintf(stderr,"C545D_POST_REJECT_GUARD_DISPOSITION,deferred=%u,local_closed=%u,close_errors=%u,publication=0\n",
    deferred?deferred->count:0,local_closed,local_close_errors);
  if(local_close_errors)closed=FALSE;g_free(old_prefix);g_free(old_dir);g_free(root);g_free(prefix);g_free(path);
  gint result=reserved?(playing&&closed?((covered||operator_cut)&&session->epoch.reason==C545D_E_OPERATOR?1:retry_cut&&session->epoch.reason==C545D_E_TRANSPORT?2:-1):-1):0;
  if(result<0){
    /* No transfer retry or reuse of the old generation on unknown failures.
     * Leave an explicit terminal epoch for the existing session finalizer. */
    c545d_epoch_fail(&session->epoch);
    fprintf(stderr,"C545D_WORKER_POSTCLAIM_FAILED,reason=%u,stop_latched=%u,recoverable=0,publication=0\n",
      (guint)session->epoch.reason,(guint)c545d_session_stopped(session));fflush(stderr);
  }
  if(wire_cross_trial)fprintf(stderr,"C545D_WIRE_CROSS_AUDIT,exact=%u/%u,legacy_mask=%u,strict_denied_mask=%u,compared=%u,residual_ns=%llu,arrival_delta_ns=%llu,pass=%u,audit_only=1,publication=0\n",
    wire_cross.exact[0],wire_cross.exact[1],wire_cross.legacy_mask,wire_cross.strict_denied_mask,(guint)wire_cross.compared,
    (unsigned long long)wire_cross.residual_ns,(unsigned long long)wire_cross.arrival_delta_ns,(guint)wire_cross.pass);
  if(claim_timing_on){
    if(preplay_forced)fprintf(stderr,"C545D_PREPLAY_REJOIN_CONTROL,forced=1,initial_current=%u,result=%u,wire_change_proof=0,publication=0\n",(guint)preplay_initial_current,preplay_sr_result);
    fprintf(stderr,"C545D_PREPLAY_SR,checked=%u,result=%u,versions=%llu/%llu,playing=%u,sent=%llu/%llu/%llu,publication=0\n",
      (guint)preplay_sr_checked,preplay_sr_result,(unsigned long long)preplay_proof.version[0],
      (unsigned long long)preplay_proof.version[1],(guint)playing,
      (unsigned long long)sent[0],(unsigned long long)sent[1],(unsigned long long)sent[2]);
    fprintf(stderr,"C545D_RESERVATION_SR,rows=%u,versions=%llu/%llu,current=%u,reserved=%u,publication=0\n",
      rejoined,(unsigned long long)sr_proof.version[0],(unsigned long long)sr_proof.version[1],
      (guint)sr_current,(guint)reserved);
    /* Audit only, after cleanup. The first successful push is bracketed
     * by the existing attempt/return timestamps, not the triplet marker.
     * SR arrival is the observer's locked insertion time, not NIC time.
     * Snapshot at this point may precede the outer terminal SR census. */
    if(reserved&&sr_current&&sr_proof.sr[0]&&sr_proof.sr[1]){
      guint64 first_begin=G_MAXUINT64,first_end=0;
      guint first_track=3;
      for(guint k=0;k<3;k++){
        const RetainedFirstTiming *t=&first_timing[k];
        if(t->accepted&&t->last_attempt_us<=t->last_return_us&&
           t->last_attempt_us<first_begin){
          first_begin=t->last_attempt_us;first_end=t->last_return_us;first_track=k;
        }
      }
      /* A single publication has no first track. 3 is unknown, 4 is batch. */
      if(batch_status==TRIPLET_COMMITTED)first_track=4;
      for(guint k=0;k<2;k++){
        SrState *s=sr_proof.sr[k];
        SrRow rows[SR_CAP];
        guint64 total,begin;guint count=0,invalid,failed;
        g_mutex_lock(&s->lock);
        total=s->total;invalid=s->invalid;failed=s->failed;
        begin=total>SR_CAP?total-SR_CAP:0;
        guint64 from=MAX(begin,sr_proof.version[k]);
        for(guint64 i=from;i<total;i++)rows[count++]=s->rows[i%SR_CAP];
        g_mutex_unlock(&s->lock);
        gboolean complete=total>=sr_proof.version[k]&&begin<=sr_proof.version[k]&&!invalid&&!failed;
        fprintf(stderr,"C545D_POST_RESERVATION_SR_WINDOW,track=%u,version=%llu,snapshot=%llu,rows=%u,complete=%u,first_track=%u,first_begin_us=%llu,first_end_us=%llu,publication=0\n",
          k,(unsigned long long)sr_proof.version[k],(unsigned long long)total,count,(guint)complete,first_track,
          (unsigned long long)(first_track!=3?first_begin:0),(unsigned long long)first_end);
        for(guint j=0;j<count;j++){
          const SrRow *row=&rows[j];
          /* Compare in ns before converting to diagnostic microseconds.
           * A boundary tie or incomplete first admission remains unknown.
           * 1: before attempt, 2: after return, 0: overlapping/unknown. */
          guint relation=0;
          if(first_track!=3&&row->arrival>=handoff->started&&
             row->arrival>=claim_timing[9]){
            guint64 delta=row->arrival-handoff->started;
            if(delta/GST_USECOND<first_begin)relation=1;
            else if(delta/GST_USECOND>first_end)relation=2;
          }
          fprintf(stderr,"C545D_POST_RESERVATION_SR_ROW,track=%u,version=%llu,session=%u,ssrc=%u,tick=%u,ntp=%llu,arrival_ns=%llu,relation=%u,publication=0\n",
            k,(unsigned long long)(from+j+1),row->session,row->ssrc,row->tick,(unsigned long long)row->ntp,
            (unsigned long long)(row->arrival>=handoff->started?row->arrival-handoff->started:0),relation);
        }
      }
    }
    static const gchar *const names[]={"guards_open","output_bound","first_collected","first_window_begin",
      "first_window_return","owned_recheck_done","refusal","independent_return","final_guard_done","reservation"};
    for(guint i=0;i<G_N_ELEMENTS(claim_timing);i++){
      guint64 at=claim_timing[i];
      gboolean reached=at!=0&&at>=handoff->started;
      fprintf(stderr,"C545D_PRECLAIM_TIMING,step=%u,name=%s,reached=%u,elapsed_us=%llu,publication=0\n",
        i,names[i],(guint)reached,(unsigned long long)(reached?(at-handoff->started)/GST_USECOND:0));
    }
  }
  fprintf(stderr,"C545D_WORKER_TRANSFER_RESULT,stage=%u,result=%d,retained=%u,new_audio=%llu,legacy_fallback=%u,publication=0\n",
    stage,result,retained,(unsigned long long)sent[2],(guint)!reserved);fflush(stderr);
  return result;
}
#endif
