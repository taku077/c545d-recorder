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
#include "../native/recorder/c545d_graph_bindings.h"
#include "c545d_native_terminal_track_eos_ci.h"
#include "c545d_native_retime_admission_ci.h"
#include "c545d_native_tail_observer_ci.h"

/* CI-only provenance feasibility on real dual-video recording graph.
 * Tag raw buffers at videorate ingress, observe at its output. The serial
 * identifies ingress, NOT upstream admission or physical camera identity.
 * No media dropping, timestamp alteration, retained buffer or pixel comparison.
 * Bounded short fixtures only. Serialized sink/src callbacks share state. */
#define VR_META_NAME "C545dCiIngressProvenance"
#define VR_META_LIMIT 330u
typedef struct {
  GstPad *in,*out;gulong in_token,out_token;
  GstElement *source;C545dAdmissionIdentity admission;
  guint track;guint64 generation;
  guint seen,tagged,output,invalid,overflow,eos,post_eos,post_repeat;
  guint count[VR_META_LIMIT];
  guint admission_in,admission_out,admission_invalid;
  guint shadow_candidates,shadow_preserved,shadow_invalid;
  gboolean prior_valid;guint prior_serial;guint64 prior_end;
  guint64 pts[VR_META_LIMIT],dur[VR_META_LIMIT];
} VrProvenance;
static gboolean vr_admission_match(GstBuffer *b,VrProvenance *v,guint64 serial,guint64 pts,guint64 dur){
  GstCustomMeta *meta=b?gst_buffer_get_custom_meta(b,C545D_ADMISSION_META):NULL;
  GstStructure *st=meta?gst_custom_meta_get_structure(meta):NULL;
  guint track=0;guint64 gen=0,seq=0,p=0,d=0;
  return st&&gst_structure_get_uint64(st,"generation",&gen)&&gen==v->generation&&
    gst_structure_get_uint(st,"track",&track)&&track==v->track&&
    gst_structure_get_uint64(st,"serial",&seq)&&seq==serial&&
    gst_structure_get_uint64(st,"input-pts",&p)&&p==pts&&
    gst_structure_get_uint64(st,"input-duration",&d)&&d==dur;
}
static GstPadProbeReturn vr_meta_in(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;VrProvenance *v=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM){
    GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
    if(e&&GST_EVENT_TYPE(e)==GST_EVENT_EOS)v->eos++;
    return GST_PAD_PROBE_OK;
  }
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){v->invalid++;return GST_PAD_PROBE_OK;}
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);guint serial=v->seen++;
  if(serial>=VR_META_LIMIT){v->overflow++;return GST_PAD_PROBE_OK;}
  if(!b||v->eos||!GST_BUFFER_PTS_IS_VALID(b)||!GST_BUFFER_DURATION_IS_VALID(b)||
     !GST_BUFFER_DURATION(b)||GST_BUFFER_DURATION(b)>=GST_CLOCK_TIME_NONE-GST_BUFFER_PTS(b)||
     gst_buffer_get_custom_meta(b,VR_META_NAME)||!gst_buffer_is_writable(b)){
    /* Do not silently copy shared input or change ownership in this test.
     * If ingress is shared, report evidence unavailable and keep the frame. */
    v->invalid++;return GST_PAD_PROBE_OK;
  }
  GstCustomMeta *m=gst_buffer_add_custom_meta(b,VR_META_NAME);
  if(!m){v->invalid++;return GST_PAD_PROBE_OK;}
  GstStructure *st=gst_custom_meta_get_structure(m);
  if(!st){v->invalid++;return GST_PAD_PROBE_OK;}
  v->pts[serial]=GST_BUFFER_PTS(b);v->dur[serial]=GST_BUFFER_DURATION(b);
  gst_structure_set(st,"generation",G_TYPE_UINT64,v->generation,"track",G_TYPE_UINT,v->track,
      "serial",G_TYPE_UINT,serial,"input-pts",G_TYPE_UINT64,v->pts[serial],
      "input-duration",G_TYPE_UINT64,v->dur[serial],NULL);
  if(vr_admission_match(b,v,serial,v->pts[serial],v->dur[serial]))v->admission_in++;
  else v->admission_invalid++;
  v->tagged++;return GST_PAD_PROBE_OK;
}
static GstPadProbeReturn vr_meta_out(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;VrProvenance *v=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){v->invalid++;return GST_PAD_PROBE_OK;}
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  v->output++;if(v->eos)v->post_eos++;
  GstCustomMeta *m=b?gst_buffer_get_custom_meta(b,VR_META_NAME):NULL;
  GstStructure *st=m?gst_custom_meta_get_structure(m):NULL;
  guint track=0,serial=0;guint64 gen=0,pts=0,dur=0;
  if(!st||!gst_structure_get_uint64(st,"generation",&gen)||gen!=v->generation||
     !gst_structure_get_uint(st,"track",&track)||track!=v->track||
     !gst_structure_get_uint(st,"serial",&serial)||serial>=v->seen||serial>=VR_META_LIMIT||
     !gst_structure_get_uint64(st,"input-pts",&pts)||pts!=v->pts[serial]||
     !gst_structure_get_uint64(st,"input-duration",&dur)||!dur||dur!=v->dur[serial]){
    v->invalid++;return GST_PAD_PROBE_OK;
  }
  gboolean identity=vr_admission_match(b,v,serial,pts,dur);
  if(identity)v->admission_out++;else v->admission_invalid++;
  guint64 out_pts=GST_BUFFER_PTS(b),out_dur=GST_BUFFER_DURATION(b);
  gboolean timing=GST_CLOCK_TIME_IS_VALID(out_pts)&&GST_CLOCK_TIME_IS_VALID(out_dur)&&
    out_dur&&out_dur<GST_CLOCK_TIME_NONE-out_pts;
  /* Shadow classification only. Never return DROP. Compare the actual
   * observed prior output with the last admitted identity and duration.
   * Downstream acceptance and common A/V cutoff are separate obligations. */
  if(v->eos){
    if(v->count[serial])v->post_repeat++;
    if(!identity||!timing||v->admission_invalid||v->invalid||v->overflow||v->eos!=1)v->shadow_invalid++;
    else if(v->prior_valid&&v->count[serial]&&serial+1==v->seen&&
      serial==v->prior_serial&&out_pts==v->prior_end&&v->prior_end>=pts+dur)
      v->shadow_candidates++;
    else v->shadow_preserved++;
  }
  v->prior_valid=identity&&timing;
  if(v->prior_valid){v->prior_serial=serial;v->prior_end=out_pts+out_dur;}
  v->count[serial]++;return GST_PAD_PROBE_OK;
}
static gboolean vr_meta_attach(VrProvenance *v,GstElement *graph,const gchar *source,guint track,guint64 generation){
  if(!gst_meta_get_info(VR_META_NAME)&&!gst_meta_register_custom_simple(VR_META_NAME))return FALSE;
  if(!gst_meta_get_info(C545D_ADMISSION_META)&&!gst_meta_register_custom_simple(C545D_ADMISSION_META))return FALSE;
  GstElement *src=gst_bin_get_by_name(GST_BIN(graph),source);
  GstPad *pad=src?gst_element_get_static_pad(src,"src"):NULL;
  v->in=pad?gst_pad_get_peer(pad):NULL;
  if(pad)gst_object_unref(pad);
  v->source=src;
  GstElement *vr=v->in?gst_pad_get_parent_element(v->in):NULL;
  GstElementFactory *factory=vr?gst_element_get_factory(vr):NULL;
  if(factory&&!g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)),"videorate"))
    v->out=gst_element_get_static_pad(vr,"src");
  if(vr)gst_object_unref(vr);
  if(!v->in||!v->out)return FALSE;
  v->track=track;v->generation=generation;
  if(!v->source||g_object_get_data(G_OBJECT(v->source),C545D_ADMISSION_QDATA))return FALSE;
  v->admission.track=track;v->admission.generation=generation;
  g_object_set_data(G_OBJECT(v->source),C545D_ADMISSION_QDATA,&v->admission);
  v->in_token=gst_pad_add_probe(v->in,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST|GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,vr_meta_in,v,NULL);
  v->out_token=gst_pad_add_probe(v->out,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,vr_meta_out,v,NULL);
  return v->in_token&&v->out_token;
}
static void vr_meta_finish(VrProvenance *v,gboolean quiesced,guint64 ingress,guint64 egress,guint64 sent){
  if(v->in_token)gst_pad_remove_probe(v->in,v->in_token);
  if(v->out_token)gst_pad_remove_probe(v->out,v->out_token);
  if(quiesced&&v->in_token&&v->out_token){
    guint missing=0,repeat=0,unique=0;
    for(guint i=0;i<MIN(v->seen,VR_META_LIMIT);i++){
      if(!v->count[i])missing++;else{unique++;repeat+=v->count[i]-1;}
    }
    gboolean valid=v->seen&&v->seen==ingress&&v->output==egress&&
      v->tagged==v->seen&&!v->invalid&&!v->overflow&&v->eos==1&&
      unique+repeat==v->output&&unique+missing==v->seen;
    fprintf(stderr,"C545D_VR_PROVENANCE,generation=%llu,track=%u,ingress=%u,tagged=%u,output=%u,unique=%u,missing=%u,repeats=%u,invalid=%u,overflow=%u,eos=%u,post_eos=%u,post_repeat=%u,matched=%u,publication=0\n",
      (unsigned long long)v->generation,v->track,v->seen,v->tagged,v->output,unique,missing,repeat,v->invalid,v->overflow,v->eos,v->post_eos,v->post_repeat,valid?1u:0u);
    gboolean admission_ok=valid&&v->admission.accepted==sent&&sent==v->seen&&
      v->admission.tagged==sent&&!v->admission.invalid&&!v->admission_invalid&&
      v->admission_in==v->seen&&v->admission_out==v->output&&
      v->shadow_candidates+v->shadow_preserved+v->shadow_invalid==v->post_eos;
    fprintf(stderr,"C545D_VR_ADMISSION_SHADOW,generation=%llu,track=%u,sent=%llu,accepted=%llu,tagged=%llu,ingress_matched=%u,output_matched=%u,invalid=%u,producer_invalid=%llu,would_drop=%u,preserve=%u,shadow_invalid=%u,matched=%u,actual_drop=0,publication=0\n",
      (unsigned long long)v->generation,v->track,(unsigned long long)sent,(unsigned long long)v->admission.accepted,
      (unsigned long long)v->admission.tagged,v->admission_in,v->admission_out,v->admission_invalid,
      (unsigned long long)v->admission.invalid,v->shadow_candidates,v->shadow_preserved,v->shadow_invalid,admission_ok?1u:0u);
  }
  if(v->source){
    if(g_object_get_data(G_OBJECT(v->source),C545D_ADMISSION_QDATA)==&v->admission)
      g_object_set_data(G_OBJECT(v->source),C545D_ADMISSION_QDATA,NULL);
    gst_object_unref(v->source);
  }
  if(v->in)gst_object_unref(v->in);
  if(v->out)gst_object_unref(v->out);
}

#include "../native/recorder/c545d_bus_gate.h"
#include "../native/recorder/c545d_disposition_gate.h"
#include "../native/recorder/c545d_session.h"
#include "../native/recorder/c545d_track_progress.h"
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include <glib/gstdio.h>
#include "c545d_native_au_proof_ci.h"
#include "c545d_audio_identity_ci.h"
#include "../native/recorder/c545d_audio_input_gst.h"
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
  /* Candidate graph CI only: verify the loaded factory and actual DLL path
   * within this worker. Stock graph leaves this variable unset. */
  const gchar *vr_path=g_getenv("C545D_CI_EXPECT_VIDEORATE");
  if(vr_path&&*vr_path){
    GError *err=NULL;
    GstPlugin *loaded=gst_plugin_load_file(vr_path,&err);
    GstElementFactory *factory=loaded?gst_element_factory_find("videorate"):NULL;
    GstPlugin *selected=factory?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory)):NULL;
    const gchar *filename=selected?gst_plugin_get_filename(selected):NULL;
    gchar *actual=filename?g_canonicalize_filename(filename,NULL):NULL;
    gchar *expected=g_canonicalize_filename(vr_path,NULL);
    gboolean valid=loaded&&selected&&gst_plugin_is_loaded(selected)&&actual&&
      !g_ascii_strcasecmp(actual,expected);
    HMODULE vm=GetModuleHandleW(L"gstvideorate.dll");
    wchar_t module_path[32768],wanted[32768];
    gunichar2 *wide=g_utf8_to_utf16(expected,-1,NULL,NULL,NULL);
    DWORD wn=wide?GetFullPathNameW((LPCWSTR)wide,G_N_ELEMENTS(wanted),wanted,NULL):0;
    DWORD mn=vm?GetModuleFileNameW(vm,module_path,G_N_ELEMENTS(module_path)):0;
    valid=valid&&wn&&wn<G_N_ELEMENTS(wanted)&&mn&&mn<G_N_ELEMENTS(module_path)&&
      CompareStringOrdinal(module_path,-1,wanted,-1,TRUE)==CSTR_EQUAL;
    g_free(wide);g_free(actual);g_free(expected);
    if(selected)gst_object_unref(selected);
    if(factory)gst_object_unref(factory);
    if(loaded)gst_object_unref(loaded);
    if(err)g_error_free(err);
    fprintf(stderr,"C545D_NATIVE_UPSTREAM_VIDEORATE,epoch=%u,loaded_path=%u,publication=0\n",epoch,valid?1u:0u);
    fflush(stderr);
    if(!valid)return FALSE;
  }
  fprintf(stderr,"C545D_NATIVE_FROZEN_MODULES,epoch=%u,loaded_paths=2\n",epoch);fflush(stderr);
  return TRUE;
}


/* Finite synthetic receiver observation, before admission. A pad probe
 * proves delivery to the appsink sink pad, not successful enqueue. The
 * separate owner-pull trace proves actual application receipt. No payload
 * or buffer reference is retained, no clock or admission state is changed. */
typedef struct {
  gint id; guint flags; gboolean ref_valid;
  guint64 pts,duration,ref,tick_ms;
} AudioIngressRow;
typedef struct {
  GMutex lock; guint n[2],overflow[2],lists;
  AudioIngressRow rows[2][C545D_AUDIO_ID_LIMIT];
} AudioIngressTrace;
static void audio_ingress_free(gpointer data){
  AudioIngressTrace *t=data;g_mutex_clear(&t->lock);g_free(t);
}
static void audio_ingress_row(AudioIngressTrace *t,guint stage,GstBuffer *b){
  if(!t||!b)return;
  AudioIngressRow row={0};GstMapInfo map;
  row.id=-1;row.tick_ms=GetTickCount64();
  row.pts=GST_BUFFER_PTS(b);row.duration=GST_BUFFER_DURATION(b);
  row.flags=(guint)(GST_BUFFER_FLAGS(b)&(GST_BUFFER_FLAG_GAP|GST_BUFFER_FLAG_DISCONT|GST_BUFFER_FLAG_CORRUPTED));
  if(gst_buffer_map(b,&map,GST_MAP_READ)){
    row.id=c545d_audio_id_read(map.data,map.size);gst_buffer_unmap(b,&map);
  }
  row.ref_valid=start_ref(b,&row.ref)==RT_OK&&GST_CLOCK_TIME_IS_VALID(row.ref);
  g_mutex_lock(&t->lock);
  if(t->n[stage]<C545D_AUDIO_ID_LIMIT)t->rows[stage][t->n[stage]++]=row;
  else if(t->overflow[stage]<G_MAXUINT)t->overflow[stage]++;
  g_mutex_unlock(&t->lock);
}
static GstPadProbeReturn audio_ingress_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;AudioIngressTrace *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    audio_ingress_row(t,0,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    g_mutex_lock(&t->lock);if(t->lists<G_MAXUINT)t->lists++;g_mutex_unlock(&t->lock);
  }
  return GST_PAD_PROBE_OK;
}
static AudioIngressTrace *audio_ingress_attach(GstElement *in,GstPad **pad,gulong *token){
  GstElement *a=gst_bin_get_by_name(GST_BIN(in),"a");
  if(a){*pad=gst_element_get_static_pad(a,"sink");gst_object_unref(a);}
  if(!*pad)return NULL;
  AudioIngressTrace *t=g_new0(AudioIngressTrace,1);g_mutex_init(&t->lock);
  /* Pad-owned lifetime also covers a failed input-quiescence path. */
  g_object_set_data_full(G_OBJECT(*pad),"c545d-ci-audio-ingress-trace",t,audio_ingress_free);
  *token=gst_pad_add_probe(*pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,audio_ingress_probe,t,NULL);
  return *token?t:NULL;
}
static void audio_ingress_finish(AudioIngressTrace *t,GstPad *pad,gulong token,guint64 generation,gboolean stopped){
  if(pad&&token)gst_pad_remove_probe(pad,token);
  if(t){
    g_mutex_lock(&t->lock);
    fprintf(stderr,"C545D_AUDIO_INGRESS_SUMMARY,generation=%llu,quiesced=%u,pad_rows=%u,pull_rows=%u,overflow=%u/%u,lists=%u,publication=0\n",
      (unsigned long long)generation,(guint)stopped,t->n[0],t->n[1],t->overflow[0],t->overflow[1],t->lists);
    if(stopped&&!t->overflow[0]&&!t->overflow[1]&&!t->lists)
      for(guint k=0;k<2;k++)for(guint j=0;j<t->n[k];j++){
        AudioIngressRow *r=&t->rows[k][j];
        fprintf(stderr,"C545D_AUDIO_INGRESS_ROW,generation=%llu,stage=%u,row=%u,id=%d,flags=%u,pts_ns=%llu,duration_ns=%llu,ref_valid=%u,ref_ns=%llu,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,k,j,r->id,r->flags,(unsigned long long)r->pts,
          (unsigned long long)r->duration,(guint)r->ref_valid,(unsigned long long)r->ref,(unsigned long long)r->tick_ms);
      }
    g_mutex_unlock(&t->lock);fflush(stderr);
  }
  if(pad)gst_object_unref(pad);
}

/* Optional synthetic-only observation; no mutation of admitted buffers or clock. */
static void audio_identity_admitted(GstBuffer *b,guint64 generation,guint64 row,
    guint phase,guint64 pts,guint64 duration){
  if(g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1"))return;
  if(row>=C545D_AUDIO_ID_LIMIT){
    if(row==C545D_AUDIO_ID_LIMIT){
      fprintf(stderr,"C545D_AUDIO_ID_ADMITTED_OVERFLOW,generation=%llu\n",(unsigned long long)generation);
      fflush(stderr);
    }
    return;
  }
  gint id=-1;GstMapInfo map;
  if(b&&gst_buffer_map(b,&map,GST_MAP_READ)){
    id=c545d_audio_id_read(map.data,map.size);gst_buffer_unmap(b,&map);
  }
  fprintf(stderr,"C545D_AUDIO_ID_ADMITTED,generation=%llu,row=%llu,phase=%u,id=%d,pts_ns=%llu,duration_ns=%llu\n",
    (unsigned long long)generation,(unsigned long long)row,phase,id,
    (unsigned long long)pts,(unsigned long long)duration);
  fflush(stderr);
}
/* Same finite opt-in diagnostic as audio; compare actual admitted video IDs.
 * The borrowed buffer is still owned by its caller. No reference retained. */
static void video_identity_admitted(GstBuffer *b,GstCaps *caps,guint k,
    guint64 generation,guint64 row,guint phase,guint64 pts){
  if(g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1"))return;
  if(row>=330){
    if(row==330){
      fprintf(stderr,"C545D_VIDEO_ID_ADMITTED_OVERFLOW,track=%u,generation=%llu\n",
        k,(unsigned long long)generation);fflush(stderr);
    }
    return;
  }
  guint v=0;gint id=-1;
  GstSample *sample=b&&caps?gst_sample_new(b,caps,NULL,NULL):NULL;
  if(sample){
    if(barcode(sample,k,&v))id=(gint)(v-k*512);
    gst_sample_unref(sample);
  }
  fprintf(stderr,"C545D_VIDEO_ID_ADMITTED,generation=%llu,track=%u,row=%llu,phase=%u,id=%d,pts_ns=%llu\n",
    (unsigned long long)generation,k,(unsigned long long)row,phase,id,(unsigned long long)pts);
  fflush(stderr);
}
#define HOUR_RUN_SECONDS 8u
#include "c545d_native_sr_latch_shared_ci.h"
/* Rejection-only numeric RTP evidence, no payload/refs retained.
 * Bound to the actual wide audio branch and negotiated RTP clock-rate.
 * Exact decoded PTS + NTP matching is an observation, not proof that
 * separate senders share a clock or that all intervening media survived. */
#define REJECT_RTP_CAP 256u
typedef struct {guint64 pts,ref,arrival;guint32 ssrc,tick;guint rate;gboolean valid;guint seq,bytes;gint fixture_id;} RejectRtpRow;
typedef struct {GMutex lock;RejectRtpRow row[REJECT_RTP_CAP];guint n,overflow,lists;SrState *sr;gboolean identity_trace;} RejectRtpTrace;
/* Diagnostic only: G.711 A-law expansion using the existing synthetic
 * 40 ms marker reader. No media retained, no new admission authority. */
static gint reject_pcma_fixture_id(GstRTPBuffer *r){
  if(gst_rtp_buffer_get_payload_len(r)!=320)return -1;
  const guint8 *p=gst_rtp_buffer_get_payload(r);
  if(!p)return -1;
  guint8 pcm[C545D_AUDIO_ID_BYTES];
  for(guint i=0;i<320;i++){
    guint a=p[i]^0x55u,seg=(a>>4)&7u;
    gint v=(gint)((a&15u)<<4);
    v+=seg?264:8;
    if(seg>1)v<<=seg-1;
    guint16 u=(guint16)((a&128u)?v:-v);
    pcm[2*i]=(guint8)u;pcm[2*i+1]=(guint8)(u>>8);
  }
  return c545d_audio_id_read(pcm,sizeof pcm);
}
static void reject_rtp_free(gpointer data){
  RejectRtpTrace *t=data;g_mutex_clear(&t->lock);g_free(t);
}
static GstPadProbeReturn reject_rtp_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  RejectRtpTrace *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);RejectRtpRow row={0};GstRTPBuffer r=GST_RTP_BUFFER_INIT;
    GstCaps *caps=gst_pad_get_current_caps(pad);gint rate=0;
    row.arrival=gst_util_get_timestamp();row.fixture_id=-1;
    if(b&&caps&&gst_caps_is_fixed(caps)&&gst_caps_get_size(caps)==1){
      const GstStructure *s=gst_caps_get_structure(caps,0);
      if(gst_structure_has_name(s,"application/x-rtp")&&!g_strcmp0(gst_structure_get_string(s,"media"),"audio")&&
         gst_structure_get_int(s,"clock-rate",&rate)&&rate>0&&gst_rtp_buffer_map(b,GST_MAP_READ,&r)){
        row.rate=(guint)rate;row.ssrc=gst_rtp_buffer_get_ssrc(&r);row.tick=gst_rtp_buffer_get_timestamp(&r);
        row.pts=GST_BUFFER_PTS(b);
        row.seq=gst_rtp_buffer_get_seq(&r);row.bytes=gst_rtp_buffer_get_payload_len(&r);
        if(t->identity_trace){
          if(row.rate==8000&&!g_strcmp0(gst_structure_get_string(s,"encoding-name"),"PCMA"))
            row.fixture_id=reject_pcma_fixture_id(&r);
        }
        gst_rtp_buffer_unmap(&r);
        row.valid=GST_CLOCK_TIME_IS_VALID(row.pts)&&start_ref(b,&row.ref)==RT_OK&&GST_CLOCK_TIME_IS_VALID(row.ref)&&
          !GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)&&
          !GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT);
      }
    }
    if(caps)gst_caps_unref(caps);
    g_mutex_lock(&t->lock);
    if(t->n<REJECT_RTP_CAP)t->row[t->n++]=row;else if(t->overflow<G_MAXUINT)t->overflow++;
    g_mutex_unlock(&t->lock);
  }else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    g_mutex_lock(&t->lock);if(t->lists<G_MAXUINT)t->lists++;g_mutex_unlock(&t->lock);
  }
  return GST_PAD_PROBE_OK;
}
static RejectRtpTrace *reject_rtp_attach(GstElement *in,SrState *sr,GstPad **pad,gulong *token){
  GstElement *queue=gst_bin_get_by_name(GST_BIN(in),"ingress2");
  if(queue){*pad=gst_element_get_static_pad(queue,"sink");gst_object_unref(queue);}
  if(!*pad)return NULL;
  RejectRtpTrace *t=g_new0(RejectRtpTrace,1);g_mutex_init(&t->lock);t->sr=sr;
  t->identity_trace=!g_strcmp0(g_getenv("C545D_CI_FAST_REJECT"),"1")&&
    !g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1");
  g_object_set_data_full(G_OBJECT(*pad),"c545d-reject-rtp-trace",t,reject_rtp_free);
  *token=gst_pad_add_probe(*pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,reject_rtp_probe,t,NULL);
  return *token?t:NULL;
}
/* Pre-jitter diagnostic for the owned PCMA fixture only. Each signal
 * closure and probe owns a reference; closing forbids new attachments and
 * rows even if input NULL fails. Never keep a borrowed worker pointer. */
typedef struct {
  gint refs;GMutex lock;gboolean closed;
  GstElement *manager;GstPad *pad;gulong manager_handler,pad_handler,token;
  guint n,overflow,lists,failed;RejectRtpRow row[REJECT_RTP_CAP];
} RejectPreTap;
static RejectPreTap *reject_pre_ref(RejectPreTap *p){
  g_atomic_int_inc(&p->refs);return p;
}
static void reject_pre_unref(gpointer data){
  RejectPreTap *p=data;
  if(g_atomic_int_dec_and_test(&p->refs)){g_mutex_clear(&p->lock);g_free(p);}
}
static void reject_pre_closure(gpointer data,GClosure *closure){
  (void)closure;reject_pre_unref(data);
}
static GstPadProbeReturn reject_pre_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;RejectPreTap *p=data;
  gboolean buffer=(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)!=0;
  gboolean list=(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST)!=0;
  RejectRtpRow row={0};row.fixture_id=-1;
  if(buffer){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
    if(b&&gst_rtp_buffer_map(b,GST_MAP_READ,&r)){
      row.seq=gst_rtp_buffer_get_seq(&r);row.bytes=gst_rtp_buffer_get_payload_len(&r);
      row.ssrc=gst_rtp_buffer_get_ssrc(&r);row.tick=gst_rtp_buffer_get_timestamp(&r);
      if(gst_rtp_buffer_get_payload_type(&r)==8)row.fixture_id=reject_pcma_fixture_id(&r);
      gst_rtp_buffer_unmap(&r);
    }
  }
  g_mutex_lock(&p->lock);
  if(!p->closed){
    if(buffer){if(p->n<REJECT_RTP_CAP)p->row[p->n++]=row;else if(p->overflow<G_MAXUINT)p->overflow++;}
    else if(list&&p->lists<G_MAXUINT)p->lists++;
  }
  g_mutex_unlock(&p->lock);return GST_PAD_PROBE_OK;
}
static void reject_pre_pad(GstElement *m,GstPad *pad,gpointer data){
  (void)m;RejectPreTap *p=data;
  if(g_strcmp0(GST_PAD_NAME(pad),"recv_rtp_sink_1"))return;
  g_mutex_lock(&p->lock);
  if(!p->closed){
    if(p->pad){if(p->pad!=pad)p->failed++;}
    else{
      p->pad=gst_object_ref(pad);
      p->token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
        reject_pre_probe,reject_pre_ref(p),reject_pre_unref);
      if(!p->token)p->failed++;
    }
  }
  g_mutex_unlock(&p->lock);
}
static gboolean reject_pre_existing(GstElement *m,GstPad *pad,gpointer data){
  reject_pre_pad(m,pad,data);return TRUE;
}
static void reject_pre_manager(GstElement *src,GstElement *m,gpointer data){
  (void)src;RejectPreTap *p=data;gboolean enumerate=FALSE;
  g_mutex_lock(&p->lock);
  if(!p->closed){
    if(p->manager)p->failed++;
    else{
      p->manager=gst_object_ref(m);
      p->pad_handler=g_signal_connect_data(m,"pad-added",G_CALLBACK(reject_pre_pad),
        reject_pre_ref(p),reject_pre_closure,0);
      if(!p->pad_handler)p->failed++;else enumerate=TRUE;
    }
  }
  g_mutex_unlock(&p->lock);
  if(enumerate)gst_element_foreach_sink_pad(m,reject_pre_existing,p);
}
static RejectPreTap *reject_pre_start(GstElement *w){
  RejectPreTap *p=g_new0(RejectPreTap,1);p->refs=1;g_mutex_init(&p->lock);
  p->manager_handler=g_signal_connect_data(w,"new-manager",G_CALLBACK(reject_pre_manager),
    reject_pre_ref(p),reject_pre_closure,0);
  if(!p->manager_handler)p->failed++;
  return p;
}
static void reject_pre_finish(RejectPreTap *p,GstElement *w,gboolean stopped){
  if(!p)return;
  /* Move the object refs and registration IDs out under the lock;
   * disconnect/remove outside it to avoid waiting on our own callback. */
  g_mutex_lock(&p->lock);p->closed=TRUE;
  GstElement *m=p->manager;GstPad *pad=p->pad;
  gulong mh=p->manager_handler,ph=p->pad_handler,token=p->token;
  p->manager=NULL;p->pad=NULL;p->manager_handler=p->pad_handler=p->token=0;
  guint unknown=0;
  for(guint j=0;j<p->n;j++)if(p->row[j].fixture_id<0)unknown++;
  g_mutex_unlock(&p->lock);
  if(w&&mh)g_signal_handler_disconnect(w,mh);
  if(m&&ph)g_signal_handler_disconnect(m,ph);
  if(pad&&token)gst_pad_remove_probe(pad,token);
  /* Closed freezes the numeric census. Owner reference still held. */
  fprintf(stderr,"C545D_REJECT_PRE_RTP_SUMMARY,session=1,attached=%u,quiesced=%u,rows=%u,unknown=%u,overflow=%u,lists=%u,failed=%u,publication=0\n",
    (guint)(token!=0),(guint)stopped,p->n,unknown,p->overflow,p->lists,p->failed);
  if(stopped&&token&&!p->failed&&!p->overflow&&!p->lists)
    for(guint j=0;j<p->n;j++){
      RejectRtpRow *r=&p->row[j];
      fprintf(stderr,"C545D_REJECT_PRE_RTP_ROW,row=%u,id=%d,seq=%u,rtp=%u,ssrc=%u,bytes=%u,publication=0\n",
        j,r->fixture_id,r->seq,r->tick,r->ssrc,r->bytes);
    }
  if(pad)gst_object_unref(pad);
  if(m)gst_object_unref(m);
  fflush(stderr);reject_pre_unref(p);
}
typedef struct {gboolean valid;guint session;guint32 ssrc;guint rate;} RejectSource;
static gboolean staged_source_same(RejectSource key,RejectSource expected){
  return key.valid&&expected.valid&&key.ssrc==expected.ssrc&&
    key.session==expected.session&&key.rate==expected.rate;
}
/* Caller holds s->lock. A projection that matches exactly is still
 * ambiguous if a second SR assigns a different NTP time to this same
 * source tick. Include later evidence already present at recheck.
 * For independent shared-clock fixture only, also compare distinct ticks
 * on the existing nominal projection and START_TOL. This is not a
 * general sender drift model or proof of physical time synchronization.
 * Keep the deliberate forward-SR correction arm unchanged. */
static gboolean retained_sr_unambiguous(const SrState *s,const SrRow *anchor,
    guint rate,gboolean cross_tick){
  guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
  for(guint64 i=begin;i<s->total;i++){
    const SrRow *other=&s->rows[i%SR_CAP];
    if(other->session!=anchor->session||other->ssrc!=anchor->ssrc||
       rt_distance(other->arrival,anchor->arrival)>10*GST_SECOND)continue;
    if(other->tick==anchor->tick){
      if(other->ntp!=anchor->ntp)return FALSE;
    }else if(cross_tick){
      guint64 a=0,b=0;
      if(!sr_project_rate(anchor,other->tick,rate,&a)||
         !sr_project_rate(other,other->tick,rate,&b)||
         rt_distance(a,b)>START_TOL)return FALSE;
    }
  }
  return TRUE;
}
static RejectSource reject_rtp_lookup(RejectRtpTrace *t,guint64 pts,guint64 ref,guint *verified){
  RejectSource source={0};
  guint rows=0,matches=0,exact=0,session_conflict=0,rate=0,overflow=0,lists=0,sr_invalid=0,sr_failed=0;
  guint64 nearest=GST_CLOCK_TIME_NONE;
  gboolean valid=GST_CLOCK_TIME_IS_VALID(ref)&&GST_CLOCK_TIME_IS_VALID(pts);
  gboolean cross_tick=!g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1");
  if(t){
    g_mutex_lock(&t->lock);
    overflow=t->overflow;lists=t->lists;
    g_mutex_lock(&t->sr->lock);
    SrState *s=t->sr;sr_invalid=s->invalid;sr_failed=s->failed;
    guint64 begin=s->total>SR_CAP?s->total-SR_CAP:0;
    for(guint j=0;valid&&j<t->n;j++){
      RejectRtpRow *r=&t->row[j];
      if(!r->valid||r->pts!=pts||r->ref!=ref)continue;
      rows++;rate=r->rate;guint session=0;gboolean have=FALSE,ambiguous=FALSE;
      guint local=0,local_exact=0;guint64 local_nearest=GST_CLOCK_TIME_NONE;
      for(guint64 i=begin;i<s->total;i++){
        SrRow *v=&s->rows[i%SR_CAP];guint64 projected;
        if(v->ssrc!=r->ssrc||v->arrival>r->arrival||r->arrival-v->arrival>10*GST_SECOND)continue;
        if(!have){session=v->session;have=TRUE;}else if(session!=v->session)ambiguous=TRUE;
        if(!sr_project_rate(v,r->tick,r->rate,&projected))continue;
        guint64 delta=rt_distance(ref,projected);local++;
        if(!delta){
          local_exact++;
          if(!retained_sr_unambiguous(s,v,r->rate,cross_tick))ambiguous=TRUE;
        }
        local_nearest=MIN(local_nearest,delta);
      }
      if(ambiguous)session_conflict++;
      else{matches+=local;exact+=local_exact;nearest=MIN(nearest,local_nearest);
        if(local_exact==1)source=(RejectSource){TRUE,session,r->ssrc,r->rate};}
    }
    g_mutex_unlock(&t->sr->lock);g_mutex_unlock(&t->lock);
  }
  source.valid=source.valid&&rows==1&&exact==1&&!session_conflict&&!overflow&&!lists&&!sr_invalid&&!sr_failed;
  /* Count exact matches in the deadline-bound window. Never delay
   * startup for per-row stderr flushes. Preserve individual errors. */
  if(verified&&source.valid){(*verified)++;return source;}
  fprintf(stderr,"C545D_REJECT_AUDIO_SR,attached=%u,held_ref=%u,packet_rows=%u,rate=%u,sr_matches=%u,exact=%u,min_delta_ns=%llu,ambiguous=%u,overflow=%u,lists=%u,sr_invalid=%u,sr_failed=%u,domain_proof=0,publication=0\n",
    t?1u:0u,valid?1u:0u,rows,rate,matches,exact,(unsigned long long)nearest,session_conflict,overflow,lists,sr_invalid,sr_failed);
  fflush(stderr);
  return source;
}

static RejectSource reject_rtp_key(RejectRtpTrace *t,guint64 pts,guint64 ref){
  return reject_rtp_lookup(t,pts,ref,NULL);
}
static RejectSource reject_rtp_sample(RejectRtpTrace *t,GstSample *sample,guint *verified){
  GstBuffer *b=sample?gst_sample_get_buffer(sample):NULL;
  guint64 ref=GST_CLOCK_TIME_NONE;
  if(!b||start_ref(b,&ref)!=RT_OK)ref=GST_CLOCK_TIME_NONE;
  return reject_rtp_lookup(t,b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE,ref,verified);
}
static RejectSource reject_rtp_held(RejectRtpTrace *t,GstSample *sample){
  return reject_rtp_sample(t,sample,NULL);
}

/* Compare only packet rows whose recorded SR identity is still in the
 * existing ring. Do not infer missing packet identities or clock truth. */
static RejectSource reject_video_key(Attr *a,guint64 pts,guint64 ref){
  RejectSource out={0};guint candidates=0;gboolean mixed=FALSE;
  gboolean cross_tick=!g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1");
  if(!GST_CLOCK_TIME_IS_VALID(ref)||!GST_CLOCK_TIME_IS_VALID(pts))return out;
  g_mutex_lock(&a->lock);g_mutex_lock(&a->sr->lock);
  guint64 begin=a->total>ATTR_CAP?a->total-ATTR_CAP:0;
  SrState *s=a->sr;guint64 sb=s->total>SR_CAP?s->total-SR_CAP:0;
  for(guint64 i=begin;i<a->total;i++){
    AttrRow *r=&a->rows[i%ATTR_CAP];
    if(!r->valid||r->pts!=pts||r->ref!=ref||!r->version||r->version<=sb||r->version>s->total)continue;
    SrRow *sr=&s->rows[(r->version-1)%SR_CAP];guint64 projected;
    if(sr->ssrc!=r->ssrc||sr->session!=r->session||!sr_project(sr,r->tick,&projected)||projected!=ref)continue;
    if(!retained_sr_unambiguous(s,sr,90000,cross_tick))mixed=TRUE;
    if(candidates&&(out.ssrc!=r->ssrc||out.session!=r->session))mixed=TRUE;
    else if(!candidates)out=(RejectSource){TRUE,r->session,r->ssrc,90000};
    candidates++;
  }
  out.valid=out.valid&&!mixed&&!s->invalid&&!s->failed;
  g_mutex_unlock(&a->sr->lock);g_mutex_unlock(&a->lock);
  return out;
}
/* Numeric evidence contract only. Never modify a live trace or a buffer. */
static gboolean retained_source_contract(void){
  SrState sr={0};Attr video={0};RejectRtpTrace audio={0};
  g_mutex_init(&sr.lock);g_mutex_init(&video.lock);g_mutex_init(&audio.lock);
  audio.sr=video.sr=&sr;
  guint64 ref=4*GST_SECOND;
  sr.rows[0]=(SrRow){17,320,G_GUINT64_CONSTANT(4)<<32,100,1};
  sr.total=1;
  audio.n=1;audio.row[0]=(RejectRtpRow){0,ref,200,17,320,8000,TRUE,1,320,0};
  video.total=1;video.rows[0].valid=TRUE;video.rows[0].version=1;
  video.rows[0].ssrc=17;video.rows[0].session=1;video.rows[0].tick=320;
  video.rows[0].ref=ref;
  RejectSource expected={TRUE,1,17,8000};
  guint verified=0;
  gboolean ok=staged_source_same(reject_rtp_lookup(&audio,0,ref,&verified),expected)&&
    reject_video_key(&video,0,ref).valid;
  /* A second, independently valid sender must not satisfy the old key. */
  sr.rows[0].ssrc=audio.row[0].ssrc=18;
  for(guint i=0;i<2;i++){
    RejectSource observed=reject_rtp_lookup(&audio,0,ref,&verified);
    if(!observed.valid||staged_source_same(observed,expected))ok=FALSE;
  }
  sr.rows[0].ssrc=audio.row[0].ssrc=17;
  sr.total=2;sr.rows[1]=sr.rows[0];sr.rows[1].arrival=250;
  sr.rows[1].ntp+=G_GUINT64_CONSTANT(1)<<31;
  /* One exact match cannot override another clock for the same RTP tick. */
  for(guint i=0;i<2;i++){
    RejectSource a=reject_rtp_lookup(&audio,0,ref,&verified),v=reject_video_key(&video,0,ref);
    if(a.valid||v.valid)ok=FALSE;
  }
  sr.rows[1].ssrc=19;
  if(!staged_source_same(reject_rtp_lookup(&audio,0,ref,&verified),expected)||
     !reject_video_key(&video,0,ref).valid||verified!=4)ok=FALSE;
  /* Later reports cannot be selected as the original packet anchor.
   * Check each track rate separately; a compatible later SR preserves
   * the old exact match, a conflicting one must invalidate it. */
  guint positive=0,negative=0;
  for(guint k=0;k<2;k++){
    guint rate=k?90000u:8000u;
    sr.rows[1]=sr.rows[0];sr.rows[1].arrival=250;
    sr.rows[1].tick+=rate;
    sr.rows[1].ntp+=G_GUINT64_CONSTANT(1)<<32;
    gboolean good=k?reject_video_key(&video,0,ref).valid:
      reject_rtp_lookup(&audio,0,ref,&verified).valid;
    if(good)positive++;else ok=FALSE;
    /* Both forward and backward half-second errors, same source. */
    for(guint n=0;n<2;n++){
      sr.rows[1].ntp=sr.rows[0].ntp+(G_GUINT64_CONSTANT(1)<<32);
      if(n)sr.rows[1].ntp-=G_GUINT64_CONSTANT(1)<<31;
      else sr.rows[1].ntp+=G_GUINT64_CONSTANT(1)<<31;
      good=k?reject_video_key(&video,0,ref).valid:
        reject_rtp_lookup(&audio,0,ref,&verified).valid;
      if(!good)negative++;else ok=FALSE;
    }
    /* Different session and out-of-horizon reports do not supply
     * evidence of a change in the selected source's bounded mapping. */
    sr.rows[1].session=2;
    good=k?reject_video_key(&video,0,ref).valid:
      reject_rtp_lookup(&audio,0,ref,&verified).valid;
    if(good)positive++;else ok=FALSE;
    sr.rows[1].session=1;
    sr.rows[1].arrival=sr.rows[0].arrival+10*GST_SECOND+1;
    good=k?reject_video_key(&video,0,ref).valid:
      reject_rtp_lookup(&audio,0,ref,&verified).valid;
    if(good)positive++;else ok=FALSE;
  }
  ok=ok&&positive==6&&negative==4;
  fprintf(stderr,"C545D_RETAINED_DISTINCT_SR_CONTRACT,pass=%u,positive=%u,negative=%u,actual_rtsp=0,publication=0\n",
    (guint)(positive==6&&negative==4),positive,negative);
  g_mutex_clear(&audio.lock);g_mutex_clear(&video.lock);g_mutex_clear(&sr.lock);
  fprintf(stderr,"C545D_RETAINED_SOURCE_CONTRACT,pass=%u,changed_sender=2,conflicting_sr=2,actual_rtsp=0,publication=0\n",(guint)ok);
  return ok;
}
static RejectSource reject_video_source(Attr *a,GstSample *sample){
  GstBuffer *b=sample?gst_sample_get_buffer(sample):NULL;
  guint64 ref=GST_CLOCK_TIME_NONE;
  if(!b||start_ref(b,&ref)!=RT_OK)ref=GST_CLOCK_TIME_NONE;
  return reject_video_key(a,b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE,ref);
}
/* Standard GStreamer session/source readback. No raw SDES/CNAME logs.
 * Snapshot may be missing or changed; matching CNAME is association only. */
static gchar *reject_source_cname(SrState *s,RejectSource id){
  GstElement *manager=NULL;GObject *session=NULL,*source=NULL;
  GstStructure *sdes=NULL;gchar *name=NULL;gboolean sender=FALSE,validated=FALSE;
  guint ssrc=0;
  if(!id.valid)return NULL;
  g_mutex_lock(&s->lock);
  if(s->manager)manager=gst_object_ref(s->manager);
  g_mutex_unlock(&s->lock);
  if(!manager)goto done;
  if(!g_signal_lookup("get-internal-session",G_OBJECT_TYPE(manager)))goto done;
  g_signal_emit_by_name(manager,"get-internal-session",id.session,&session);
  if(!session||!g_signal_lookup("get-source-by-ssrc",G_OBJECT_TYPE(session)))goto done;
  g_signal_emit_by_name(session,"get-source-by-ssrc",id.ssrc,&source);
  if(!source)goto done;
  g_object_get(source,"ssrc",&ssrc,"is-sender",&sender,"is-validated",&validated,"sdes",&sdes,NULL);
  if(ssrc==id.ssrc&&sender&&validated&&sdes){
    const gchar *v=gst_structure_get_string(sdes,"cname");
    if(v&&*v&&strlen(v)<=255)name=g_strdup(v);
  }
done:
  if(sdes)gst_structure_free(sdes);
  if(source)g_object_unref(source);
  if(session)g_object_unref(session);
  if(manager)gst_object_unref(manager);
  return name;
}
static void reject_triplet_cname(Attr attr[2],RejectRtpTrace *audio,GstSample *held[3],RejectSource ids[3]){
  ids[0]=reject_video_source(&attr[0],held[0]);ids[1]=reject_video_source(&attr[1],held[1]);ids[2]=reject_rtp_held(audio,held[2]);
  gchar *names[3]={0};guint sources=0,cnames=0,equal=0;
  for(guint k=0;k<3;k++){
    if(ids[k].valid)sources|=1u<<k;
    SrState *s=k<2?attr[k].sr:audio?audio->sr:NULL;
    if(s)names[k]=reject_source_cname(s,ids[k]);
    if(names[k])cnames|=1u<<k;
  }
  if(names[0]&&names[1]&&!strcmp(names[0],names[1]))equal|=1;
  if(names[0]&&names[2]&&!strcmp(names[0],names[2]))equal|=2;
  if(names[1]&&names[2]&&!strcmp(names[1],names[2]))equal|=4;
  fprintf(stderr,"C545D_REJECT_TRIPLET_ASSOCIATION,sources=%u,cnames=%u,equal_pairs=%u,clock_truth=0,continuity_proof=0,new_admissions=0,publication=0\n",sources,cnames,equal);
  for(guint k=0;k<3;k++)g_free(names[k]);
  fflush(stderr);
}

typedef struct {
  guint opened,closed;guint64 first_close,last_close;gboolean eos;
  GstElement *notice_mux; /* borrowed from caller's owned ref, never a name match */
  gboolean refusal;
  guint refusal_id;
  guint64 refusal_pts;
} SplitAudit;
static gboolean output_message(GstMessage *m,SplitAudit *a,C545dEpochGate *life,C545dBusGate *busgate){
  const guint64 gen=life->generation;
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR)
    return c545d_bus_event(busgate,life,gen,GST_MESSAGE_SRC(m),C545D_BUS_ERROR,0,NULL,0);
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS){
    if(!c545d_bus_event(busgate,life,gen,GST_MESSAGE_SRC(m),C545D_BUS_EOS,0,NULL,0))return FALSE;
    a->eos=TRUE;
  }
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ELEMENT){
    const GstStructure *s=gst_message_get_structure(m);
    if(s&&gst_structure_has_name(s,"c545d-ci-prefix-refused-original-queued")){
      guint64 generation=0,pts=GST_CLOCK_TIME_NONE;guint id=0;
      /* FIFO: a refusal may precede the open message, but cannot refer to an
       * already closed fragment. Bind to the exact owned inner mux instance. */
      if(!a->notice_mux||GST_MESSAGE_SRC(m)!=GST_OBJECT(a->notice_mux)||a->refusal||
         !busgate->fragments.initialized||busgate->fragments.generation!=gen||
         !gst_structure_get_uint64(s,"generation",&generation)||generation!=gen||
         !gst_structure_get_uint(s,"fragment-id",&id)||!id||id!=busgate->fragments.next_id||
         !gst_structure_get_uint64(s,"pts",&pts)||!GST_CLOCK_TIME_IS_VALID(pts)||
         life->phase>=C545D_E_SEALED||life->output_eos||
         !c545d_epoch_request(life,C545D_E_MUX_REFUSAL)){
        c545d_epoch_fail(life);return FALSE;
      }
      a->refusal=TRUE;a->refusal_id=id;a->refusal_pts=pts;
      fprintf(stderr,"C545D_NATIVE_MUX_REFUSAL,generation=%llu,id=%u,pts=%llu,publication=0\n",
        (unsigned long long)gen,id,(unsigned long long)pts);fflush(stderr);
      return TRUE;
    }
    if(s&&(gst_structure_has_name(s,"splitmuxsink-fragment-opened")||
           gst_structure_has_name(s,"splitmuxsink-fragment-closed"))){
      guint64 t=GST_CLOCK_TIME_NONE;guint id=0;
      gboolean opened=gst_structure_has_name(s,"splitmuxsink-fragment-opened");
      const gchar *location=gst_structure_get_string(s,"location");
      if(!gst_structure_get_uint(s,"fragment-id",&id)||!gst_structure_get_uint64(s,"running-time",&t)||!GST_CLOCK_TIME_IS_VALID(t)||!location){c545d_epoch_fail(life);return FALSE;}
      if(!c545d_bus_event(busgate,life,gen,GST_MESSAGE_SRC(m),opened?C545D_BUS_OPEN:C545D_BUS_CLOSE,id,location,t))return FALSE;
      fprintf(stderr,"C545D_NATIVE_GATE_FRAGMENT,generation=%llu,id=%u,opened=%u\n",(unsigned long long)gen,id,opened?1u:0u);
      if(opened)a->opened++;
      else{
        if(a->closed&&t<=a->last_close)return FALSE;
        if(!a->closed)a->first_close=t;
        a->last_close=t;a->closed++;
        /* 1.28.8 reports fragment-offset/duration at close. Preserve exact
         * numeric evidence rather than treating last running-time as end. */
        guint64 offset=GST_CLOCK_TIME_NONE,duration=GST_CLOCK_TIME_NONE;
        gboolean timing_ok=gst_structure_get_uint64(s,"fragment-offset",&offset)&&
          gst_structure_get_uint64(s,"fragment-duration",&duration)&&
          GST_CLOCK_TIME_IS_VALID(offset)&&GST_CLOCK_TIME_IS_VALID(duration)&&
          duration>0&&offset<G_MAXUINT64-duration;
        fprintf(stderr,"C545D_NATIVE_FRAGMENT_TIMING,generation=%llu,id=%u,offset_ns=%llu,duration_ns=%llu,last_running_ns=%llu,valid=%u\n",
          (unsigned long long)gen,id,(unsigned long long)offset,(unsigned long long)duration,
          (unsigned long long)t,timing_ok?1u:0u);
      }
      fprintf(stderr,"C545D_NATIVE_HOUR_SPLIT,opened=%u,closed=%u,running_ns=%llu\n",a->opened,a->closed,(unsigned long long)t);fflush(stderr);
    }
  }
  return TRUE;
}
/* Hosted synthetic error trial. Never used by ordinary recording. */
typedef struct {
  gboolean enabled,error,hash_bad;
  guint fail_at;
  gint requested_bad;
  gchar *prefix,*absent,*first_hash;
  gulong handler;
} OutputErrorTrial;
static gchar *output_error_location(GstElement *mux,guint id,gpointer data){
  (void)mux;OutputErrorTrial *trial=data;
  if(id>=trial->fail_at){
    if(id==trial->fail_at)g_atomic_int_inc(&trial->requested_bad);
    return g_strdup_printf("%s%csegment-%010u.mp4",trial->absent,G_DIR_SEPARATOR,id);
  }
  return g_strdup_printf("%s%010u.mp4",trial->prefix,id);
}
static gchar *closed_fixture_hash(const gchar *prefix,guint id){
  gchar *path=g_strdup_printf("%s%010u.mp4",prefix,id),*contents=NULL,*sum=NULL;
  GStatBuf st;gsize n=0;
  /* Only small, owned synthetic fixture fragments are read into memory. */
  if(!g_stat(path,&st)&&st.st_size>0&&st.st_size<=64*1024*1024&&
     g_file_get_contents(path,&contents,&n,NULL)&&n==(gsize)st.st_size)
    sum=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(const guchar*)contents,n);
  g_free(contents);g_free(path);return sum;
}
static gchar *output_error_hash(const gchar *prefix){return closed_fixture_hash(prefix,0u);}

/* CI-only closure evidence from the ACTUAL graph, never a reconstructed
 * lifecycle or a changed session verdict. Readback is performed separately
 * after the worker has exited, with the same file hashes. */
static gboolean ownership_fragment_count_ok(guint64 n){
  /* The ordinary single-file fixture retains its coverage requirement.
   * Both fixed-reference and headroom-qualified hold fixtures can straddle
   * a split. Bind every closed file with the existing bounded census. */
  gboolean split_fixture=g_getenv("C545D_CI_REFERENCE_TARGET_FILE")!=NULL||
    !g_strcmp0(g_getenv("C545D_CI_WORKER_HOLD"),"1");
  return n==1||(split_fixture&&n>=2&&n<=4);
}
static gboolean fault_disposition_closure(const C545dEpochGate *life,
    const C545dFragmentGate *f,gboolean empty,gboolean quiesced){
  C545dEpochGate snapshot=*life;
  gboolean ownership=snapshot.reason==C545D_E_AUDIO_OWNERSHIP_LOSS;
  if(!empty||!quiesced||snapshot.stop_latched||snapshot.closed_fragments>4||
     !c545d_fragment_complete(f,&snapshot))return FALSE;
  if(snapshot.reason==C545D_E_STALL){
    if(!c545d_epoch_seal(&snapshot,snapshot.generation,TRUE,TRUE)||
       c545d_epoch_recoverable(&snapshot))return FALSE;
  }else if((!ownership&&snapshot.reason!=C545D_E_AUDIO_SOURCE_LOSS)||
           !c545d_epoch_recoverable(&snapshot)||snapshot.phase!=C545D_E_SEALED||
           (ownership&&!ownership_fragment_count_ok(snapshot.closed_fragments)))return FALSE;
  /* Ownership recovery already hashes every old file at the graph
   * boundary. Reuse that snapshot, with no additional I/O before retry. */
  for(guint i=0;!ownership&&i<(guint)snapshot.closed_fragments;i++){
    gchar *sum=closed_fixture_hash(f->prefix,i);
    C545dMediaEvidence m={0};
    m.generation=snapshot.generation;m.fragment_id=i;
    /* A closed file is not yet independent decode/admission evidence. */
    C545dMediaDisposition result=c545d_media_disposition(&snapshot,f,&m);
    if(!sum||result!=C545D_RETAIN_UNQUALIFIED){g_free(sum);return FALSE;}
    fprintf(stderr,"C545D_DISPOSITION_CLOSED_FILE,generation=%llu,id=%u,sha256=%s,disposition=%u,publication=0\n",
      (unsigned long long)snapshot.generation,i,sum,(guint)result);
    g_free(sum);
  }
  fprintf(stderr,"C545D_DISPOSITION_CLOSURE,generation=%llu,opened=%llu,closed=%llu,eos_mask=%u,reason=%u,stop_latched=%u,fragment_generation=%llu,next_id=%llu,output_eos=%u,phase=%u,pending=%u,initialized=%u,publication=0\n",
    (unsigned long long)snapshot.generation,(unsigned long long)snapshot.opened_fragments,
    (unsigned long long)snapshot.closed_fragments,snapshot.eos_mask,(guint)snapshot.reason,
    snapshot.stop_latched?1u:0u,(unsigned long long)f->generation,(unsigned long long)f->next_id,
    snapshot.output_eos?1u:0u,(guint)snapshot.phase,f->pending?1u:0u,f->initialized?1u:0u);
  fflush(stderr);return TRUE;
}
static gboolean output_trial_message(GstMessage *m,SplitAudit *a,C545dEpochGate *life,
    C545dBusGate *busgate,OutputErrorTrial *trial){
  guint before=a->closed;
  if(trial->enabled&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR){
    GError *error=NULL;gchar *debug=NULL;
    gst_message_parse_error(m,&error,&debug);
    GstObject *source=GST_MESSAGE_SRC(m);
    gboolean mux_child=source&&busgate->mux&&
      gst_object_has_as_ancestor(source,GST_OBJECT(busgate->mux));
    trial->error=error&&error->domain==GST_RESOURCE_ERROR&&
      (error->code==GST_RESOURCE_ERROR_OPEN_WRITE||error->code==GST_RESOURCE_ERROR_OPEN_READ_WRITE)&&mux_child;
    fprintf(stderr,"C545D_OUTPUT_ERROR_OBSERVED,open_write=%u,mux_child=%u,code=%d,publication=0\n",
      trial->error?1u:0u,mux_child?1u:0u,error?error->code:-1);
    g_clear_error(&error);g_free(debug);fflush(stderr);
  }
  const guint prior_phase=(guint)life->phase;
  gboolean good=output_message(m,a,life,busgate);
  if(!good){
    /* Bounded failure-only evidence; no paths, debug strings or addresses. */
    GstObject *source=GST_MESSAGE_SRC(m);
    const GstStructure *s=GST_MESSAGE_TYPE(m)==GST_MESSAGE_ELEMENT?gst_message_get_structure(m):NULL;
    guint kind=GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS?1u:GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR?2u:
      s&&gst_structure_has_name(s,"splitmuxsink-fragment-opened")?3u:
      s&&gst_structure_has_name(s,"splitmuxsink-fragment-closed")?4u:5u;
    GError *err=NULL;
    if(kind==2)gst_message_parse_error(m,&err,NULL);
    guint error_domain=err?(err->domain==GST_RESOURCE_ERROR?1u:err->domain==GST_STREAM_ERROR?2u:
      err->domain==GST_CORE_ERROR?3u:err->domain==GST_LIBRARY_ERROR?4u:5u):0u;
    fprintf(stderr,"C545D_NATIVE_OUTPUT_REJECT,kind=%u,pipeline=%u,mux=%u,mux_child=%u,prior_phase=%u,reason=%u,eos_mask=%u,opened=%u,closed=%u,fragment_pending=%u,fragment_complete=%u,error_domain=%u,error_code=%d,publication=0\n",
      kind,(guint)(source==busgate->pipeline),(guint)(source==busgate->mux),
      (guint)(source&&busgate->mux&&gst_object_has_as_ancestor(source,GST_OBJECT(busgate->mux))),
      prior_phase,(guint)life->reason,life->eos_mask,a->opened,a->closed,
      (guint)busgate->fragments.pending,(guint)c545d_fragment_complete(&busgate->fragments,life),
      error_domain,err?err->code:0);
    g_clear_error(&err);fflush(stderr);
  }
  if(trial->enabled&&good&&a->closed>before&&a->closed==1){
    trial->first_hash=output_error_hash(trial->prefix);
    if(!trial->first_hash)trial->hash_bad=TRUE;
    else{
      fprintf(stderr,"C545D_OUTPUT_ERROR_PRIOR_SHA256,sha256=%s\n",trial->first_hash);
      fflush(stderr);
    }
  }
  return good;
}
/* Actual GstMessage objects on an isolated bus, through the worker's exact
 * adapter. No media or file I/O, no assertion of physical graph EOS. */
static gboolean boundary_deliver(GstBus *bus,GstMessage *m,SplitAudit *a,
    C545dEpochGate *life,C545dBusGate *gate,gboolean expected){
  if(!m)return FALSE;
  if(!gst_bus_post(bus,m))return FALSE; /* bus owns message even on failure */
  GstMessage *received=gst_bus_pop(bus);
  if(!received)return FALSE;
  gboolean accepted=output_message(received,a,life,gate);
  gst_message_unref(received);
  return accepted==expected;
}
static GstMessage *boundary_fragment(GstElement *source,gboolean opened,guint id,
    const gchar *path,guint64 time){
  return gst_message_new_element(GST_OBJECT(source),gst_structure_new(
    opened?"splitmuxsink-fragment-opened":"splitmuxsink-fragment-closed",
    "fragment-id",G_TYPE_UINT,id,"location",G_TYPE_STRING,path,
    "running-time",G_TYPE_UINT64,time,"fragment-offset",G_TYPE_UINT64,(guint64)0,
    "fragment-duration",G_TYPE_UINT64,(guint64)GST_SECOND,NULL));
}
static gboolean boundary_bus_case(guint kind){
  C545dEpochGate life={0};C545dBusGate gate={0};SplitAudit audit={0};
  GstElement *out=gst_pipeline_new("current"),*old=gst_pipeline_new("old");
  GstElement *mux=gst_element_factory_make("splitmuxsink","mux");
  GstElement *old_mux=gst_element_factory_make("splitmuxsink","mux");
  GstBus *bus=gst_bus_new();
  const gchar *prefix="C:/synthetic-only/segment-";
  const gchar *first="C:/synthetic-only/segment-0000000000.mp4";
  const gchar *second="C:/synthetic-only/segment-0000000001.mp4";
  gboolean ok=FALSE;
  if(!out||!old||!mux||!old_mux||!bus)goto done;
  if(!c545d_epoch_begin(&life,3)||!c545d_bus_bind(&gate,&life,out,mux,prefix))goto done;
  if(!boundary_deliver(bus,boundary_fragment(mux,TRUE,0,first,0),&audit,&life,&gate,TRUE)||
     !boundary_deliver(bus,boundary_fragment(mux,FALSE,0,first,GST_SECOND),&audit,&life,&gate,TRUE))goto done;
  if(audit.closed!=1||life.closed_fragments!=1||audit.opened!=1||life.opened_fragments!=1)goto done;
  GstMessage *m=NULL;
  switch(kind){
  case 0: case 4:
    if(!c545d_epoch_request(&life,C545D_E_OPERATOR))goto done;
    for(guint k=0;k<3;k++)if(!c545d_epoch_track_eos(&life,3,k))goto done;
    m=gst_message_new_eos(GST_OBJECT(kind==0?out:old));break;
  case 1:m=boundary_fragment(old_mux,TRUE,1,second,GST_SECOND);break;
  case 2:m=boundary_fragment(mux,TRUE,1,"C:/synthetic-only/wrong.mp4",GST_SECOND);break;
  case 3:m=gst_message_new_eos(GST_OBJECT(out));break;
  case 5:m=boundary_fragment(mux,FALSE,0,first,GST_SECOND);break;
  case 6:m=gst_message_new_element(GST_OBJECT(mux),gst_structure_new_empty("splitmuxsink-fragment-opened"));break;
  default:goto done;
  }
  if(!boundary_deliver(bus,m,&audit,&life,&gate,kind==0))goto done;
  ok=audit.opened==1&&audit.closed==1&&life.opened_fragments==1&&life.closed_fragments==1&&
    (kind==0?(audit.eos&&life.output_eos&&life.phase==C545D_E_DRAINING):
      (!audit.eos&&!life.output_eos&&life.phase==C545D_E_FAILED&&!c545d_epoch_recoverable(&life)));
done:
  if(bus)gst_object_unref(bus);
  if(mux)gst_object_unref(mux);
  if(old_mux)gst_object_unref(old_mux);
  if(out)gst_object_unref(out);
  if(old)gst_object_unref(old);
  fprintf(stderr,"C545D_BUS_ADAPTER_CONTROL,case=%u,pass=%u,publication=0\n",kind,ok?1u:0u);
  return ok;
}
/* Actual appsrc failure: track1 is activated then stopped, tracks0/2 are in a live
 * synthetic pipeline. The same drain helper used by the worker must stop
 * at the failed EOS and must not send EOS to track2 or retry the batch. */
static gboolean boundary_eos_case(void){
  GError *error=NULL;
  GstElement *pipe=gst_parse_launch("appsrc name=a is-live=true ! fakesink sync=false async=false appsrc name=c is-live=true ! fakesink sync=false async=false",&error);
  GstElement *e[3]={NULL,NULL,NULL},*stopped_pipe=NULL;
  gboolean ok=FALSE;
  if(error||!pipe)goto done;
  stopped_pipe=gst_parse_launch("appsrc name=b is-live=true ! fakesink sync=false async=false",&error);
  if(error||!stopped_pipe)goto done;
  e[0]=gst_bin_get_by_name(GST_BIN(pipe),"a");
  e[1]=gst_bin_get_by_name(GST_BIN(stopped_pipe),"b");
  e[2]=gst_bin_get_by_name(GST_BIN(pipe),"c");
  if(!e[0]||!e[1]||!e[2]||gst_element_set_state(pipe,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE||
     gst_element_get_state(pipe,NULL,NULL,5*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)goto done;
  /* An untouched NULL appsrc can accept EOS: exercise actual start/stop. */
  if(gst_element_set_state(stopped_pipe,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE||
     gst_element_get_state(stopped_pipe,NULL,NULL,5*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS||
     gst_element_set_state(stopped_pipe,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
     gst_element_get_state(stopped_pipe,NULL,NULL,5*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)goto done;
  GstAppSrc *src[3]={GST_APP_SRC(e[0]),GST_APP_SRC(e[1]),GST_APP_SRC(e[2])};
  GstSample *pending[3]={0};gboolean eos[3]={0};
  StartBatch batch={0};C545dDrain drain={0};
  drain.initialized=TRUE;
  for(guint k=0;k<3;k++){batch.n[k]=1;drain.cursor[k]=1;}
  GstFlowReturn control=gst_app_src_end_of_stream(src[1]);
  C545dDrainResult result=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
  C545dDrainResult repeat=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
  ok=control==GST_FLOW_FLUSHING&&result==C545D_DRAIN_ERROR&&repeat==C545D_DRAIN_ERROR&&
    drain.failed&&eos[0]&&!eos[1]&&!eos[2];
  fprintf(stderr,"C545D_EOS_ADAPTER_CONTROL,flow=%d,failed=%u,eos=%u/%u/%u,pass=%u,publication=0\n",
    control,drain.failed?1u:0u,eos[0]?1u:0u,eos[1]?1u:0u,eos[2]?1u:0u,ok?1u:0u);
done:
  if(pipe){
    gboolean stopped=gst_element_set_state(pipe,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
      gst_element_get_state(pipe,NULL,NULL,5*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
    ok=ok&&stopped;
  }
  if(stopped_pipe){
    gboolean stopped=gst_element_set_state(stopped_pipe,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
      gst_element_get_state(stopped_pipe,NULL,NULL,5*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
    ok=ok&&stopped;
  }
  for(guint k=0;k<3;k++)if(e[k])gst_object_unref(e[k]);
  if(stopped_pipe)gst_object_unref(stopped_pipe);
  if(pipe)gst_object_unref(pipe);
  g_clear_error(&error);return ok;
}
static gboolean boundary_refusal_case(guint kind){
  C545dEpochGate life={0};C545dBusGate gate={0};SplitAudit audit={0};
  GstElement *out=gst_pipeline_new("current"),*mux=gst_element_factory_make("splitmuxsink","mux");
  GstElement *inner=gst_element_factory_make("mp4mux","inner");
  GstElement *other=gst_element_factory_make("mp4mux","other");
  GstBus *bus=gst_bus_new();
  const gchar *prefix="C:/synthetic-only/segment-";
  const gchar *first="C:/synthetic-only/segment-0000000000.mp4";
  const gchar *second="C:/synthetic-only/segment-0000000001.mp4";
  gboolean ok=FALSE;
  const guint64 gen=G_GUINT64_CONSTANT(4294967303);
  if(!out||!mux||!inner||!other||!bus)goto done;
  audit.notice_mux=inner;
  if(!c545d_epoch_begin(&life,gen)||!c545d_bus_bind(&gate,&life,out,mux,prefix)||
     !boundary_deliver(bus,boundary_fragment(mux,TRUE,0,first,0),&audit,&life,&gate,TRUE)||
     !boundary_deliver(bus,boundary_fragment(mux,FALSE,0,first,GST_SECOND),&audit,&life,&gate,TRUE)||
     !c545d_epoch_accept(&life,gen,0))goto done;
  /* Cases 0/1/2: active before open, after open, during operator EOS wait.
   * 3..7: wrong source/gen/id, duplicate, missing PTS. */
  if(kind==1||kind==2||kind==6){
    if(!boundary_deliver(bus,boundary_fragment(mux,TRUE,1,second,GST_SECOND),&audit,&life,&gate,TRUE))goto done;
  }
  if(kind==2){
    if(!c545d_epoch_request(&life,C545D_E_OPERATOR))goto done;
    for(guint k=0;k<3;k++)if(!c545d_epoch_track_eos(&life,gen,k))goto done;
  }
  GstStructure *notice=gst_structure_new("c545d-ci-prefix-refused-original-queued",
    "generation",G_TYPE_UINT64,kind==4?gen+1:gen,"fragment-id",G_TYPE_UINT,kind==5?2u:1u,
    "pts",G_TYPE_UINT64,(guint64)GST_SECOND,NULL);
  if(kind==7)gst_structure_remove_field(notice,"pts");
  if(kind==6){
    if(!boundary_deliver(bus,gst_message_new_element(GST_OBJECT(inner),gst_structure_copy(notice)),
                         &audit,&life,&gate,TRUE)){gst_structure_free(notice);goto done;}
  }
  if(!boundary_deliver(bus,gst_message_new_element(GST_OBJECT(kind==3?other:inner),notice),
                       &audit,&life,&gate,kind<3))goto done;
  if(kind>=3){ok=life.phase==C545D_E_FAILED&&!c545d_epoch_recoverable(&life);goto done;}
  if(!audit.refusal||audit.refusal_id!=1||audit.refusal_pts!=GST_SECOND||
     life.phase!=C545D_E_DRAINING||life.reason!=C545D_E_MUX_REFUSAL||
     c545d_epoch_accept(&life,gen,0)||life.accepted[0]!=1||
     !c545d_epoch_request(&life,C545D_E_OPERATOR)||life.reason!=C545D_E_MUX_REFUSAL)goto done;
  if(kind==0&&!boundary_deliver(bus,boundary_fragment(mux,TRUE,1,second,GST_SECOND),&audit,&life,&gate,TRUE))goto done;
  if(kind!=2)for(guint k=0;k<3;k++)if(!c545d_epoch_track_eos(&life,gen,k))goto done;
  if(!boundary_deliver(bus,boundary_fragment(mux,FALSE,1,second,2*GST_SECOND),&audit,&life,&gate,TRUE)||
     !boundary_deliver(bus,gst_message_new_eos(GST_OBJECT(out)),&audit,&life,&gate,TRUE))goto done;
  ok=c545d_epoch_seal(&life,gen,TRUE,TRUE)&&!c545d_epoch_recoverable(&life)&&
     !c545d_epoch_resume(&life,gen+1)&&life.reason==C545D_E_MUX_REFUSAL;
done:
  if(bus)gst_object_unref(bus);
  if(inner)gst_object_unref(inner);if(other)gst_object_unref(other);
  if(mux)gst_object_unref(mux);if(out)gst_object_unref(out);
  fprintf(stderr,"C545D_MUX_REFUSAL_ADAPTER_CONTROL,case=%u,pass=%u,publication=0\n",kind,ok?1u:0u);
  return ok;
}
static gboolean boundary_trials(void){
  gboolean ok=TRUE;
  for(guint k=0;k<7;k++)if(!boundary_bus_case(k))ok=FALSE;
  if(!boundary_eos_case())ok=FALSE;
  for(guint k=0;k<8;k++)if(!boundary_refusal_case(k))ok=FALSE;
  if(ok)fprintf(stderr,"C545D_BOUNDARY_CONTROL_PASS,bus_positive=1,bus_negative=6,eos_failure=1,publication=0\n");
  fflush(stderr);return ok;
}
static guint64 ft64(FILETIME t){return ((guint64)t.dwHighDateTime<<32)|t.dwLowDateTime;}
static gboolean hour_census(guint64 elapsed,const guint64 sent[3],GstAppSrc *src[3]){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD handles=0;FILETIME cr,ex,kr,us;m.cb=sizeof m;
  if(!GetProcessHandleCount(GetCurrentProcess(),&handles)||
     !GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)||
     !GetProcessTimes(GetCurrentProcess(),&cr,&ex,&kr,&us))return FALSE;
  guint64 q[3]={0},bytes[3]={0};
  for(guint k=0;k<3;k++)if(src[k]){
    q[k]=gst_app_src_get_current_level_buffers(src[k]);bytes[k]=gst_app_src_get_current_level_bytes(src[k]);
  }
  fprintf(stderr,"C545D_NATIVE_HOUR_RESOURCE,elapsed_ns=%llu,private=%llu,working_set=%llu,handles=%lu,cpu_100ns=%llu,sent=%llu/%llu/%llu,queues=%llu/%llu/%llu,bytes=%llu/%llu/%llu\n",
    (unsigned long long)elapsed,(unsigned long long)m.PrivateUsage,(unsigned long long)m.WorkingSetSize,(unsigned long)handles,
    (unsigned long long)(ft64(kr)+ft64(us)),(unsigned long long)sent[0],(unsigned long long)sent[1],(unsigned long long)sent[2],
    (unsigned long long)q[0],(unsigned long long)q[1],(unsigned long long)q[2],
    (unsigned long long)bytes[0],(unsigned long long)bytes[1],(unsigned long long)bytes[2]);
  fflush(stderr);return TRUE;
}

typedef struct {
  guint64 seen,prefix,post,conflict,duplicate,missing,first_ref;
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
#include "c545d_worker_retained_output_ci.h"

/* Independent arithmetic feasibility only: observe the first two consecutive
 * ordinarily admitted raw samples per track in the healthy loopback epoch.
 * No extra pulls, owner changes, fault prerequisites, or admission decisions.
 * Shared clock is a fixture assumption; this does not prove source identity,
 * physical sync, or safe recovery after an actual fault. */
static void healthy_fresh_finish(StartGate **gate,gboolean *finished,guint reason,RtResult rc,
    guint n0,guint n1,guint n2,guint denied_domain,guint denied_continuity,guint rows,guint inferred){
  fprintf(stderr,"C545D_HEALTHY_FRESH_WINDOW,n=%u/%u/%u,domain_denied=%u,continuity_denied=%u,rc=%u,rows=%u,inferred=%u,reason=%u,fixture_only=1,source_proof=0,new_admissions=0,publication=0\n",
    n0,n1,n2,denied_domain,denied_continuity,(guint)rc,rows,inferred,reason);
  if(*gate){start_clear(*gate);g_clear_pointer(gate,g_free);}
  *finished=TRUE;
}
static void healthy_fresh_observe(StartGate **slot,gboolean *finished,guint64 generation,
    guint k,GstBuffer *b,const GstSegment *seg){
  if(*finished)return;
  guint64 now=gst_util_get_timestamp();
  if(!*slot){*slot=g_new0(StartGate,1);start_init(*slot,generation+1,now);}
  StartGate *g=*slot;StartBatch batch={0};RtClock fresh={0};GstSegment zero;
  RtResult rc=RT_WAIT;guint reason=0,dd=0,cd=0,rows=0,inferred=0;
  guint n0=g->n[0],n1=g->n[1],n2=g->n[2];
  if(now<g->started||now-g->started>=240*GST_MSECOND){reason=1;goto finish;}
  if(g->n[k]>=2)return;
  GstBuffer *normal=NULL;guint64 ref=GST_CLOCK_TIME_NONE;
  gst_segment_init(&zero,GST_FORMAT_TIME);
  rc=normalize_raw(seg,b,&normal);
  if(rc==RT_OK)rc=start_ref(normal,&ref);
  if(rc==RT_OK&&!GST_CLOCK_TIME_IS_VALID(ref))rc=RT_WAIT;
  if(rc==RT_OK)rc=start_add(g,k,generation+1,now,&zero,normal);
  gst_clear_buffer(&normal);
  n0=g->n[0];n1=g->n[1];n2=g->n[2];
  if(rc!=RT_OK){reason=2;goto finish;}
  if(n0!=2||n1!=2||n2!=2)return;
  now=gst_util_get_timestamp();
  guint64 started=g->started;
  if(now<started||now-started>=240*GST_MSECOND){reason=1;goto finish;}
  rc=start_activate(g,now,FALSE,TRUE,&fresh,&batch);
  dd=rc==RT_DOMAIN&&!fresh.ready&&!fresh.seen&&!batch.n[0]&&!batch.n[1]&&!batch.n[2]&&g->n[0]==2&&g->n[1]==2&&g->n[2]==2;
  if(!dd){reason=3;goto finish;}
  rc=start_activate(g,now,TRUE,FALSE,&fresh,&batch);
  cd=rc==RT_DOMAIN&&!fresh.ready&&!fresh.seen&&!batch.n[0]&&!batch.n[1]&&!batch.n[2]&&g->n[0]==2&&g->n[1]==2&&g->n[2]==2;
  if(!cd){reason=4;goto finish;}
  /* Counterfactual arithmetic control only; never output or take ownership. */
  rc=start_activate(g,now,TRUE,TRUE,&fresh,&batch);
  rows=batch.n[0]+batch.n[1]+batch.n[2];inferred=batch.inferred;
  if(rc!=RT_OK||rows!=6||inferred){reason=5;goto finish;}
  if(gst_util_get_timestamp()-started>=240*GST_MSECOND){reason=1;goto finish;}
finish:
  start_batch_clear(&batch);
  healthy_fresh_finish(slot,finished,reason,rc,n0,n1,n2,dd,cd,rows,inferred);
}

/* Hosted recovery comparator: select streams by declared media, never
 * by guessed SDP index. Unknown caps retain the original selection and
 * invalidate coverage. Callback owns no media and changes no state. */
typedef struct {gint video,audio,other;} TeleSelect;
static gboolean tele_select(GstElement *src,guint num,GstCaps *caps,gpointer data){
  (void)src;(void)num;TeleSelect *a=data;
  gboolean audio=FALSE,video=FALSE,valid=caps&&!gst_caps_is_any(caps)&&!gst_caps_is_empty(caps);
  if(valid)for(guint i=0;i<gst_caps_get_size(caps);i++){
    const GstStructure *s=gst_caps_get_structure(caps,i);
    const gchar *media=gst_structure_get_string(s,"media");
    if(!g_strcmp0(media,"audio"))audio=TRUE;
    else if(!g_strcmp0(media,"video"))video=TRUE;
    else valid=FALSE;
  }
  if(valid&&audio&&!video){g_atomic_int_inc(&a->audio);return FALSE;}
  if(valid&&video&&!audio){g_atomic_int_inc(&a->video);return TRUE;}
  g_atomic_int_inc(&a->other);return TRUE;
}
static void checkpoint(const gchar *phase){fprintf(stderr,"C545D_NATIVE_LIVE_CHECKPOINT,%s\n",phase);fflush(stderr);}
/* Numeric-only snapshot of currently queued input. These reads are not
 * atomic across streaming threads, and do not prove the buffers qualified. */
static void cutoff_snapshot(const gchar *marker,GstElement *sink[3],GstSample *pending[3],GstAppSrc *src[3],
    guint64 generation,const guint64 sent[3],const guint64 last_pts[3],const guint64 last_dur[3]){
  for(guint k=0;k<3;k++){
    GstAppSink *as=GST_APP_SINK(sink[k]);
    guint64 queued=gst_app_sink_get_current_level_buffers(as);
    guint64 queued_time=gst_app_sink_get_current_level_time(as);
    GstBuffer *p=pending[k]?gst_sample_get_buffer(pending[k]):NULL;
    fprintf(stderr,"%s,generation=%llu,track=%u,sent=%llu,last_mapped_pts_ns=%llu,last_duration_ns=%llu,input_queued=%llu,input_time_ns=%llu,pending=%u,pending_raw_pts_ns=%llu,output_queued=%llu,atomic=0\n",
      marker,(unsigned long long)generation,k,(unsigned long long)sent[k],(unsigned long long)last_pts[k],
      (unsigned long long)last_dur[k],(unsigned long long)queued,(unsigned long long)queued_time,
      p?1u:0u,(unsigned long long)(p?GST_BUFFER_PTS(p):GST_CLOCK_TIME_NONE),
      (unsigned long long)gst_app_src_get_current_level_buffers(src[k]));
  }
  fflush(stderr);
}
typedef enum { STOP_AFTER_SPLIT, STOP_BEFORE_CLOCK, STOP_STARTUP_DRAIN, STOP_BEFORE_SPLIT,
               STALL_LEFT, STALL_RIGHT, STALL_AUDIO, STALL_AUDIO_HOURLY, UPSTREAM_OBSERVE,
               OUTPUT_ERROR_FIRST, OUTPUT_ERROR_SECOND, DOMAIN_CONFLICT,
               DOMAIN_DURATION, DOMAIN_CAPS, LIVE_EOS_FAILURE, CLOCK_GAP, CLOCK_RANGE,
               AUDIO_LOSS_RECOVER, AUDIO_LOSS_RESTORED, AUDIO_STARTUP_RETRY, AUDIO_OWNERSHIP_STOP, AUDIO_OWNERSHIP_BOUNDARY, AUDIO_OWNERSHIP_RECOVER } StopPhase;
static gboolean domain_phase(StopPhase p){return p==DOMAIN_CONFLICT||p==DOMAIN_DURATION||p==DOMAIN_CAPS||p==CLOCK_GAP||p==CLOCK_RANGE;}

/* Hosted-only fault injection on a private header of an actual received sample.
 * Do not modify the original sample or payload. Verify the input was trusted
 * by the NTP audit before introducing a second, conflicting reference. */
static GstSample *domain_conflict_sample(GstSample *input,StopPhase phase){
  GstBuffer *b=gst_sample_get_buffer(input);
  NtpAudit before,after;
  if(!b||audit_ntp(b,&before)!=RT_OK||!before.count)return NULL;
  GstBuffer *copy=gst_buffer_copy(b);
  if(!copy)return NULL;
  gpointer iter=NULL;GstMeta *m;GstReferenceTimestampMeta *r=NULL;
  while((m=gst_buffer_iterate_meta_filtered(copy,&iter,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *candidate=(GstReferenceTimestampMeta*)m;
    if(is_ntp_meta(candidate)){r=candidate;break;}
  }
  GstSample *sample=NULL;
  if(phase==CLOCK_RANGE){
    /* Hosted-only private rejected header. A 5 s reference-only shift
     * exceeds the 2 s correction gate even at the opposite valid limit.
     * Keep PTS/DTS, payload and all accepted samples unchanged. */
    const guint64 jump=2*RT_MAX_CORRECTION+GST_SECOND;
    if(r&&GST_BUFFER_PTS_IS_VALID(copy)&&r->timestamp<GST_CLOCK_TIME_NONE-jump){
      gpointer state=NULL;GstMeta *meta;
      while((meta=gst_buffer_iterate_meta_filtered(copy,&state,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
        GstReferenceTimestampMeta *ntp=(GstReferenceTimestampMeta*)meta;
        if(is_ntp_meta(ntp))ntp->timestamp+=jump;
      }
      if(audit_ntp(copy,&after)==RT_OK&&after.count==before.count)
        sample=gst_sample_new(copy,gst_sample_get_caps(input),gst_sample_get_segment(input),NULL);
    }
    gst_buffer_unref(copy);return sample;
  }
  if(phase==CLOCK_GAP){
    /* CI-only rejected sample: move both PTS and all identical NTP
     * references together so the existing correction guard is unchanged.
     * No payload mutation, no change to any accepted data. */
    const guint64 jump=3*GST_SECOND;
    if(r&&GST_BUFFER_PTS_IS_VALID(copy)&&GST_BUFFER_PTS(copy)<GST_CLOCK_TIME_NONE-jump&&
       (!GST_BUFFER_DTS_IS_VALID(copy)||GST_BUFFER_DTS(copy)<GST_CLOCK_TIME_NONE-jump)&&
       r->timestamp<GST_CLOCK_TIME_NONE-jump){
      GST_BUFFER_PTS(copy)+=jump;
      if(GST_BUFFER_DTS_IS_VALID(copy))GST_BUFFER_DTS(copy)+=jump;
      gpointer state=NULL;GstMeta *meta;
      while((meta=gst_buffer_iterate_meta_filtered(copy,&state,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
        GstReferenceTimestampMeta *ref=(GstReferenceTimestampMeta*)meta;
        if(is_ntp_meta(ref))ref->timestamp+=jump;
      }
      if(audit_ntp(copy,&after)==RT_OK&&after.count==before.count)
        sample=gst_sample_new(copy,gst_sample_get_caps(input),gst_sample_get_segment(input),NULL);
    }
    gst_buffer_unref(copy);return sample;
  }
  if(r&&GST_CLOCK_TIME_IS_VALID(r->timestamp)&&r->timestamp<GST_CLOCK_TIME_NONE-1){
    GstCaps *reference=gst_caps_copy(r->reference);
    guint64 timestamp=r->timestamp,duration=r->duration;
    if(reference){
      if(phase==DOMAIN_CONFLICT)timestamp++;
      else if(phase==DOMAIN_DURATION)duration=duration>=GST_CLOCK_TIME_NONE-1?0:duration+1;
      else if(phase==DOMAIN_CAPS)gst_caps_set_simple(reference,"c545d-ci-conflict",G_TYPE_BOOLEAN,TRUE,NULL);
      if(gst_buffer_add_reference_timestamp_meta(copy,reference,timestamp,duration)&&
         audit_ntp(copy,&after)==RT_DOMAIN&&after.count==before.count+1&&!after.invalid&&
         ((phase==DOMAIN_CONFLICT&&after.span==1&&!after.duration_diff&&!after.caps_diff)||
          (phase==DOMAIN_DURATION&&!after.span&&after.duration_diff&&!after.caps_diff)||
          (phase==DOMAIN_CAPS&&!after.span&&!after.duration_diff&&after.caps_diff)))
        sample=gst_sample_new(copy,gst_sample_get_caps(input),gst_sample_get_segment(input),NULL);
      gst_caps_unref(reference);
    }
  }
  gst_buffer_unref(copy);
  return sample;
}
static gboolean domain_clock_same(const RtClock *a,const RtClock *b){
  return a->ref_anchor==b->ref_anchor&&a->run_anchor==b->run_anchor&&
    a->generation==b->generation&&a->seen==b->seen&&a->ready==b->ready&&
    !memcmp(a->last_ref,b->last_ref,sizeof a->last_ref)&&
    !memcmp(a->last_run,b->last_run,sizeof a->last_run);
}

/* Observation only: first receiver-only audio candidate, not a retry trigger.
 * Keep a fixed numeric record; emit after teardown, not in the live loop. */
typedef struct {
  guint64 first_ms,span_ms,first_admitted,cutoff_ms;
  gboolean seen,admission_advanced_after;
} C545dAudioOnset;
static C545dRxCandidate upstream_rx_report(C545dRtpTap taps[3],const uint64_t pulled[3],const guint64 sent[3],
    const guint64 full_since[3],GstSample *pending[3],C545dRxHistory *history,
    guint64 generation,C545dAudioOnset *onset,const gchar *stage){
  C545dRxRow row={0};C545dRxCandidate candidate={0};
  if(!g_strcmp0(stage,"cutoff"))onset->cutoff_ms=GetTickCount64();
  for(guint k=0;k<3;k++){
    if(!c545d_rtp_tap_sample(&taps[k],&row,k))return candidate;
    row.pulled[k]=pulled[k];row.admitted[k]=sent[k];
    if(full_since[k])row.pressure|=1u<<k;
    if(pending[k])row.pending|=1u<<k;
  }
  row.tick=GetTickCount64();
  if(c545d_rx_record(history,generation,&row))candidate=c545d_rx_candidate(history);
  if(!onset->seen&&candidate.valid&&candidate.mask==4){
    onset->seen=TRUE;onset->first_ms=row.tick;
    onset->span_ms=candidate.span_ms;onset->first_admitted=row.admitted[2];
  }
  if(onset->seen&&row.admitted[2]>onset->first_admitted)
    onset->admission_advanced_after=TRUE;
  if(!g_strcmp0(stage,"cutoff"))onset->cutoff_ms=row.tick;
  fprintf(stderr,"C545D_UPSTREAM_RX,tick_ms=%llu,stage=%s,ingress=%llu/%llu/%llu,pulled=%llu/%llu/%llu,admitted=%llu/%llu/%llu,pressure=%u,queued=%u/%u/%u\n",
    (unsigned long long)row.tick,stage,
    (unsigned long long)row.ingress[0],(unsigned long long)row.ingress[1],(unsigned long long)row.ingress[2],
    (unsigned long long)pulled[0],(unsigned long long)pulled[1],(unsigned long long)pulled[2],
    (unsigned long long)sent[0],(unsigned long long)sent[1],(unsigned long long)sent[2],
    row.pressure,row.queued[0],row.queued[1],row.queued[2]);
  if(!g_strcmp0(stage,"cutoff")){
    fprintf(stderr,"C545D_UPSTREAM_RX_CANDIDATE,mask=%u,valid=%u,span_ms=%llu,pending=%u,publication=0\n",candidate.mask,candidate.valid?1u:0u,(unsigned long long)candidate.span_ms,row.pending);
  }
  fflush(stderr);
  return candidate;
}
/* Hosted startup receiver adapter: only fresh, fully qualified rows reach
 * the existing absence classifier. No permission to retry or alter a gate.
 * The two audio ingress counters cover different stages: their maximum is
 * used solely to ensure that zero means zero at BOTH observed stages. */
typedef struct {
  C545dRxHistory history;
  uint64_t pulled[3];
  guint64 next;
  guint samples,valid_samples;
  gboolean audio_seen,deadline_seen,candidate;
} C545dStartupAbsenceObservation;
static void startup_absence_observe(C545dStartupAbsenceObservation *o,C545dStartupManager *manager,
    C545dRtpTap taps[3],GstElement *sink[3],GstSample *pending[3],
    const C545dEpochGate *life,gboolean expired,gboolean output_never_started){
  C545dRxRow row={0};
  C545dStartupManagerSample v=c545d_manager_sample(manager);
  guint live=0;
  gboolean valid=v.valid;
  o->samples++;
  o->deadline_seen|=expired;
  o->candidate=FALSE;
  for(guint k=0;k<3;k++){
    GstState current=GST_STATE_NULL;
    if(!c545d_rtp_tap_sample(&taps[k],&row,k))valid=FALSE;
    if(!sink[k]||gst_element_get_state(sink[k],&current,NULL,0)==GST_STATE_CHANGE_FAILURE||
       current!=GST_STATE_PLAYING||gst_app_sink_is_eos(GST_APP_SINK(sink[k])))valid=FALSE;
    else live|=1u<<k;
    row.pulled[k]=o->pulled[k];row.admitted[k]=life->accepted[k];
    if(pending[k])row.pending|=1u<<k;
  }
  if(!valid||!v.video_packets||!row.ingress[1]||!row.pulled[0]||!row.pulled[1]){
    /* A contended or incomplete reading cannot bridge a missing interval. */
    o->history.n=0;return;
  }
  row.ingress[2]=MAX(v.audio_packets,row.ingress[2]);
  row.tick=GetTickCount64();
  o->valid_samples++;
  if(row.ingress[2]&&row.pulled[2])o->audio_seen=TRUE;
  /* Valid mapped/active/linked wide manager pads plus positively received
   * and pulled right video establish receiver-local expected/live tracks. */
  o->candidate=c545d_audio_startup_absent(&o->history,life,&row,C545D_EPOCH_ALL,live,
      expired,output_never_started);
}
/* The two pipelines have independent streaming tasks. Install every input
 * probe before PLAY. The bounded, nonleaky appsinks can then receive while
 * the new generation constructs its output; admission still requires the
 * original three-track reference and startup gates. */
/* Verify literal credentials on the actual NULL elements without contacting
 * a server. Use only public synthetic constants; never log property values. */
static gboolean ci_graph_binding_probe(GstElement *w,GstElement *t){
  const gchar *user="fixture user",*password="fixture \" ! % \\ secret";
  if(!c545d_bind_camera_inputs(w,t,"127.0.0.1",user,password,FALSE))return FALSE;
  gboolean ok=!c545d_bind_camera_inputs(w,t,"not-an-ip",user,password,FALSE)&&
    !c545d_bind_camera_inputs(w,t,"127.0.0.1",user,NULL,FALSE)&&
    !c545d_bind_camera_inputs(w,t,"127.0.0.1",user,password,TRUE)&&
    !c545d_bind_camera_inputs(w,w,"127.0.0.1",user,password,FALSE);
  GstElement *sources[2]={w,t};
  const gchar *urls[2]={"rtsp://127.0.0.1:554/stream1","rtsp://127.0.0.1:554/stream6"};
  for(guint k=0;k<2;k++){
    gchar *actual=NULL,*u=NULL,*p=NULL;
    g_object_get(sources[k],"location",&actual,"user-id",&u,"user-pw",&p,NULL);
    ok=ok&&!g_strcmp0(actual,urls[k])&&!g_strcmp0(u,user)&&!g_strcmp0(p,password);
    g_free(actual);g_free(u);g_free(p);
  }
  /* Replace dummy credentials before the actual loopback connection. */
  if(!c545d_bind_camera_inputs(w,t,"127.0.0.1",NULL,NULL,TRUE))ok=FALSE;
  for(guint k=0;k<2;k++){
    gchar *u=NULL,*p=NULL;
    g_object_get(sources[k],"user-id",&u,"user-pw",&p,NULL);
    ok=ok&&!u&&!p;g_free(u);g_free(p);
  }
  fprintf(stderr,"C545D_NATIVE_GRAPH_BINDING_PROBE,pass=%u,invalid_cases=4,fixture_auth_cleared=1,publication=0\n",(guint)ok);
  fflush(stderr);return ok;
}
static gboolean start_recording_input(GstElement *in,gboolean restored,guint64 generation,guint64 *play_at){
  checkpoint("input_play_begin");
  *play_at=gst_util_get_timestamp();
  if(restored)fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=input_play_request,tick_ms=%llu,publication=0\n",
    (unsigned long long)generation,(unsigned long long)GetTickCount64());
  if(gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)return FALSE;
  checkpoint("input_play_end");
  return TRUE;
}
#include "c545d_entry_barrier_ci.h"

static gboolean run(const gchar *path,gboolean fault_mode,guint64 generation,C545dSession *session,gboolean multi,const gchar *stop_path,StopPhase stop_phase){
  C545dEpochGate *life=&session->epoch;
  gboolean audio_recovery=stop_phase==AUDIO_LOSS_RECOVER&&generation==1;
  gboolean ownership_recovery=stop_phase==AUDIO_OWNERSHIP_RECOVER&&generation==1;
  /* CI-only first integration step: qualify the existing worker's real
   * output close while input remains live, then use legacy full reconnect.
   * No retained-sample transfer or new output ownership in this arm. */
  gboolean hold_trial=ownership_recovery&&!g_strcmp0(g_getenv("C545D_CI_WORKER_HOLD"),"1");
  gboolean holding=FALSE,hold_closed=FALSE;guint64 hold_at=0,hold_low_since=0;
  /* Hosted attribution only: timestamps in the existing hold clock, emitted
   * at done, after transfer/fallback decision. No change to drain policy. */
  const gboolean hold_close_timing=hold_trial&&!g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1");
  guint64 close_timing[6]={0},close_fragment_at[4]={0};
  guint64 close_initial_fragments=0;gboolean close_timing_started=FALSE,close_timing_overflow=FALSE;
  EntryBarrier *barrier=NULL;gboolean prime_attempted=FALSE;
  guint hold_reject=0;
  gboolean transfer_trial=hold_trial&&!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER"),"1");
  gboolean transfer_split=transfer_trial&&!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_SPLIT"),"1");
  gboolean source_sr_trial=transfer_trial&&!g_strcmp0(g_getenv("C545D_CI_WORKER_SR_STEP"),"1")&&
    !g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_CADENCE"),"1")&&
    g_strcmp0(g_getenv("C545D_CI_WORKER_CADENCE_CONTROL"),"1");
  Handoff retained_handoff={0};C545dEpochGate retained_old={0};gint transfer_result=0,transfer_injected=-1;
  gboolean wire_cross_refuse=source_sr_trial&&!g_strcmp0(g_getenv("C545D_CI_WIRE_CROSS_REFUSE"),"1");
  gboolean forward_pending_trial=source_sr_trial&&!g_strcmp0(g_getenv("C545D_CI_SR_FORWARD_PENDING"),"1");
  PendingForwardHandoff forward_ticket={0};
  gboolean forward_cut=FALSE,forward_arm_sent=FALSE;gint last_live_audio_id=-1;
  gboolean forward_unarmed=forward_pending_trial&&!g_strcmp0(g_getenv("C545D_CI_SR_FORWARD_UNARMED"),"1");
  const gchar *forward_arm_file=forward_pending_trial?g_getenv("C545D_CI_SR_FORWARD_ARM_FILE"):NULL;
  gboolean prospective_trial=transfer_trial&&!g_strcmp0(g_getenv("C545D_CI_PROSPECTIVE_EOS"),"1");
  gboolean post_reject_entry=prospective_trial&&transfer_split&&
    !g_strcmp0(g_getenv("C545D_CI_POST_REJECT_ENTRY"),"1")&&
    !g_strcmp0(g_getenv("C545D_CI_POST_REJECT"),"1");
  /* Reuse the existing prospective triplet only when actual entry
   * requires it. No wait for coverage or additional ownership slots. */
  gboolean natural_entry=transfer_trial&&!prospective_trial&&
    !g_strcmp0(g_getenv("C545D_CI_NATURAL_ENTRY"),"1")&&
    !g_strcmp0(g_getenv("C545D_CI_NATURAL_CUSTODY"),"1")&&
    !g_strcmp0(g_getenv("C545D_CI_FINAL_START"),"1")&&
    (g_strcmp0(g_getenv("C545D_CI_NATURAL_CLAIM_ABORT"),"1")||
     !g_strcmp0(g_getenv("C545D_CI_NATURAL_CLAIM_EXPIRY"),"1"));
  GstSample *prospective[3]={0},*entry_second[3]={0};guint prospective_mask=0;gboolean prospective_pass=FALSE;
  /* Opt-in actual SR-step fixture: capture raw rows while old output closes.
   * Capturing is not admission or validation, and never waits for a sample. */
  gboolean early_sr_window=source_sr_trial&&!g_strcmp0(g_getenv("C545D_CI_SR_EARLY_WINDOW"),"1");
  GstSample *early_first[3]={0},*early_second[3]={0};
  /* Two proof slots + six extra FIFO slots = eight total retained audio rows. */
  RetainedAudioFifo forward_extra={0};
  /* Hosted stress only: create measured post-ticket input backlog, without
   * sender coordination or modifying the original entry/hold gates. */
  gboolean forward_backlog_trial=forward_unarmed&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_BACKLOG"),"1");
  gboolean pre_ticket_trial=forward_unarmed&&!forward_backlog_trial&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_PRETICKET"),"1");
  gboolean unpaced_capacity=pre_ticket_trial&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_UNPACED"),"1");
  guint64 pre_ticket_wait=0;
  gboolean capacity_reject_trial=pre_ticket_trial&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_CAPACITY_REJECT"),"1");
  gboolean capacity_reject_injected=FALSE;
  guint capacity_proof_released=0;
  gboolean capacity_limit_trial=pre_ticket_trial&&!capacity_reject_trial&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_CAPACITY_LIMIT"),"1");
  gboolean capacity_declined=FALSE,pre_ticket_pacing_failed=FALSE;
  guint64 capacity_prefix[3]={0};
  gboolean backlog_released=FALSE;
  guint64 backlog_level=0,backlog_us=0;guint backlog_after_eos=0;
  guint early_mask=0,early_second_mask=0;
  RetainedGuardAudit deferred_guard={0};
  GstElement *prepared_output=NULL;
  gboolean prebuild_trial=transfer_trial&&!g_strcmp0(g_getenv("C545D_CI_RETAINED_PREBUILD"),"1");
  gboolean guarded_control=natural_entry&&prebuild_trial&&
    !g_strcmp0(g_getenv("C545D_CI_GUARDED_ENTRY_CONTROL"),"1");
  gboolean full_entry=guarded_control&&
    !g_strcmp0(g_getenv("C545D_CI_GUARDED_FULL_ENTRY"),"1");
  /* Independent-source light entry only: overlap custody of the two video
   * proof rows with the existing old EOS wait. No audio pull or admission. */
  gboolean independent_early_video=natural_entry&&prebuild_trial&&!guarded_control&&
    !source_sr_trial&&!early_sr_window&&
    !g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1");
  gboolean early_video_handed=FALSE;

  gboolean guard_refusal_audited=FALSE;
  gboolean audio_restored=stop_phase==AUDIO_LOSS_RESTORED&&(generation==2||generation==3);
  gboolean startup_retry=stop_phase==AUDIO_STARTUP_RETRY&&(generation==1||session->audio_episode),startup_retry_deadline=FALSE;
  if((audio_recovery||ownership_recovery||audio_restored||startup_retry)&&stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS))
    return c545d_session_request_stop(session,session->id);
  if(stop_path&&((!multi&&stop_phase==STOP_AFTER_SPLIT)||g_file_test(stop_path,G_FILE_TEST_EXISTS)))return FALSE;
  if(multi&&(fault_mode||(generation!=3&&!audio_recovery&&!ownership_recovery&&!audio_restored&&!startup_retry&&
     stop_phase!=OUTPUT_ERROR_FIRST&&stop_phase!=OUTPUT_ERROR_SECOND&&stop_phase!=LIVE_EOS_FAILURE)))return FALSE;
  if(!c545d_session_claim_graph(session,generation))return FALSE;
  if(c545d_session_stopped(session)){
    c545d_epoch_request(life,C545D_E_OPERATOR);
    return c545d_session_finish_graph(session,TRUE);
  }
  gboolean receive_first=audio_restored&&!g_strcmp0(g_getenv("C545D_CI_AUDIO_GAP_ARM"),"priority");
  checkpoint("construct_begin");
  GstElement *in=build_input(),*out=receive_first?NULL:build_output(),*w=NULL,*t=NULL,*mux=NULL,*sink[3]={0},*elem[3]={0};
  GstAppSrc *src[3]={0};GstBus *ib=NULL,*ob=NULL;GstMessage *msg=NULL;
  TeleSelect *tele_choice=NULL;
  GstSample *sample=NULL;GstBuffer *normalized=NULL;
  GstCaps *caps[3]={0};GstSegment segs[3],zero;gboolean have[3]={0};
  StartGate gate={0};StartBatch batch={0};RtClock clock={0};C545dDrain drain={0};Audit a[3]={{0}};
  const gchar *names[3]={"v0","v1","a"},*outputs[3]={"o0","o1","o2"};
  /* CI comparison: absorb audio-side backpressure from video encoder/mux
   * without changing codec, timestamps, input queues or cutoff policy.
   * 64 PCMA-decoded 40ms samples = 2.56s / 40960 payload bytes in this fixture.
   * Admission also independently enforces the existing 256KiB byte cap. */
  const guint64 limits[3]={8,8,64},bytes[3]={16*1024*1024,16*1024*1024,256*1024};
  guint64 audio_peak_buffers=0,audio_peak_bytes=0,audio_full_attempts=0;
  guint stage=1,track=3,reason=RT_OK,startup[3]={0},inferred=0;
  guint64 sent[3]={0};
  gboolean ok=FALSE,active=FALSE,gate_started=FALSE,started_output=FALSE,eos[3]={0};
  guint64 progress_at=0,last_sample[3]={0};gboolean announced_drain=FALSE,armed=FALSE;
  C545dTrackInput input_progress[3]={0};
  gint output_count=0;guint64 output_at=0;
  C545dTrackProgress track_progress={0};gboolean watchdog_stop=FALSE;unsigned watchdog_mask=0;
  guint fault=0,discarded=0,stop_discarded=0;
  guint64 last_pts[3]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};
  guint64 last_dur[3]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};
  guint64 audio_live_samples=0,audio_start_samples=0,audio_size_invalid=0;
  gboolean stop_ready=FALSE,operator_stop=FALSE,stop_before_activation=FALSE,stop_media_sealed=FALSE;
  guint64 stop_progress_at=0;
  guint64 phase_hold_at=0;
  gboolean stall_injected=FALSE,stall_drained=FALSE;
  gboolean ownership_boundary=stop_phase==AUDIO_OWNERSHIP_BOUNDARY;
  gboolean ownership_trial=stop_phase==AUDIO_OWNERSHIP_STOP||ownership_boundary||ownership_recovery,ownership_started=FALSE;
  /* Reuse existing normal and restored recordings as positive controls.
   * Keep deliberate withholding, transport and startup-negative arms unchanged. */
  gboolean ownership_healthy=!fault_mode&&(stop_phase==STOP_AFTER_SPLIT||stop_phase==AUDIO_LOSS_RESTORED);
  /* Only the paired continuous-source fixtures use the isolated fault window.
   * Select the actual pull after both video owners have had their turn.
   * This is a fixture precondition, not permission to recover mixed faults. */
  gboolean isolated_ownership=ownership_trial&&!ownership_boundary&&
    !g_strcmp0(g_getenv("C545D_CI_ISOLATED_OWNERSHIP"),"1");
  const gchar *gap_arm=g_getenv("C545D_CI_AUDIO_GAP_ARM");
  const gchar *target_path=g_getenv("C545D_CI_REFERENCE_TARGET_FILE");
  guint target_local=G_MAXUINT;guint64 fence_start=0;
  gboolean matched_cut=ownership_recovery&&isolated_ownership&&gap_arm!=NULL;
  gboolean audio_priority=!g_strcmp0(gap_arm,"priority");
  guint64 extra_audio_sent=0;
  GstPad *audio_ingress_pad=NULL;gulong audio_ingress_token=0;
  AudioIngressTrace *audio_ingress=NULL;
  GstPad *reject_rtp_pad=NULL;gulong reject_rtp_token=0;RejectRtpTrace *reject_rtp=NULL;
  RejectPreTap *reject_pre=NULL;
  gboolean trace_rejection=(ownership_recovery||audio_restored)&&
    (!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_REJECT"),"1")||!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_CADENCE"),"1")||prospective_trial);
  guint64 last_committed_raw[3]={GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE,GST_CLOCK_TIME_NONE};
  StartGate *healthy_fresh_gate=NULL;gboolean healthy_fresh_done=FALSE;
  gboolean healthy_fresh_enabled=trace_rejection&&ownership_recovery&&generation==1&&
    !g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_REJECT"),"1")&&
    !g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1");
  gboolean trace_audio_ingress=(matched_cut||(audio_restored&&gap_arm&&target_path)||trace_rejection)&&
    !g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1");
  gboolean after_split=!g_strcmp0(gap_arm,"terminal-after-split");
  /* Separate test-only contrast: preserve the original sustained withholding
   * trigger and prompt cutoff, vary only the automatic split interval. */
  gboolean short_split=stop_phase==STALL_AUDIO&&multi&&!gap_arm&&
    !g_strcmp0(g_getenv("C545D_CI_PHASE7_SHORT_SPLIT"),"1")&&
    g_strcmp0(g_getenv("C545D_CI_GUARDED_STALL"),"1");
  /* Terminal-only candidate: a valid growing owner deficit is observable
   * before the admission watchdog. No injection flag or source marker input. */
  gboolean monitor_deficit=after_split||!g_strcmp0(gap_arm,"terminal")||
    (stop_phase==STALL_AUDIO&&g_strcmp0(g_getenv("C545D_CI_GUARDED_STALL"),"1"));
  gboolean ownership_fault=FALSE,ownership_proven=FALSE,ownership_drained=FALSE;
  gboolean deficit_pending=FALSE;guint64 deficit_peers[2]={0};
  guint64 ownership_out=0,ownership_in=0,ownership_sent=0,ownership_checks=0;
  guint64 stall_baseline[3]={0};
  /* Opt-in CI experiment, active ONLY after deliberate fixture withholding. */
  C545dLeadGuard lead_guard={0};
  guint64 lead_since[3]={0},lead_deferrals[3]={0};
  gboolean lead_enabled=FALSE,lead_expired=FALSE;
  guint64 lead_peak=0;
  gboolean upstream=stop_phase==UPSTREAM_OBSERVE||audio_recovery,upstream_ready=FALSE,upstream_safe=FALSE;
  gboolean first_restored_audio=FALSE;
  guint64 upstream_next=0;uint64_t upstream_pulled[3]={0};
  C545dRtpTap upstream_taps[3]={0};
  C545dStartupManager *startup_manager=NULL;
  C545dStartupAbsenceObservation startup_absence={0};
  C545dStartupManagerSample startup_manager_proof={0},startup_manager_last={0};
  guint startup_manager_samples=0,startup_manager_valid_samples=0,startup_manager_errors=0;
  guint startup_manager_batch_video=0,startup_manager_batch_audio=0;
  guint64 startup_manager_next=0;
  gboolean startup_manager_required=stop_phase==STOP_BEFORE_SPLIT||audio_recovery||audio_restored||startup_retry;
  C545dRxHistory upstream_history={0};C545dAudioOnset audio_onset={0};
  guint stall_track=(stop_phase==STALL_AUDIO_HOURLY||ownership_trial)?2:
    stop_phase>=STALL_LEFT&&stop_phase<=STALL_AUDIO?(guint)(stop_phase-STALL_LEFT):3;
  /* Separate hosted fixture windows; never change ordinary recording.
   * Relative to the observed first fragment close, not camera wall time. */
  const gchar *lead_window=g_getenv("C545D_CI_GUARDED_SPLIT_WINDOW");
  guint64 lead_split_delay=0;
  if(stall_track==2&&stop_phase==STALL_AUDIO&&multi&&
     !g_strcmp0(g_getenv("C545D_CI_GUARDED_STALL"),"1")){
    if(!g_strcmp0(lead_window,"after-first"))lead_split_delay=100*GST_MSECOND;
    else if(!g_strcmp0(lead_window,"near-next"))lead_split_delay=3600*GST_MSECOND;
  }
  const guint extra[3]={15*HOUR_RUN_SECONDS,15*HOUR_RUN_SECONDS,25*HOUR_RUN_SECONDS};
  SrState sr[2]={0};Attr attr[2]={0};for(guint k=0;k<2;k++){g_mutex_init(&sr[k].lock);g_mutex_init(&attr[k].lock);attr[k].sr=&sr[k];}
  MetaProbe probes[2][4]={0};gboolean domain_stop=FALSE;guint domain_track=3;
  gboolean domain_trial=domain_phase(stop_phase),domain_injected=FALSE,domain_safe=FALSE;
  gboolean domain_backlog_trial=stop_phase==DOMAIN_CONFLICT&&!g_strcmp0(g_getenv("C545D_CI_DOMAIN_BACKLOG"),"1");
  guint domain_remaining[3]={0};gboolean domain_backlog_covered=FALSE;
  gboolean gap_stop=FALSE,range_stop=FALSE;guint64 gap_drain_at=0;
  gboolean live_eos_trial=stop_phase==LIVE_EOS_FAILURE,live_eos_failed=FALSE;
  gboolean startup_reject_trace=live_eos_trial||upstream;
  /* One numeric snapshot of the phase19 startup decision; no media retained,
   * no logging while receiving, no change to the admission predicate. */
  struct {
    gboolean captured,within_time,checked,checked_within_time,prior_valid,cur_valid,proof,oracle;
    guint track,initial,final,rows,prior_id,cur_id;
    guint64 age,checked_age,previous_run,previous_duration,current_run;
  } startup_reject={0};
  gchar *live_eos_prefix=NULL,*live_eos_hash=NULL;
  RtClock domain_before={0};guint64 domain_sent[3]={0},domain_accepted[3]={0};
  SplitAudit split={0};C545dBusGate busgate={0};
  gboolean refusal_cutoff=FALSE,refusal_drained=FALSE;guint refusal_discarded=0;
  guint64 refusal_at=0;
  OutputErrorTrial output_trial={0};
  guint64 next_sample=0;guint samples=0;guint64 elapsed=0;
  guint64 first=0,wall=gst_util_get_timestamp(),full_since[3]={0};
  guint64 input_play_at=GST_CLOCK_TIME_NONE;
  gboolean startup_absence_exit=FALSE;
  GstSample *pending[3]={0};
  TailTap tail[TAIL_TAPS]={0};
  VrProvenance vr_provenance[2]={0};
  if(stop_phase==STALL_AUDIO||stop_phase==STALL_AUDIO_HOURLY||ownership_trial)
    for(guint k=0;k<TAIL_TAPS;k++)tail[k].full_ids=TRUE;
  Trace *tr=g_new0(Trace,2);AuTrace *au=g_new0(AuTrace,2);
  Decoded prev[2]={{0}};gboolean prior[2]={0};guint proven[2]={0},attempted[2]={0},disagree[2]={0};
  for(guint k=0;k<2;k++){g_mutex_init(&tr[k].lock);g_mutex_init(&au[k].lock);}
  gst_segment_init(&zero,GST_FORMAT_TIME);
  checkpoint("construct_end");if(!in||(!receive_first&&!out))goto done;
  if(prebuild_trial){
    guint64 begin=gst_util_get_timestamp();
    prepared_output=build_output();
    if(!prepared_output||!retained_unstarted_output(prepared_output))goto done;
    const gchar *late_static=g_getenv("C545D_CI_LATE_SR_REQUEST");
    if(late_static&&*late_static){
      if(!retained_prepare_late_static(prepared_output,path))goto done;
      fprintf(stderr,"C545D_PREBOUND_STATIC,output_null=1,queues_empty=1,location_checked=1,limits_checked=1,publication=0\n");
    }
    fprintf(stderr,"C545D_RETAINED_PREBUILD,output_null=1,queues_empty=1,elapsed_us=%llu,publication=0\n",
      (unsigned long long)((gst_util_get_timestamp()-begin)/GST_USECOND));fflush(stderr);
  }
  w=gst_bin_get_by_name(GST_BIN(in),"w");t=gst_bin_get_by_name(GST_BIN(in),"t");
  if(!w||!t)goto done;
  if(audio_restored&&generation==2&&!g_strcmp0(g_getenv("C545D_CI_SKIP_TELE_AUDIO"),"1")){
    tele_choice=g_new0(TeleSelect,1);
    g_object_set_data_full(G_OBJECT(t),"c545d-ci-tele-selection",tele_choice,g_free);
    if(!g_signal_connect(t,"select-stream",G_CALLBACK(tele_select),tele_choice))goto done;
  }
  if(startup_manager_required){
    startup_manager=c545d_manager_watch(w);
    c545d_rx_begin(&startup_absence.history,generation);
  }
  if(upstream||startup_manager_required){
    const gchar *names[3]={"ingress0","ingress1","ingress2"};
    c545d_rx_begin(&upstream_history,generation);
    for(guint k=0;k<3;k++){
      GstElement *queue=gst_bin_get_by_name(GST_BIN(in),names[k]);
      gboolean attached=c545d_rtp_tap_attach(&upstream_taps[k],queue);
      gst_clear_object(&queue);
      if(!attached)goto done;
    }
  }
  if(!g_str_has_suffix(path,"%010d.mp4")||!life||life->generation!=generation||life->phase!=C545D_E_ACTIVE)goto done;
  sr[0].new_manager=g_signal_connect(w,"new-manager",G_CALLBACK(sr_manager),&sr[0]);
  sr[1].new_manager=g_signal_connect(t,"new-manager",G_CALLBACK(sr_manager),&sr[1]);
  if(!sr[0].new_manager||!sr[1].new_manager)goto done;
  if(generation==1&&transfer_trial&&!ci_graph_binding_probe(w,t))goto done;
  if(!c545d_bind_camera_inputs(w,t,"127.0.0.1",NULL,NULL,TRUE))goto done;
  if(!attach(&tr[0],in,"vd0")||!attach(&tr[1],in,"vd1")||!au_attach(&au[0],in,"vp0")||!au_attach(&au[1],in,"vp1"))goto done;
  for(guint k=0;k<2;k++){
    for(guint j=0;j<4;j++)probes[k][j].attr=&attr[k];
    const gchar *dep=k?"vd1":"vd0",*parser=k?"vp1":"vp0",*decoder=k?"vc1":"vc0";
    if(!meta_attach(&probes[k][0],in,dep,"sink",k,0)||!meta_attach(&probes[k][1],in,dep,"src",k,1)||
       !meta_attach(&probes[k][2],in,parser,"src",k,2)||!meta_attach(&probes[k][3],in,decoder,"src",k,3))goto done;
  }
  if(trace_audio_ingress){
    audio_ingress=audio_ingress_attach(in,&audio_ingress_pad,&audio_ingress_token);
    if(!audio_ingress)fprintf(stderr,"C545D_AUDIO_INGRESS_UNAVAILABLE,generation=%llu,publication=0\n",(unsigned long long)generation);
  }
  if(trace_rejection&&ownership_recovery&&generation==1){
    reject_rtp=reject_rtp_attach(in,&sr[0],&reject_rtp_pad,&reject_rtp_token);
    if(reject_rtp&&reject_rtp->identity_trace)reject_pre=reject_pre_start(w);
  }
  ib=gst_element_get_bus(in);
  if(!ib)goto done;
  if(receive_first){
    if(stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS))c545d_session_request_stop(session,session->id);
    if(c545d_session_stopped(session)){
      stop_before_activation=c545d_epoch_request(life,C545D_E_OPERATOR);
      goto done;
    }
    if(!start_recording_input(in,TRUE,generation,&input_play_at))goto done;
    out=build_output();
    if(!out)goto done;
    fprintf(stderr,"C545D_RECOVERY_OUTPUT_BUILT_AFTER_INPUT,generation=%llu,elapsed_us=%llu\n",
      (unsigned long long)generation,(unsigned long long)((gst_util_get_timestamp()-input_play_at)/GST_USECOND));
  }
  mux=gst_bin_get_by_name(GST_BIN(out),"mux");
  if(!mux)goto done;
  gchar *prefix=g_strndup(path,strlen(path)-strlen("%010d.mp4"));
  if(live_eos_trial)live_eos_prefix=g_strdup(prefix);
  gboolean bound=c545d_bus_bind(&busgate,life,out,mux,prefix);g_free(prefix);
  if(!bound)goto done;
  /* Existing stock graph remains unmodified; the private candidate may emit
   * the notice in a later opt-in integration. Keep the exact object alive. */
  split.notice_mux=gst_bin_get_by_name(GST_BIN(mux),"muxer");
  if(!tail_attach(&tail[0],out,"o0","src",0,0)||!tail_attach(&tail[1],out,"o1","src",0,1)||
     !tail_attach(&tail[2],out,"m","sink_0",1,0)||!tail_attach(&tail[3],out,"m","sink_1",1,1)||
     !tail_attach(&tail[4],out,"m","src",2,2))goto done;
  if(tail[0].full_ids)for(guint k=0;k<2;k++)
    if(!vr_meta_attach(&vr_provenance[k],out,outputs[k],k,generation))goto done;
  guint64 split_time=0,split_bytes=1;
  g_object_get(mux,"max-size-time",&split_time,"max-size-bytes",&split_bytes,NULL);
  if(split_time!=3600*GST_SECOND||split_bytes!=0)goto done;
  if(multi){
    guint64 requested_split=(short_split?2u:4u)*GST_SECOND;
    g_object_set(mux,"max-size-time",requested_split,NULL);
    g_object_get(mux,"max-size-time",&split_time,NULL);
    if(split_time!=requested_split)goto done;
    if(short_split){fprintf(stderr,"C545D_PHASE7_SHORT_SPLIT,interval_ns=%llu,original_trigger=1,publication=0\n",(unsigned long long)split_time);fflush(stderr);}
  }
  if(!c545d_bind_native_output(mux,path))goto done;
  if(stop_phase==OUTPUT_ERROR_FIRST||stop_phase==OUTPUT_ERROR_SECOND){
    output_trial.enabled=TRUE;output_trial.fail_at=stop_phase==OUTPUT_ERROR_FIRST?0:1;
    output_trial.prefix=g_strndup(path,strlen(path)-strlen("%010d.mp4"));
    gchar *dir=g_path_get_dirname(path);
    output_trial.absent=g_build_filename(dir,"absent-output",NULL);g_free(dir);
    if(g_file_test(output_trial.absent,G_FILE_TEST_EXISTS))goto done;
    output_trial.handler=g_signal_connect(mux,"format-location",G_CALLBACK(output_error_location),&output_trial);
    if(!output_trial.handler)goto done;
  }
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);elem[k]=gst_bin_get_by_name(GST_BIN(out),outputs[k]);
    if(!sink[k]||!elem[k])goto done;src[k]=GST_APP_SRC(elem[k]);
  }
  gst_app_src_set_max_buffers(src[2],limits[2]);
  gst_app_src_set_max_bytes(src[2],bytes[2]);
  if(gst_app_src_get_max_buffers(src[2])!=limits[2]||
     gst_app_src_get_max_bytes(src[2])!=bytes[2])goto done;
  fprintf(stderr,"C545D_NATIVE_AUDIO_QUEUE_POLICY,generation=%llu,buffers=%llu,bytes=%llu,drop=0\n",
    (unsigned long long)generation,(unsigned long long)limits[2],(unsigned long long)bytes[2]);fflush(stderr);
  if(c545d_session_stopped(session)){
    stop_before_activation=c545d_epoch_request(life,C545D_E_OPERATOR);
    goto done;
  }
  stage=2;ob=gst_element_get_bus(out);
  if(!ob||(!receive_first&&!start_recording_input(in,audio_restored,generation,&input_play_at)))goto done;
  if(!hour_census(0,sent,src))goto done;
  next_sample=60*GST_SECOND;samples=1;
  while(gst_util_get_timestamp()-wall<150*GST_SECOND){
    guint64 now=gst_util_get_timestamp();gboolean progress=FALSE;
    audio_peak_buffers=MAX(audio_peak_buffers,gst_app_src_get_current_level_buffers(src[2]));
    audio_peak_bytes=MAX(audio_peak_bytes,gst_app_src_get_current_level_bytes(src[2]));
    if(audio_peak_buffers>limits[2]||audio_peak_bytes>bytes[2])goto done;
    /* Poll the existing private hosted request before pulling more input.
     * An early request cancels unqualified startup, not a successful MP4.
     * Output bus errors are still handled during qualified drain. */
    /* Hold only the fixture producer at a measured boundary. The parent
     * must still create the request, and the regular stop path handles it. */
    if(stop_path&&stop_phase!=STOP_AFTER_SPLIT&&!operator_stop&&!split.refusal){
      gboolean at_boundary=stop_phase==STOP_BEFORE_CLOCK||
        (stop_phase==STOP_STARTUP_DRAIN&&active&&drain.bytes&&(sent[0]||sent[1]||sent[2]))||
        /* The short-content oracle's first audio marker arrives just after
         * 2s. Keep 2.5s of live media for readback, below the 4s split. */
        ((stop_phase==STOP_BEFORE_SPLIT||audio_restored)&&active&&!drain.bytes&&split.opened==1&&!split.closed&&
         sent[0]>startup[0]&&sent[1]>startup[1]&&sent[2]>startup[2]&&
         GST_CLOCK_TIME_IS_VALID(last_pts[2])&&last_pts[2]>=2500*GST_MSECOND);
      /* The restored fixture previously paused before the owner could
       * observe any post-baseline audio. Qualify real live progress before
       * announcing the fixture-ready marker; never delay an actual Stop. */
      if(audio_restored&&!stop_ready&&active&&!drain.bytes&&
         !c545d_session_stopped(session)&&!g_file_test(stop_path,G_FILE_TEST_EXISTS)){
        gboolean covered=ownership_started&&ownership_checks&&sent[2]>ownership_sent&&!ownership_fault;
        if(at_boundary&&!covered)at_boundary=FALSE;
        if(!covered&&(split.closed||split.opened>1||
           (GST_CLOCK_TIME_IS_VALID(last_pts[2])&&last_pts[2]>=split_time))){
          checkpoint("restored_ownership_coverage_missed");goto done;
        }
      }
      if(at_boundary&&!stop_ready){
        stop_ready=TRUE;phase_hold_at=now;
        fprintf(stderr,"C545D_NATIVE_STOP_BOUNDARY,phase=%u,remaining=%llu,sent=%llu/%llu/%llu,opened=%u,closed=%u\n",
          (guint)stop_phase,(unsigned long long)drain.bytes,(unsigned long long)sent[0],
          (unsigned long long)sent[1],(unsigned long long)sent[2],split.opened,split.closed);
        fflush(stderr);checkpoint("operator_stop_ready");
      }
      if(stop_ready&&!c545d_session_stopped(session)&&!g_file_test(stop_path,G_FILE_TEST_EXISTS)){
        if(now-phase_hold_at>10*GST_SECOND)goto done;
        g_usleep(1000);continue;
      }
    }
    if(stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS)&&!c545d_session_stopped(session))
      c545d_session_request_stop(session,session->id);
    if(!domain_stop&&!watchdog_stop&&!operator_stop&&!split.refusal&&c545d_session_stopped(session)){
      if(!c545d_epoch_request(life,C545D_E_OPERATOR))goto done;
      operator_stop=TRUE;stop_progress_at=now;
      for(guint k=0;k<3;k++)if(pending[k]){
        gst_sample_unref(pending[k]);pending[k]=NULL;stop_discarded++;
      }
      checkpoint("operator_stop_observed");
      if(!active){stop_before_activation=TRUE;goto done;}
      if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
    }
    msg=(domain_stop||operator_stop||split.refusal)?NULL:gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg){
      if(!fault_mode||!armed||drain.bytes)goto done;
      fault=GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR?1:2;
      gst_message_unref(msg);msg=NULL;
    }
    if(!domain_stop&&!split.refusal&&fault_mode&&armed&&!fault){
      for(guint k=0;k<3;k++){
        if(gst_app_sink_is_eos(GST_APP_SINK(sink[k]))){fault=3;break;}
        if(last_sample[k]&&!pending[k]&&!full_since[k]&&now-last_sample[k]>3*GST_SECOND){fault=4;break;}
      }
    }
    if(fault){
      checkpoint("fault_detected");
      cutoff_snapshot("C545D_NATIVE_FAULT_CUTOFF",sink,pending,src,generation,sent,last_pts,last_dur);
      if(!c545d_epoch_request(life,C545D_E_TRANSPORT))goto done;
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
      gboolean good=output_trial_message(msg,&split,life,&busgate,&output_trial);gst_message_unref(msg);msg=NULL;
      if(!good||split.eos)goto done;
    }
    if(!active&&gate_started&&startup_manager_required&&!operator_stop&&!split.refusal){
      guint64 observe_now=gst_util_get_timestamp();
      guint64 origin=(startup_retry||stop_phase==STOP_BEFORE_SPLIT)?input_play_at:gate.started;
      if(GST_CLOCK_TIME_IS_VALID(origin)&&GST_CLOCK_TIME_IS_VALID(observe_now)&&
         observe_now>=origin&&observe_now-origin>=START_TIME&&
         (!startup_absence.deadline_seen||observe_now>=startup_absence.next)){
        startup_absence_observe(&startup_absence,startup_manager,upstream_taps,sink,pending,life,TRUE,!started_output);
        startup_absence.next=observe_now+C545D_AUDIO_INPUT_SAMPLE_MS*GST_MSECOND;
        if((startup_retry||stop_phase==STOP_BEFORE_SPLIT)&&startup_absence.candidate){
          startup_absence_exit=TRUE;startup_retry_deadline=startup_retry;stage=4;track=3;reason=RT_GAP;goto done;
        }
      }
    }
    if(split.refusal&&!refusal_cutoff){
      if(!active||!drain.initialized)goto done;
      refusal_cutoff=TRUE;refusal_at=gst_util_get_timestamp();
      /* Cutoff is the serialized worker's observation, not the earlier
       * streaming-thread emission. Never claim unadmitted input is saved. */
      cutoff_snapshot("C545D_NATIVE_MUX_REFUSAL_CUTOFF",sink,pending,src,generation,sent,last_pts,last_dur);
      for(guint k=0;k<3;k++)if(pending[k]){
        gst_sample_unref(pending[k]);pending[k]=NULL;refusal_discarded++;
      }
      if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
    }
    /* CI only: actual first fragment closed, then induce partial EOS failure.
     * Never claim that the unfinalized tail is preserved. */
    if(live_eos_trial&&!split.refusal&&active&&!drain.bytes&&split.closed==1&&
       sent[0]>startup[0]+10&&sent[1]>startup[1]+10&&sent[2]>startup[2]+10){
      live_eos_hash=output_error_hash(live_eos_prefix);
      if(!live_eos_hash)goto done;
      fprintf(stderr,"C545D_LIVE_EOS_PRIOR_SHA256,sha256=%s\n",live_eos_hash);fflush(stderr);
      if(!c545d_epoch_request(life,C545D_E_OPERATOR))goto done;
      for(guint k=0;k<3;k++)if(pending[k]){gst_sample_unref(pending[k]);pending[k]=NULL;discarded++;}
      if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
         gst_element_get_state(in,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)goto done;
      for(guint k=0;k<3;k++){
        GstState state=GST_STATE_VOID_PENDING;
        if(eos[k]||gst_element_get_state(elem[k],&state,NULL,2*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS||
           state!=GST_STATE_PLAYING)goto done;
      }
      if(gst_element_set_state(elem[1],GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
         gst_element_get_state(elem[1],NULL,NULL,2*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)goto done;
      C545dDrainResult finish=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
      GstFlowReturn flow=gst_app_src_end_of_stream(src[1]);
      gboolean repeated=c545d_drain_finish_eos(&drain,&batch,src,pending,eos)==C545D_DRAIN_ERROR;
      live_eos_failed=finish==C545D_DRAIN_ERROR&&drain.failed&&eos[0]&&!eos[1]&&!eos[2]&&
        flow==GST_FLOW_FLUSHING&&repeated;
      fprintf(stderr,"C545D_LIVE_EOS_OBSERVED,flow=%d,failed=%u,eos=%u/%u/%u,repeat_error=%u,pass=%u,publication=0\n",
        (gint)flow,drain.failed?1u:0u,eos[0]?1u:0u,eos[1]?1u:0u,eos[2]?1u:0u,
        repeated?1u:0u,live_eos_failed?1u:0u);fflush(stderr);
      c545d_epoch_fail(life);
      goto done;
    }
    elapsed=now-wall;
    if(elapsed>=next_sample){if(!hour_census(elapsed,sent,src))goto done;samples++;next_sample=elapsed+60*GST_SECOND;}
    if(active&&started_output&&drain.bytes){
      stage=5;
      guint before[3]={drain.cursor[0],drain.cursor[1],drain.cursor[2]};
      /* Fault fixture only: hold back the last three approved audio rows
       * until actual live video rejects. No bytes/identities are altered;
       * original no-progress/deadline checks remain in force. */
      guint reserve=(domain_backlog_trial&&!domain_stop&&!operator_stop&&!split.refusal&&!watchdog_stop)?3u:0u;
      C545dDrainResult dr=c545d_drain_step_reserved(&drain,&batch,src,limits,bytes,reserve);
      if(dr==C545D_DRAIN_ERROR)goto done;
      for(guint k=0;k<3;k++){
        guint advanced=drain.cursor[k]-before[k];
        if(sent[k]>G_MAXUINT64-advanced||sent[k]+advanced>life->accepted[k])goto done;
        sent[k]+=advanced;
        if(advanced)progress=TRUE;
      }
      if(audio_restored&&!first_restored_audio&&drain.cursor[2]>before[2]){
        first_restored_audio=TRUE;
        fprintf(stderr,"C545D_AUDIO_RECOVERY_FIRST_TRANSFER,generation=%llu,pid=%lu,tick_ms=%llu\n",
          (unsigned long long)generation,(unsigned long)GetCurrentProcessId(),
          (unsigned long long)GetTickCount64());fflush(stderr);
      }
      if(dr==C545D_DRAIN_DONE&&!announced_drain){announced_drain=TRUE;checkpoint("startup_drained");}
    }
    /* Readiness is a coverage condition for the hosted trial, not a
     * requirement for honoring an operator stop. Qualified startup rows
     * continue draining, but no new live data can be admitted. */
    if(stop_phase==STOP_AFTER_SPLIT&&stop_path&&!domain_stop&&!operator_stop&&!stop_ready&&active&&!drain.bytes&&split.closed>=1&&
       sent[0]>=startup[0]+extra[0]&&sent[1]>=startup[1]+extra[1]&&sent[2]>=startup[2]+extra[2]){
      stop_ready=TRUE;checkpoint("operator_stop_ready");
    }
    if(split.refusal){
      C545dDrainResult finish=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
      if(finish==C545D_DRAIN_ERROR)goto done;
      if(finish==C545D_DRAIN_DONE)break;
      if(progress)refusal_at=gst_util_get_timestamp();
      else if(gst_util_get_timestamp()-refusal_at>5*GST_SECOND)goto done;
      g_usleep(1000);continue;
    }
    if(operator_stop){
      /* Admission is frozen. Validate the accepted prefix before closing
       * any peer; completed tracks need not wait for a blocked audio tail. */
      for(guint k=0;k<3;k++)if(startup[k]!=batch.n[k]||sent[k]>life->accepted[k]||
         life->accepted[k]-sent[k]!=startup[k]-drain.cursor[k]||drain.cursor[k]>startup[k])goto done;
      gboolean prior_eos[3]={eos[0],eos[1],eos[2]};
      C545dDrainResult finish=c545d_terminal_track_eos(&drain,&batch,src,pending,eos);
      if(finish==C545D_DRAIN_ERROR)goto done;
      if(finish==C545D_DRAIN_WAIT)for(guint k=0;k<3;k++)if(!prior_eos[k]&&eos[k]){
        progress=TRUE;
        fprintf(stderr,"C545D_RECOVERY_TERMINAL_TRACK_EOS,reason=operator,track=%u,remaining=%llu,live_admission=0,publication=0\n",
          k,(unsigned long long)drain.bytes);fflush(stderr);
      }
      if(finish==C545D_DRAIN_DONE)break;
      if(progress)stop_progress_at=gst_util_get_timestamp();
      else if(gst_util_get_timestamp()-stop_progress_at>5*GST_SECOND){
        checkpoint("operator_drain_timeout");goto done;
      }
      g_usleep(1000);continue;
    }
    /* Independent successful-admission watchdog. Other tracks cannot
     * mask a stalled track. Finite fixture EOS tracks are excluded. */
    if(active&&!drain.bytes&&!domain_stop&&!operator_stop&&!watchdog_stop){
      uint64_t counts[3]={sent[0],sent[1],sent[2]};
      unsigned mask=0,full=0;
      for(guint k=0;k<3;k++)if(!eos[k]){
        mask|=1u<<k;
        if(full_since[k]&&now-full_since[k]>3*GST_SECOND)full|=1u<<k;
      }
      /* Hosted ownership controls: owner is the sole pull/push caller. Read only the
       * two owner-mutated counters, not a cross-thread queue subtraction.
       * Nonleaky, single-buffer mode and the pre-flush live epoch are required.
       * Snapshot after startup drain with no pending audio. */
      if((ownership_trial||ownership_healthy||monitor_deficit)&&!eos[2]){
        guint64 pulled=0,pushed=0,sink_drop=0,src_drop=0;
        gboolean lists=FALSE;
        gint sink_leaky=-1,src_leaky=-1;
        g_object_get(sink[2],"out",&pulled,"dropped",&sink_drop,"buffer-list",&lists,"leaky-type",&sink_leaky,NULL);
        g_object_get(src[2],"in",&pushed,"dropped",&src_drop,"leaky-type",&src_leaky,NULL);
        gboolean configured=!lists&&!sink_leaky&&!src_leaky&&!sink_drop&&!src_drop;
        if(!ownership_started){
          if(!configured||sent[2]!=life->accepted[2]){
            if(monitor_deficit)monitor_deficit=FALSE;
            else if(!ownership_healthy)goto done;
            else ownership_fault=TRUE;
            fprintf(stderr,"C545D_AUDIO_OWNERSHIP_BASELINE_INVALID,generation=%llu,configured=%u,publication=0\n",
              (unsigned long long)generation,(guint)configured);fflush(stderr);
          }else if(!pending[2]){
            ownership_started=TRUE;ownership_out=pulled;ownership_in=pushed;ownership_sent=sent[2];
          }
        }else{
          guint64 pulled_delta=pulled>=ownership_out?pulled-ownership_out:G_MAXUINT64;
          guint64 pushed_delta=pushed>=ownership_in?pushed-ownership_in:G_MAXUINT64;
          guint64 sent_delta=sent[2]>=ownership_sent?sent[2]-ownership_sent:G_MAXUINT64;
          gboolean valid=configured&&pulled_delta!=G_MAXUINT64&&pushed_delta!=G_MAXUINT64&&
            sent_delta<G_MAXUINT64-1&&sent[2]==life->accepted[2]&&pushed_delta==sent_delta;
          guint64 expected=valid?sent_delta+(pending[2]?1u:0u):G_MAXUINT64;
          if(monitor_deficit){
            /* A nonleaky, single-owner sink has relinquished these samples.
             * Require multiple missing pulls and actual prior admissions.
             * Leave ambiguous observations to the existing watchdog. */
            if(!valid||!sent_delta||full||lead_expired||pulled_delta<=expected){
              deficit_pending=FALSE;
            }else if(!deficit_pending){
              deficit_pending=TRUE;
              deficit_peers[0]=sent[0];deficit_peers[1]=sent[1];
            }else if(pulled_delta-expected>=2&&sent[0]>deficit_peers[0]&&sent[1]>deficit_peers[1]){
              /* An audio-only cutoff needs live peers. Keep the independent
               * watchdog active throughout an ambiguous multi-track stall. */
              ownership_fault=TRUE;
              fprintf(stderr,"C545D_AUDIO_OWNER_DEFICIT,missing=%llu,admitted=%llu,retry=0\n",
                (unsigned long long)(pulled_delta-expected),(unsigned long long)sent_delta);
            }
          }else if(!valid||pulled_delta!=expected){
            ownership_fault=TRUE;
            ownership_proven=valid&&expected<G_MAXUINT64&&pulled_delta==expected+1&&
              ownership_checks>0&&sent_delta>0&&stall_injected&&!watchdog_mask&&!full;
            fprintf(stderr,"C545D_AUDIO_OWNERSHIP_CUTOFF,valid=%u,pulled=%llu,pushed=%llu,admitted=%llu,pending=%u,healthy_checks=%llu,one_unaccounted=%u,publication=0\n",
              (guint)valid,(unsigned long long)pulled_delta,(unsigned long long)pushed_delta,
              (unsigned long long)sent_delta,pending[2]?1u:0u,(unsigned long long)ownership_checks,
              (guint)ownership_proven);fflush(stderr);
          }else{
            if(ownership_checks==G_MAXUINT64)goto done;
            ownership_checks++;
          }
        }
      }
      if(!c545d_track_poll(&track_progress,now,counts,mask,5*GST_SECOND,&watchdog_mask))goto done;
      if(watchdog_mask||full)ownership_proven=FALSE;
      gint emitted=g_atomic_int_get(&tail[4].emitted);
      if(emitted!=output_count){output_count=emitted;output_at=now;}
      if(upstream&&upstream_ready&&now>=upstream_next){
        upstream_rx_report(upstream_taps,upstream_pulled,sent,full_since,pending,&upstream_history,generation,&audio_onset,"sample");
        upstream_next=now+C545D_AUDIO_INPUT_SAMPLE_MS*GST_MSECOND;
      }
      if(watchdog_mask||full||lead_expired||ownership_fault){
        unsigned deliberate=0;
        if(lead_enabled)for(guint k=0;k<3;k++)if(lead_since[k]&&pending[k])deliberate|=1u<<k;
        C545dRxCandidate candidate={0};
        if(upstream)candidate=upstream_rx_report(upstream_taps,upstream_pulled,sent,full_since,pending,&upstream_history,generation,&audio_onset,"cutoff");
        C545dTrackCause cause=c545d_track_cause(input_progress,now,mask&~deliberate,watchdog_mask,full,
          3*GST_SECOND,5*GST_SECOND);
        gboolean exclusive_audio=FALSE;
        if(audio_recovery&&upstream_ready){
          unsigned input_live=mask;
          for(guint k=0;k<3;k++)
            if(gst_app_sink_is_eos(GST_APP_SINK(sink[k])))input_live&=~(1u<<k);
          exclusive_audio=c545d_audio_input_classify(candidate,life,input_live,watchdog_mask,full,cause)==
            C545D_AUDIO_INPUT_ABSENT;
        }
        fprintf(stderr,"C545D_NATIVE_STALL_EVIDENCE,admission=%u,full=%u,withheld=%u,appsink_silent=%u,output_frames=%d,output_idle_ns=%llu\n",
          watchdog_mask,full,cause.withheld,cause.starved,output_count,
          (unsigned long long)(output_at?now-output_at:0));
        watchdog_mask=ownership_fault?4u:cause.withheld?cause.withheld:cause.starved;
        if(lead_enabled){
          fprintf(stderr,"C545D_NATIVE_LEAD_CUTOFF,deliberate=%u,expired=%u,attributed=%u,deferrals=%llu/%llu/%llu,peak_ns=%llu,publication=0\n",
            deliberate,lead_expired?1u:0u,watchdog_mask,(unsigned long long)lead_deferrals[0],
            (unsigned long long)lead_deferrals[1],(unsigned long long)lead_deferrals[2],(unsigned long long)lead_peak);fflush(stderr);
        }
        /* Keep the existing watchdog deadline. Receiver-side evidence
         * gates the dedicated reason only in the hosted recovery trial. */
        /* Only the dedicated hosted recovery arm may authorize this reason.
         * Require no pending owner samples or competing pressure/timeout;
         * all already admitted rows are drained unchanged. */
        gboolean ownership_retry=ownership_recovery&&ownership_proven&&!full&&!lead_expired&&
          !pending[0]&&!pending[1]&&!pending[2]&&mask==7&&!c545d_session_stopped(session);
        if(!(ownership_retry&&c545d_epoch_request_audio_ownership_loss(life,generation,watchdog_mask,TRUE))&&
           !(exclusive_audio&&c545d_epoch_request_audio_loss(life,generation,watchdog_mask,TRUE))&&
           !c545d_epoch_request(life,C545D_E_STALL))goto done;
        if(ownership_recovery){
          if(matched_cut)fprintf(stderr,"C545D_AUDIO_SERVICE,extra_enabled=%u,extra_admitted=%llu\n",
            (guint)audio_priority,(unsigned long long)extra_audio_sent);
          fprintf(stderr,"C545D_AUDIO_OWNERSHIP_RECOVERY_CLASSIFIED,qualified=%u,tick_ms=%llu,publication=0\n",
            (guint)(life->reason==C545D_E_AUDIO_OWNERSHIP_LOSS),(unsigned long long)GetTickCount64());fflush(stderr);
        }
        if(audio_recovery){
          fprintf(stderr,"C545D_AUDIO_RECOVERY_CLASSIFIED,audio_loss=%u,tick_ms=%llu\n",
            life->reason==C545D_E_AUDIO_SOURCE_LOSS?1u:0u,
            (unsigned long long)audio_onset.cutoff_ms);fflush(stderr);
        }
        watchdog_stop=TRUE;
        /* CI-only: observe the stall cutoff before discarding pending input.
         * Queue levels are observational, not an atomic three-track snapshot. */
        cutoff_snapshot("C545D_NATIVE_STALL_CUTOFF",sink,pending,src,generation,sent,last_pts,last_dur);
        fprintf(stderr,"C545D_NATIVE_TRACK_STALL,generation=%llu,mask=%u,full_mask=%u,publication=0\n",
          (unsigned long long)generation,watchdog_mask,full);fflush(stderr);
        for(guint k=0;k<3;k++)if(pending[k]){
          gst_sample_unref(pending[k]);pending[k]=NULL;discarded++;
        }
        if(hold_trial&&ownership_retry&&life->reason==C545D_E_AUDIO_OWNERSHIP_LOSS){
          guint64 levels[3];holding=clock.ready&&clock.seen==7&&!drain.bytes;
          gboolean low_entry=TRUE,one_triplet=TRUE,needs_capture=FALSE;
          if(post_reject_entry||guarded_control){
            hold_at=gst_util_get_timestamp();
            /* Admission already froze at the ownership cutoff. Send EOS
             * only for the exact accepted prefix while collecting input.
             * This is NOT bus EOS, fragment closure or permission to claim.
             * The common drain helper skips each already submitted EOS. */
            if(full_entry&&holding){
              if(life->phase!=C545D_E_DRAINING||life->generation!=generation||
                 life->eos_mask||life->output_eos||split.eos)goto done;
              for(guint k=0;k<3;k++)
                if(pending[k]||eos[k]||drain.cursor[k]!=startup[k]||
                   startup[k]!=batch.n[k]||life->accepted[k]!=sent[k])goto done;
              if(c545d_drain_finish_eos(&drain,&batch,src,pending,eos)!=C545D_DRAIN_DONE)goto done;
              fprintf(stderr,"C545D_ENTRY_OUTPUT_EOS,submitted=7,observed=0,elapsed_us=%llu,publication=0\n",
                (unsigned long long)((gst_util_get_timestamp()-hold_at)/GST_USECOND));
            }
            /* Explicit hosted coverage control only. No normal-path pacing.
             * Observe actual arrivals without pulling or modifying samples.
             * Two fixture audio intervals (80ms) bound this observation;
             * the original 240ms hold starts BEFORE it, never resets.
             * Do not wait for a full queue or expand the custody envelope. */
            guint64 initial[3]={0}, observed[3]={0};
            gint64 observation_end=g_get_monotonic_time()+80000;
            gboolean first=TRUE,covered=FALSE,outside=FALSE;
            while(holding){
              if(!retained_input_ok(ib,sink,TRUE)||retained_stop(session,stop_path)){
                holding=FALSE;break;
              }
              gboolean all=TRUE,any_two=FALSE;
              for(guint k=0;k<3;k++){
                observed[k]=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]));
                if(first)initial[k]=observed[k];
                if(!observed[k])all=FALSE;
                if(observed[k]==2)any_two=TRUE;
                if(observed[k]>2)outside=TRUE;
              }
              if(first&&full_entry&&!outside){
                first=FALSE;
                if(!barrier||!entry_barrier_wait(barrier,observation_end)){
                  holding=FALSE;break;
                }
                continue;
              }
              first=FALSE;
              covered=all&&any_two&&!outside&&(!guarded_control||observed[2]==2)&&
                (!full_entry||(observed[0]==2&&observed[1]==2&&observed[2]==2));
              if(full_entry&&gst_util_get_timestamp()-hold_at>=80*GST_MSECOND)covered=FALSE;
              if(full_entry||covered||outside||gst_util_get_timestamp()-hold_at>=80*GST_MSECOND)break;
              g_usleep(1000);
            }
            fprintf(stderr,"C545D_POST_REJECT_ENTRY_CONTROL,initial=%llu/%llu/%llu,observed=%llu/%llu/%llu,covered=%u,outside=%u,elapsed_us=%llu,publication=0\n",
              (unsigned long long)initial[0],(unsigned long long)initial[1],(unsigned long long)initial[2],
              (unsigned long long)observed[0],(unsigned long long)observed[1],(unsigned long long)observed[2],
              (guint)covered,(guint)outside,(unsigned long long)((gst_util_get_timestamp()-hold_at)/GST_USECOND));fflush(stderr);
            if(outside||(full_entry&&!covered))holding=FALSE;
          }
          for(guint k=0;k<3;k++){
            levels[k]=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]));
            if(levels[k]>1){low_entry=FALSE;needs_capture=TRUE;}
            if(!levels[k]||levels[k]>2)one_triplet=FALSE;
            if(!GST_CLOCK_TIME_IS_VALID(clock.last_ref[k])||
               !GST_CLOCK_TIME_IS_VALID(last_dur[k])||!last_dur[k]||
               last_dur[k]>=GST_CLOCK_TIME_NONE-clock.last_ref[k])holding=FALSE;
          }
          /* A lighter entry or a changed observation cannot pass the
           * full-coverage fixture. Normal capture remains unchanged. */
          if(full_entry&&(levels[0]!=2||levels[1]!=2||levels[2]!=2))holding=FALSE;
          if(!post_reject_entry&&!guarded_control)hold_at=gst_util_get_timestamp();
          /* New opt-in custody path only, not a relaxed scalar gate.
           * Use only the existing first and second triplet slots.
           * Recheck the original <=1 queue criterion after actual capture;
           * no discard, queue growth, retry, or extension of the hold. */
          gboolean capture=(post_reject_entry||natural_entry)&&needs_capture&&one_triplet&&holding;
          guint64 after[3]={0};
          if(capture){
            holding=retained_input_ok(ib,sink,TRUE)&&!retained_stop(session,stop_path);
            for(guint k=0;k<3&&holding;k++){
              prospective[k]=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
              if(!prospective[k]){holding=FALSE;break;}
              prospective_mask|=1u<<k;
              if(k==2)audio_ingress_row(audio_ingress,1,gst_sample_get_buffer(prospective[k]));
            }
            /* Move the second already-queued audio sample now, instead of
             * waiting for old EOS while another audio packet can arrive. */
            if(holding&&natural_entry&&levels[2]==2){
              if(retained_stop(session,stop_path)||gst_util_get_timestamp()-hold_at>=240*GST_MSECOND)
                holding=FALSE;
              else entry_second[2]=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[2]),0);
              if(!entry_second[2])holding=FALSE;
              else audio_ingress_row(audio_ingress,1,gst_sample_get_buffer(entry_second[2]));
            }
            /* Two queued video frames can refill to two during the
             * first proof. Own the second frame now, never wait or skip. */
            for(guint k=0;holding&&natural_entry&&k<2;k++)if(levels[k]==2){
              if(retained_stop(session,stop_path)||gst_util_get_timestamp()-hold_at>=240*GST_MSECOND)
                holding=FALSE;
              else entry_second[k]=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
              if(!entry_second[k])holding=FALSE;
            }
            for(guint k=0;k<3;k++){
              after[k]=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]));
              if(after[k]>1)holding=FALSE;
            }
            if(prospective_mask!=7||gst_util_get_timestamp()-hold_at>=240*GST_MSECOND||
               !retained_input_ok(ib,sink,TRUE)||retained_stop(session,stop_path))holding=FALSE;
          }else if(!low_entry)holding=FALSE;
          if(barrier){
            /* Snapshot before resuming producers. The later capture row
             * measures refill after source checks and still requires <=1. */
            gboolean empty=capture&&holding&&prospective_mask==7&&
              entry_second[0]&&entry_second[1]&&entry_second[2]&&
              !after[0]&&!after[1]&&!after[2];
            if(!entry_barrier_release(&barrier)||!empty)holding=FALSE;
            fprintf(stderr,"C545D_ENTRY_DRAINED,all_six=%u,empty=%u,publication=0\n",
              (guint)empty,(guint)(!after[0]&&!after[1]&&!after[2]));
          }
          if(holding&&transfer_trial){
            guint64 ends[3];
            for(guint k=0;k<3;k++)ends[k]=clock.last_ref[k]+last_dur[k];
            holding=handoff_begin(&retained_handoff,life,1,clock.generation,hold_at,240*GST_MSECOND,ends);
          }
          if(capture){
            if(holding){
              prospective_pass=retained_prospective(prospective,&retained_handoff,session,ib,sink,stop_path,
                caps,segs,&clock,last_dur,transfer_injected,attr,reject_rtp,last_committed_raw);
              if(prospective_pass&&entry_second[2]){
                FreshProof prefix={0};guint64 run=0;guint verified=0;
                prospective_pass=retained_audio_id(entry_second[2])==transfer_injected+2&&
                  start_ref(gst_sample_get_buffer(prospective[2]),&prefix.ref[2][0])==RT_OK&&
                  retained_validate(entry_second[2],2,caps,segs,&clock,last_dur[2]+80*GST_MSECOND,
                    &prefix.ref[2][1],&run,NULL)&&
                  bind_audio_span(reject_rtp,last_committed_raw[2],clock.last_ref[2],
                    prospective[2],entry_second[2],&prefix,&verified)&&verified==3;
                fprintf(stderr,"C545D_ENTRY_AUDIO_PAIR,verified=%u,pass=%u,new_admissions=0,publication=0\n",
                  verified,(guint)prospective_pass);
              }
              for(guint k=0;prospective_pass&&k<2;k++)if(entry_second[k]){
                GstBuffer *first=gst_sample_get_buffer(prospective[k]);
                guint64 step=GST_BUFFER_DURATION(first),a=0,b=0,run=0;
                prospective_pass=step<GST_CLOCK_TIME_NONE-last_dur[k]&&
                  start_ref(first,&a)==RT_OK&&
                  retained_validate(entry_second[k],k,caps,segs,&clock,last_dur[k]+step,&b,&run,NULL)&&
                  b>a&&rt_distance(b-a,step)<=START_TOL&&
                  staged_source_same(reject_video_source(&attr[k],entry_second[k]),
                                     reject_video_source(&attr[k],prospective[k]));
              }
              /* Check again after source proof, before committing to hold.
               * Unstable/non-atomic observations never override the gate. */
              for(guint k=0;k<3;k++){
                after[k]=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]));
                if(after[k]>1)prospective_pass=FALSE;
              }
              holding=prospective_pass&&gst_util_get_timestamp()-hold_at<240*GST_MSECOND;
              if(!holding)prospective_pass=FALSE;
            }
            fprintf(stderr,"%s,before=%llu/%llu/%llu,after=%llu/%llu/%llu,owned=%u,pass=%u,elapsed_us=%llu,new_admissions=0,publication=0\n",
               natural_entry?"C545D_NATURAL_ENTRY_CAPTURE":"C545D_POST_REJECT_ENTRY_CAPTURE",
              (unsigned long long)levels[0],(unsigned long long)levels[1],(unsigned long long)levels[2],
              (unsigned long long)after[0],(unsigned long long)after[1],(unsigned long long)after[2],
              prospective_mask,(guint)holding,(unsigned long long)((gst_util_get_timestamp()-hold_at)/GST_USECOND));fflush(stderr);
            if(holding){
              fprintf(stderr,"C545D_PROSPECTIVE_BEFORE_EOS,pass=1,mask=7,before_eos_observed=1,fixture_only=1,new_admissions=0,publication=0\n");fflush(stderr);
            }
          }
          fprintf(stderr,"C545D_WORKER_HOLD_ENTRY,eligible=%u,levels=%llu/%llu/%llu,publication=0\n",
            (guint)holding,(unsigned long long)levels[0],(unsigned long long)levels[1],(unsigned long long)levels[2]);fflush(stderr);
        }
        if(!holding&&gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
        if(ownership_retry&&!holding){
        fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=input_null_return,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,(unsigned long long)GetTickCount64());fflush(stderr);
        }
      }
    }
    if(watchdog_stop){
      C545dDrainResult finish=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
      if(finish!=C545D_DRAIN_DONE)goto done;
      break;
    }
    if(domain_stop){
      /* Admission is frozen. Validate the accepted prefix before closing
       * any peer; completed tracks need not wait for a blocked audio tail. */
      for(guint k=0;k<3;k++)if(startup[k]!=batch.n[k]||sent[k]>life->accepted[k]||
         life->accepted[k]-sent[k]!=startup[k]-drain.cursor[k]||drain.cursor[k]>startup[k])goto done;
      gboolean prior_eos[3]={eos[0],eos[1],eos[2]};
      C545dDrainResult finish=c545d_terminal_track_eos(&drain,&batch,src,pending,eos);
      if(finish==C545D_DRAIN_ERROR)goto done;
      if(finish==C545D_DRAIN_WAIT)for(guint k=0;k<3;k++)if(!prior_eos[k]&&eos[k]){
        progress=TRUE;
        fprintf(stderr,"C545D_RECOVERY_TERMINAL_TRACK_EOS,reason=domain,track=%u,remaining=%llu,live_admission=0,publication=0\n",
          k,(unsigned long long)drain.bytes);fflush(stderr);
      }
      if(finish==C545D_DRAIN_DONE){
        for(guint k=0;k<3;k++)if(drain.cursor[k]!=startup[k])goto done;
        fprintf(stderr,"C545D_RECOVERY_DOMAIN_DRAIN_DONE,remaining=0,live_admission=0,publication=0\n");fflush(stderr);
        break;
      }
      if(gap_stop||range_stop){
        if(progress)gap_drain_at=gst_util_get_timestamp();
        else if(gst_util_get_timestamp()-gap_drain_at>5*GST_SECOND)goto done;
        g_usleep(1000);continue;
      }
    }
    if(upstream&&!upstream_ready&&active&&!drain.bytes&&
       sent[0]>startup[0]+10&&sent[1]>startup[1]+10&&sent[2]>startup[2]+10){
      upstream_ready=TRUE;upstream_next=now+C545D_AUDIO_INPUT_SAMPLE_MS*GST_MSECOND;
      upstream_rx_report(upstream_taps,upstream_pulled,sent,full_since,pending,&upstream_history,generation,&audio_onset,"ready");
      checkpoint("upstream_observe_ready");
    }
    gboolean split_window_ready=!lead_split_delay;
    if(lead_split_delay&&!stall_injected){
      if(split.opened>2||split.closed>1){
        checkpoint("guarded_split_window_missed");goto done;
      }
      if(split.opened==2&&split.closed==1&&
         GST_CLOCK_TIME_IS_VALID(last_pts[2])&&GST_CLOCK_TIME_IS_VALID(last_dur[2])&&
         last_dur[2]&&last_dur[2]<GST_CLOCK_TIME_NONE-last_pts[2]){
        guint64 audio_end=last_pts[2]+last_dur[2];
        split_window_ready=audio_end>=split.last_close&&audio_end-split.last_close>=lead_split_delay;
      }
    }
    /* A single bounded near-first-split control: same fault, same automatic
     * split, no artificial video lead and no changed admission policy.
     * Missing the requested window is a failed fixture, not a pass. */
    if(ownership_boundary&&!stall_injected){
      split_window_ready=FALSE;
      if(active&&!drain.bytes&&GST_CLOCK_TIME_IS_VALID(last_pts[2])&&
         GST_CLOCK_TIME_IS_VALID(last_dur[2])&&last_dur[2]&&
         last_dur[2]<GST_CLOCK_TIME_NONE-last_pts[2]){
        guint64 end=last_pts[2]+last_dur[2];
        if(end>=4*GST_SECOND){checkpoint("ownership_boundary_window_missed");goto done;}
        split_window_ready=end>=3900*GST_MSECOND&&!pending[2]&&
          split.opened<=1&&!split.closed;
      }
    }
    /* Independent post-split control. The ordinary Phase 7 injection window
     * and its original two-fragment acceptance remain available unchanged. */
    /* Separate hosted transfer control, not a change to original Phase7.
     * Observe an actual ordinary split before injecting the single loss. */
    if(transfer_split&&!stall_injected&&(split.closed>1||split.opened>2)){
      checkpoint("transfer_split_window_missed");goto done;
    }
    if((after_split||transfer_split)&&!stall_injected)
      split_window_ready=split.closed==1&&split.opened==2&&
        GST_CLOCK_TIME_IS_VALID(last_pts[2])&&last_pts[2]>split.last_close;
    if(!isolated_ownership&&stall_track<3&&!stall_injected&&active&&!drain.bytes&&split_window_ready&&
       (!ownership_trial||(ownership_started&&ownership_checks&&sent[2]>ownership_sent))&&
       sent[0]>startup[0]+10&&sent[1]>startup[1]+10&&sent[2]>startup[2]+10){
      if(lead_split_delay){
        fprintf(stderr,"C545D_NATIVE_LEAD_SPLIT_WINDOW,mode=%s,opened=%u,closed=%u,close_ns=%llu,audio_end_ns=%llu,delay_ns=%llu,publication=0\n",
          lead_window,split.opened,split.closed,(unsigned long long)split.last_close,
          (unsigned long long)(last_pts[2]+last_dur[2]),(unsigned long long)lead_split_delay);fflush(stderr);
      }
      if(ownership_boundary){
        guint64 ends[3]={0};
        for(guint k=0;k<3;k++){
          if(!GST_CLOCK_TIME_IS_VALID(last_pts[k])||!GST_CLOCK_TIME_IS_VALID(last_dur[k])||
             !last_dur[k]||last_dur[k]>=GST_CLOCK_TIME_NONE-last_pts[k])goto done;
          ends[k]=last_pts[k]+last_dur[k];
        }
        fprintf(stderr,"C545D_AUDIO_OWNERSHIP_BOUNDARY_WINDOW,audio_end_ns=%llu,left_end_ns=%llu,right_end_ns=%llu,split_ns=4000000000,opened=%u,closed=%u,publication=0\n",
          (unsigned long long)ends[2],(unsigned long long)ends[0],(unsigned long long)ends[1],split.opened,split.closed);fflush(stderr);
      }
      memcpy(stall_baseline,sent,sizeof sent);
      if(short_split){
        fprintf(stderr,"C545D_PHASE7_SHORT_SPLIT_INJECTION,opened=%u,closed=%u,audio_pts_ns=%llu,audio_duration_ns=%llu,publication=0\n",
          split.opened,split.closed,(unsigned long long)last_pts[2],(unsigned long long)last_dur[2]);fflush(stderr);
      }
      stall_injected=TRUE;
      if(!g_strcmp0(g_getenv("C545D_CI_GUARDED_STALL"),"1")){
        for(guint k=0;k<3;k++){
          if(!GST_CLOCK_TIME_IS_VALID(last_pts[k])||!GST_CLOCK_TIME_IS_VALID(last_dur[k])||
             !last_dur[k]||last_dur[k]>=GST_CLOCK_TIME_NONE-last_pts[k])goto done;
          lead_guard.committed_end[k]=last_pts[k]+last_dur[k];
        }
        lead_guard.valid_mask=7;lead_guard.lead_limit=500*GST_MSECOND;
        /* Existing independent 5s watchdog is NOT suspended or extended. */
        lead_guard.wait_limit=6*GST_SECOND;lead_enabled=TRUE;
        guint64 lo=MIN(lead_guard.committed_end[0],MIN(lead_guard.committed_end[1],lead_guard.committed_end[2]));
        guint64 hi=MAX(lead_guard.committed_end[0],MAX(lead_guard.committed_end[1],lead_guard.committed_end[2]));
        lead_peak=hi-lo;
        fprintf(stderr,"C545D_NATIVE_LEAD_START,track=%u,initial_spread_ns=%llu,limit_ns=500000000,wait_ns=6000000000,publication=0\n",stall_track,(unsigned long long)lead_peak);fflush(stderr);
      }
      fprintf(stderr,"C545D_NATIVE_STALL_INJECTED,track=%u\n",stall_track);fflush(stderr);
    }
    /* A 25-block/s audio source can backlog behind two 15-fps video
     * owners. Give it at most one extra nonblocking admission per round,
     * only after the first actually advanced. All caps, reference-time,
     * queue limits, session and ownership checks still apply. */
    /* Paired fixture only. The parent maps a fixed source reference to
     * the generation-local marker using the first live source log row.
     * Finish already-owned video before pulling the selected audio; never
     * drop pending samples or wait through genuine pressure. */
    if(matched_cut&&target_path&&target_local==G_MAXUINT&&active&&!drain.bytes){
      gchar *value=NULL;gsize n=0;guint64 parsed=0;
      gboolean ok_target=g_file_get_contents(target_path,&value,&n,NULL)&&n>0&&n<=3&&
        g_ascii_string_to_unsigned(value,10,1,C545D_AUDIO_ID_LIMIT-1,&parsed,NULL);
      g_free(value);
      if(!ok_target||sent[2]>parsed){checkpoint("source_cut_not_armed");goto done;}
      target_local=(guint)parsed;
    }
    gboolean fence=target_local!=G_MAXUINT&&!stall_injected&&sent[2]==target_local;
    /* Give both video owners time to satisfy the existing peer-progress
     * condition before the fixed audio cutoff. Three fixture audio blocks
     * span more than one 15-fps frame. Do not extend the cutoff deadline. */
    gboolean approaching_fence=target_local!=G_MAXUINT&&!stall_injected&&
      sent[2]<target_local&&target_local-sent[2]<=3;
    if(fence){
      if(!fence_start)fence_start=now;
      if(now-fence_start>40*GST_MSECOND){
        fprintf(stderr,"C545D_AUDIO_SOURCE_FENCE_TIMEOUT,peer_ready=%u/%u,pending=%u/%u,full=%u/%u/%u\n",
          (guint)(sent[0]>startup[0]+10),(guint)(sent[1]>startup[1]+10),
          (guint)(pending[0]!=NULL),(guint)(pending[1]!=NULL),
          (guint)(full_since[0]!=0),(guint)(full_since[1]!=0),(guint)(full_since[2]!=0));
        checkpoint("source_cut_not_safe");goto done;
      }
    }
    /* Only this hosted handoff fixture waits for the same headroom
     * established by the isolated media probe. Keep recording every
     * qualified sample while catching up; no queue/clock/watchdog changes.
     * Readiness is sampled, not an atomic claim or a product fault rule. */
    if(hold_trial&&!stall_injected){
      gboolean low=active&&!drain.bytes&&ownership_started&&ownership_checks&&
        sent[0]>startup[0]+10&&sent[1]>startup[1]+10&&sent[2]>startup[2]+10;
      for(guint k=0;k<3;k++)if(pending[k]||full_since[k]||eos[k]||
         gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]))>1)low=FALSE;
      if(low){if(!hold_low_since)hold_low_since=now;}
      else hold_low_since=0;
      /* Fixture scheduling only: request a real positive sender SR after
       * measured headroom, not after an arbitrary source packet count.
       * The actual fault sample must still independently pass hold_ready. */
      if(forward_pending_trial&&!forward_unarmed&&!forward_arm_sent&&low&&hold_low_since&&
         now>=hold_low_since&&now-hold_low_since>=240*GST_MSECOND&&
         last_live_audio_id>=89&&last_live_audio_id<(gint)C545D_AUDIO_ID_LIMIT-1){
        gchar value[16];g_snprintf(value,sizeof value,"%d",last_live_audio_id);
        if(!forward_arm_file||!*forward_arm_file||g_file_test(forward_arm_file,G_FILE_TEST_EXISTS)||
           !g_file_set_contents_full(forward_arm_file,value,-1,G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL)){
          checkpoint("forward_sr_arm_write_failed");goto done;
        }
        forward_arm_sent=TRUE;
        fprintf(stderr,"C545D_WORKER_FORWARD_SR_ARM,id=%d,low_us=%llu,publication=0\n",
          last_live_audio_id,(unsigned long long)((now-hold_low_since)/GST_USECOND));fflush(stderr);
      }
    }
    guint64 audio_before_round=sent[2];
    guint turns=(audio_priority&&active&&!drain.bytes)?4u:3u;
    for(guint turn=0;!domain_stop&&turn<turns;turn++){
      gboolean extra_audio=turn==3;
      guint k=extra_audio?2u:turn;
      /* Re-evaluate after the ordinary audio turn. An extra turn must
       * never cross a target that was just reached in this round. */
      if(extra_audio&&!stall_injected&&sent[2]==target_local)break;
      /* A fixed source fence must not prevent the existing independent
       * peer-progress predicate from ever becoming true. Only service a
       * fresh video sample if that peer still lacks the required progress;
       * otherwise finish existing owners only. Do not pull the selected
       * audio until both original peer minima and no-pressure checks hold.
       * The original 40 ms fence deadline and injection guard still apply. */
      if(fence){
        if(k<2&&!pending[k]&&sent[k]>startup[k]+10)continue;
        if(k==2&&(sent[0]<=startup[0]+10||sent[1]<=startup[1]+10||
           pending[0]||pending[1]||full_since[0]||full_since[1]||full_since[2]))continue;
      }
      if(approaching_fence&&k==2&&
         (sent[0]<=startup[0]+10||sent[1]<=startup[1]+10))continue;
      if(extra_audio&&(sent[2]==audio_before_round||pending[2]||eos[2]))break;
      track=k;
      if(active){
        if(drain.cursor[k]!=startup[k]||eos[k])continue;
        if(stall_injected&&k==stall_track){
          /* Drain the fixture input to keep independent branches runnable.
           * Withheld samples have not entered output admission. */
          if(pending[k]){
            if(ownership_recovery&&k==2&&!g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1")){
              fprintf(stderr,"C545D_AUDIO_OWNERSHIP_INJECTED_PENDING,generation=%llu,publication=0\n",(unsigned long long)generation);
              fflush(stderr);
            }
            gst_sample_unref(pending[k]);pending[k]=NULL;
          }
          GstSample *withheld=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
          if(withheld){
            if(k==2)audio_ingress_row(audio_ingress,1,gst_sample_get_buffer(withheld));
            input_progress[k].pulled_at=now;
            input_progress[k].pulls_after_offer++;
            /* CI only: identify the deliberately withheld pull before unref.
             * Do not retain, replay, change or admit the discarded sample. */
            if(ownership_recovery&&k==2&&!g_strcmp0(g_getenv("C545D_CI_AUDIO_IDENTITY"),"1")){
              GstBuffer *b=gst_sample_get_buffer(withheld);GstMapInfo map;
              gint id=-1;
              if(b&&gst_buffer_map(b,&map,GST_MAP_READ)){
                id=c545d_audio_id_read(map.data,map.size);gst_buffer_unmap(b,&map);
              }
              fprintf(stderr,"C545D_AUDIO_OWNERSHIP_INJECTED,generation=%llu,local_id=%d,duration_ns=%llu,publication=0\n",
                (unsigned long long)generation,id,(unsigned long long)(b?GST_BUFFER_DURATION(b):GST_CLOCK_TIME_NONE));
              fflush(stderr);
            }
            gst_sample_unref(withheld);
          }
          continue;
        }
        if(!upstream&&!fault_mode&&!stop_path&&stall_track==3&&sent[k]>=startup[k]+extra[k]){
          if(gst_app_src_end_of_stream(src[k])!=GST_FLOW_OK)goto done;
          eos[k]=TRUE;progress=TRUE;continue;
        }
      }
      if(!pending[k]){
        /* Stress fixture only. Keep three or more actual queued audio rows
         * around an autonomous SR cut; no source arm or PTS modification.
         * Bound each deferral, retain ordinary peer service and watchdogs. */
        if(pre_ticket_trial&&!unpaced_capacity&&!pre_ticket_pacing_failed&&k==2&&active&&!drain.bytes&&!forward_cut&&last_live_audio_id>=79){
          guint64 level=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]));
          /* Ramp the fixture target across successive pulls instead of
           * waiting 280ms for seven rows in a single 200ms pacing window.
           * This is test scheduling only, not a capacity policy change. */
          guint target=capacity_limit_trial?4u+(guint)MIN(3,last_live_audio_id-79):(capacity_reject_trial?3u:4u);
          if(level<target){
            guint64 tick=gst_util_get_timestamp();
            if(!pre_ticket_wait)pre_ticket_wait=tick;
            if(tick-pre_ticket_wait>=200*GST_MSECOND){
              fprintf(stderr,"C545D_FORWARD_PRETICKET_PACING_TIMEOUT,level=%llu,publication=0\n",(unsigned long long)level);fflush(stderr);
              /* Do not abandon accepted output on fixture timeout.
               * Resume ordinary service; the requested coverage has failed. */
              pre_ticket_pacing_failed=TRUE;
            }else continue;
          }
        }
        gboolean audio_waiting=audio_priority&&!approaching_fence&&active&&!drain.bytes&&k<2&&!pending[2]&&!full_since[2]&&
          gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[2]))>0;
        /* During hosted live catchup do not spend 5ms per empty track
         * blocking the single owner. Keep pending/admission accounting,
         * existing per-track backpressure and no-progress watchdog. */
        sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),
          (extra_audio||audio_waiting||(hold_trial&&active&&!drain.bytes&&!stall_injected))?0:5*GST_MSECOND);
        if(!sample)continue;
        if(k==2){pre_ticket_wait=0;audio_ingress_row(audio_ingress,1,gst_sample_get_buffer(sample));}
        if(upstream)c545d_rx_count_add(&upstream_pulled[k],1);
        if(startup_manager_required&&!active)c545d_rx_count_add(&startup_absence.pulled[k],1);
        GstBuffer *b=gst_sample_get_buffer(sample);GstCaps *cap=gst_sample_get_caps(sample);
        const GstSegment *seg=gst_sample_get_segment(sample);
        if(!b||!seg||!check_caps(cap,k)||(caps[k]&&!gst_caps_is_equal(caps[k],cap))||
           (have[k]&&!same_segment(&segs[k],seg))){stage=3;reason=RT_SEGMENT;goto done;}
        if(!caps[k])caps[k]=gst_caps_ref(cap);
        if(audio_restored&&k==2&&!have[k]){
        fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=first_validated_audio_pull,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,(unsigned long long)GetTickCount64());fflush(stderr);
        }
        if(!have[k]){segs[k]=*seg;have[k]=TRUE;}
        if(!gate_started){first=gst_util_get_timestamp();start_init(&gate,1,first);gate_started=TRUE;}
        last_sample[k]=gst_util_get_timestamp();
        input_progress[k].pulled_at=now;
        input_progress[k].pulls_after_offer++;
        observe(&a[k],b,last_sample[k]-first);
        pending[k]=sample;sample=NULL;
        /* Inject exactly one validated audio pull, not a pending video or
         * audio backlog. Keep existing acceptance/retry/terminal predicates.
         * If the window never occurs the existing fixture deadline fails. */
        if(isolated_ownership&&k==2&&!stall_injected&&active&&!drain.bytes&&split_window_ready&&
           ownership_started&&ownership_checks&&sent[2]>ownership_sent&&
           sent[0]>startup[0]+10&&sent[1]>startup[1]+10&&sent[2]>startup[2]+10&&
           !pending[0]&&!pending[1]&&!full_since[0]&&!full_since[1]&&!full_since[2]&&
           !eos[0]&&!eos[1]&&!eos[2]&&!c545d_session_stopped(session)&&
           g_strcmp0(g_getenv("C545D_CI_GUARDED_STALL"),"1")){
          GstMapInfo map;gint id=-1;
          if(gst_buffer_map(b,&map,GST_MAP_READ)){
            id=c545d_audio_id_read(map.data,map.size);gst_buffer_unmap(b,&map);
          }
          if(id<0||GST_BUFFER_DURATION(b)!=40*GST_MSECOND)goto done;
          gboolean hold_ready=!hold_trial;
          guint64 low_us=0,levels[3]={0};
          if(hold_trial){
            guint64 observed=gst_util_get_timestamp();
            if(hold_low_since&&observed>=hold_low_since)
              low_us=(observed-hold_low_since)/GST_USECOND;
            hold_ready=low_us>=240000;
            for(guint z=0;z<3;z++){
              levels[z]=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[z]));
              if(levels[z]>1)hold_ready=FALSE;
            }
            /* Negative fixture only: leave one audio arrival of headroom
             * between selecting the injection and actual hold entry.
             * Otherwise admit normally. Never relax the live entry gate. */
            if(levels[2]&&(!g_strcmp0(g_getenv("C545D_CI_POST_REJECT_NEGATIVE"),"1")||
               !g_strcmp0(g_getenv("C545D_CI_BIND_SOURCE"),"1")))
              hold_ready=FALSE;
          }
          /* Select actual shortened reference interval for this trial only;
           * retain every original headroom/readiness check and no shadow. */
          gboolean source_step_ready=TRUE;
          if(source_sr_trial){
            GstBuffer *normal=NULL;guint64 ref=GST_CLOCK_TIME_NONE;
            RtResult rc=normalize_raw(&segs[k],b,&normal);
            if(rc==RT_OK)rc=start_ref(normal,&ref);
            gst_clear_buffer(&normal);
            /* Sender counter is a packet COUNT, fixture audio ID is zero-based.
             * First shifted SR at count90 can already apply to ID89.
             * Only the isolated unarmed capacity test uses that lower bound;
             * actual reference/source/ownership proof remains mandatory. */
            source_step_ready=id>=(pre_ticket_trial?89:90)&&rc==RT_OK&&GST_CLOCK_TIME_IS_VALID(ref)&&
              GST_CLOCK_TIME_IS_VALID(clock.last_ref[2])&&ref>clock.last_ref[2]&&
              (forward_pending_trial?ref-clock.last_ref[2]>45*GST_MSECOND:
                ref-clock.last_ref[2]<35*GST_MSECOND);
            if(source_step_ready)fprintf(stderr,"C545D_WORKER_SR_STEP_CANDIDATE,id=%d,old_ref=%llu,cut_ref=%llu,ready=%u,publication=0\n",
              id,(unsigned long long)clock.last_ref[2],(unsigned long long)ref,(guint)hold_ready);
            if(source_step_ready&&forward_unarmed){
              fprintf(stderr,"C545D_WORKER_FORWARD_UNARMED_HEADROOM,id=%d,low_us=%llu,levels=%llu/%llu/%llu,ready=%u,publication=0\n",
                id,(unsigned long long)low_us,(unsigned long long)levels[0],(unsigned long long)levels[1],
                (unsigned long long)levels[2],(guint)hold_ready);fflush(stderr);
            }
          }
          /* A separate bounded experimental drain candidate, NOT a change
           * to the ordinary readiness rule. The new epoch still requires
           * original pending-source proof and actual clean closure. */
          gboolean capacity_ready=pre_ticket_trial&&source_step_ready&&!hold_ready&&
            levels[0]<=1&&levels[1]<=1&&levels[2]>=2&&levels[2]<=5;
          gboolean capacity_output_full=FALSE;
          if(capacity_ready||(unpaced_capacity&&source_step_ready&&!hold_ready))for(guint z=0;z<3;z++)
            if(gst_app_src_get_current_level_buffers(src[z])>=limits[z]||
               gst_app_src_get_current_level_bytes(src[z])>=bytes[z])capacity_output_full=TRUE;
          if(capacity_output_full)capacity_ready=FALSE;
          if(unpaced_capacity&&source_step_ready) {
            fprintf(stderr,"C545D_FORWARD_UNPACED_DECISION,id=%d,low_us=%llu,levels=%llu/%llu/%llu,ready=%u,capacity=%u,output_full=%u,pacing=0,publication=0\n",
              id,(unsigned long long)low_us,(unsigned long long)levels[0],(unsigned long long)levels[1],
              (unsigned long long)levels[2],(guint)hold_ready,(guint)capacity_ready,(guint)capacity_output_full);fflush(stderr);
          }
          if(pre_ticket_trial&&source_step_ready&&!hold_ready&&!capacity_ready){
            /* Outside the proven envelope: terminal pressure refusal,
             * not source-domain failure or transport retry. No ticket. */
            if(!c545d_epoch_request(life,C545D_E_STALL))goto done;
            memcpy(capacity_prefix,life->accepted,sizeof capacity_prefix);
            capacity_declined=TRUE;
            gst_sample_unref(pending[k]);pending[k]=NULL;
            fprintf(stderr,"C545D_FORWARD_CAPACITY_LIMIT_DECLINE,id=%d,levels=%llu/%llu/%llu,old_audio=%llu,pending_released=1,ticket=0,publication=0\n",
              id,(unsigned long long)levels[0],(unsigned long long)levels[1],(unsigned long long)levels[2],(unsigned long long)sent[2]);fflush(stderr);
            break;
          }
          gboolean cut_ready=source_step_ready&&(!matched_cut||(target_path?(fence&&id==(gint)target_local):id>=(pre_ticket_trial?89:90)));
          if(full_entry&&hold_ready&&cut_ready){
            /* Keep serving ordinary samples until an empty starting point.
             * A missed single prime disarms injection, never retry it. */
            if(prime_attempted||levels[0]||levels[1]||levels[2])hold_ready=FALSE;
            else{
              prime_attempted=TRUE;
              guint64 primed[3];
              barrier=entry_barrier_arm(sink);
              hold_ready=entry_barrier_prime(barrier,primed)&&
                retained_input_ok(ib,sink,TRUE)&&!retained_stop(session,stop_path);
              if(!hold_ready)entry_barrier_release(&barrier);
            }
          }
          if((hold_ready||capacity_ready)&&cut_ready){
            if(hold_trial&&hold_ready){
              fprintf(stderr,"C545D_WORKER_HOLD_READY,old_audio=%llu,levels=%llu/%llu/%llu,low_us=%llu,publication=0\n",
                (unsigned long long)sent[2],(unsigned long long)levels[0],(unsigned long long)levels[1],
                (unsigned long long)levels[2],(unsigned long long)low_us);fflush(stderr);
            }
            if(fence)fprintf(stderr,"C545D_AUDIO_SOURCE_FENCE,local=%d,owner_wait_us=%llu\n",id,
              (unsigned long long)((gst_util_get_timestamp()-fence_start)/GST_USECOND));
            if(transfer_split){
              if(split.opened!=2||split.closed!=1||!GST_CLOCK_TIME_IS_VALID(last_pts[2])||
                 last_pts[2]<=split.last_close)goto done;
              fprintf(stderr,"C545D_WORKER_TRANSFER_SPLIT_WINDOW,opened=2,closed=1,old_audio=%llu,close_ns=%llu,last_audio_pts_ns=%llu,publication=0\n",
                (unsigned long long)sent[2],(unsigned long long)split.last_close,
                (unsigned long long)last_pts[2]);fflush(stderr);
            }
            transfer_injected=id;
            if(forward_pending_trial){
              /* Preserve the actual just-pulled sample. Do not manufacture an
               * ownership deficit, increment the admitted count, or request
               * a generic domain/transport retry. */
              guint64 ends[3],ref=0,run=0;gboolean cadence_only=FALSE;
              hold_at=gst_util_get_timestamp();
              if((!forward_unarmed&&!forward_arm_sent)||!early_sr_window||prospective_trial||last_live_audio_id<0||
                 id!=last_live_audio_id+1||last_dur[2]!=40*GST_MSECOND||
                 clock.seen!=7||!clock.ready||drain.bytes||!retained_input_ok(ib,sink,TRUE))goto done;
              for(guint z=0;z<3;z++){
                if(!GST_CLOCK_TIME_IS_VALID(clock.last_ref[z])||
                   !GST_CLOCK_TIME_IS_VALID(last_dur[z])||!last_dur[z]||
                   last_dur[z]>=GST_CLOCK_TIME_NONE-clock.last_ref[z])goto done;
                ends[z]=clock.last_ref[z]+last_dur[z];
              }
              if(retained_validate(pending[k],k,caps,segs,&clock,last_dur[k],&ref,&run,&cadence_only)||
                 !cadence_only||ref<=ends[k])goto done;
              RejectSource old_key=reject_rtp_key(reject_rtp,last_committed_raw[2],clock.last_ref[2]);
              RejectSource new_key=reject_rtp_held(reject_rtp,pending[k]);
              gboolean same=old_key.valid&&new_key.valid&&old_key.session==1&&
                old_key.session==new_key.session&&old_key.ssrc==new_key.ssrc&&
                old_key.rate==8000&&old_key.rate==new_key.rate;
              PendingForwardProof proof={0};
              proof.last_audio_id=(guint64)last_live_audio_id;proof.pending_id=(guint64)id;
              proof.pending_ref=ref;proof.pending_duration=GST_BUFFER_DURATION(b);
              proof.owned_unadmitted=TRUE;proof.exact_source=same;
              /* Same hosted fixture domain, not camera-clock proof. */
              proof.domain_verified=same;proof.fixture_only=TRUE;
              g_mutex_lock(&session->lock);
              gboolean armed=session->state==C545D_SESSION_GRAPH_OWNED&&!session->stopped&&
                pending_forward_begin(&forward_ticket,life,1,clock.generation,hold_at,240*GST_MSECOND,ends,&proof);
              g_mutex_unlock(&session->lock);
              if(!armed)goto done;
              early_first[2]=pending[k];pending[k]=NULL;early_mask|=4;
              forward_cut=TRUE;holding=TRUE;
              if(capacity_ready){
                /* The ticket only freezes the old epoch, not grants new
                 * ownership. Immediately move the sampled backlog into the
                 * existing proof/FIFO slots under the SAME hold deadline. */
                guint captured=0;RtClock check=clock;
                check.last_ref[2]=ref;check.last_run[2]=run;
                fprintf(stderr,"C545D_FORWARD_CAPACITY_ENTRY,old_audio=%llu,levels=%llu/%llu/%llu,low_us=%llu,capacity=8,publication=0\n",
                  (unsigned long long)sent[2],(unsigned long long)levels[0],(unsigned long long)levels[1],(unsigned long long)levels[2],(unsigned long long)low_us);fflush(stderr);
                for(guint i=0;i<levels[2];i++){
                  if(gst_util_get_timestamp()-hold_at>=240*GST_MSECOND||
                     retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE)){hold_reject=7;break;}
                  GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[2]),0);
                  if(!s){hold_reject=7;break;}
                  GstBuffer *raw=gst_sample_get_buffer(s);
                  audio_ingress_row(audio_ingress,1,raw);
                  guint64 next_ref=0,next_run=0;
                  RejectSource key=reject_rtp_held(reject_rtp,s);
                  if(!raw||gst_buffer_get_size(raw)!=640||
                     !retained_validate(s,2,caps,segs,&check,40*GST_MSECOND,&next_ref,&next_run,NULL)||
                     next_ref-check.last_ref[2]<40*GST_MSECOND||
                     retained_audio_id(s)!=id+(gint)i+1){
                    gst_sample_unref(s);hold_reject=7;break;
                  }
                  if(!staged_source_same(key,new_key)){
                    gst_sample_unref(s);hold_reject=7;break;
                  }
                  if(!early_second[2]){early_second[2]=s;early_second_mask|=4;}
                  else if(!retained_audio_append(&forward_extra,&s)){
                    gst_sample_unref(s);hold_reject=7;break;
                  }
                  check.last_ref[2]=next_ref;check.last_run[2]=next_run;captured++;
                  /* Negative recheck only, immediately after the first extra
                   * enters the FIFO. No third subsequent arrival required.
                   * Borrow the actual owned sample; never unref it here. */
                  if(capacity_reject_trial&&captured==2&&forward_extra.n==1){
                    GstSample *head=retained_audio_head(&forward_extra);
                    RejectSource actual=reject_rtp_held(reject_rtp,head);
                    if(!head||retained_audio_id(head)!=id+2||
                       !staged_source_same(actual,new_key)){hold_reject=7;break;}
                    RejectSource proposed=actual;proposed.valid=FALSE;
                    if(!staged_source_same(proposed,new_key)){
                      capacity_reject_injected=TRUE;hold_reject=7;
                      fprintf(stderr,"C545D_FORWARD_CAPACITY_NEGATIVE_RECHECK,id=%d,actual_source_valid=1,proposed_source_valid=0,captured=%u,extra=%u,media_unchanged=1,publication=0\n",
                        retained_audio_id(head),captured,forward_extra.n);fflush(stderr);
                      break;
                    }
                  }
                }
                if(captured!=levels[2]||gst_util_get_timestamp()-hold_at>=240*GST_MSECOND||
                   retained_stop(session,stop_path)||!retained_input_ok(ib,sink,TRUE))hold_reject=7;
                fprintf(stderr,"C545D_FORWARD_CAPACITY_CAPTURE,expected=%llu,captured=%u,extra=%u,pass=%u,elapsed_us=%llu,publication=0\n",
                  (unsigned long long)levels[2],captured,forward_extra.n,(guint)!hold_reject,
                  (unsigned long long)((gst_util_get_timestamp()-hold_at)/GST_USECOND));fflush(stderr);
                /* No fallback into another owner after a failed staged
                 * capture: drain the accepted prefix using existing EOS. */
                if(hold_reject){
                  holding=FALSE;
                  /* Revoke even the unused ticket; never let a failed
                   * staged capture be reused for a later ownership claim. */
                  forward_ticket.hold.armed=FALSE;forward_ticket.hold.consumed=TRUE;
                }
              }
              fprintf(stderr,"C545D_WORKER_FORWARD_PENDING,id=%d,previous=%d,ref_ns=%llu,old_end_ns=%llu,held=1,admitted=0,discarded=0,publication=0\n",
                id,last_live_audio_id,(unsigned long long)ref,(unsigned long long)ends[2]);
              fprintf(stderr,"C545D_WORKER_HOLD_ENTRY,eligible=1,levels=%llu/%llu/%llu,publication=0\n",
                (unsigned long long)levels[0],(unsigned long long)levels[1],(unsigned long long)levels[2]);fflush(stderr);
              break;
            }
            memcpy(stall_baseline,sent,sizeof sent);stall_injected=TRUE;
            fprintf(stderr,"C545D_NATIVE_STALL_INJECTED,track=2\n");
            fprintf(stderr,"C545D_AUDIO_ISOLATED_WINDOW,generation=%llu,video_pending=0,audio_previous_pending=0,full_since=0,local_id=%d,duration_ns=40000000,publication=0\n",
              (unsigned long long)generation,id);
            fprintf(stderr,"C545D_AUDIO_OWNERSHIP_INJECTED,generation=%llu,local_id=%d,duration_ns=40000000,publication=0\n",
              (unsigned long long)generation,id);fflush(stderr);
            gst_sample_unref(pending[k]);pending[k]=NULL;
            break;
          }
        }
      }
      if(fence&&k==2){checkpoint("source_cut_identity_or_ownership");goto done;}
      GstBuffer *b=gst_sample_get_buffer(pending[k]);
      if(!active){
        stage=3;reason=normalize_raw(&segs[k],b,&normalized);
        if(reason!=RT_OK)goto done;
        guint64 add_now=gst_util_get_timestamp();
        reason=start_add(&gate,k,1,add_now,&zero,normalized);
        if(k==2&&reason==RT_GAP){
          const StartRow *previous=gate.n[k]?&gate.rows[k][gate.n[k]-1]:NULL;
          guint64 run=GST_BUFFER_PTS(normalized);
          guint64 previous_run=previous?previous->run:GST_CLOCK_TIME_NONE;
          guint64 previous_duration=previous?previous->duration:GST_CLOCK_TIME_NONE;
          guint64 delta=previous&&run>previous_run?run-previous_run:0;
          guint64 distance=previous&&run>previous_run?rt_distance(delta,previous_duration):GST_CLOCK_TIME_NONE;
          fprintf(stderr,"C545D_AUDIO_STARTUP_GAP,generation=%llu,rows=%u,within_time=%u,age_ns=%llu,prior_run_ns=%llu,prior_duration_ns=%llu,current_run_ns=%llu,current_duration_ns=%llu,delta_ns=%llu,distance_ns=%llu,tolerance_ns=%llu,nonincreasing=%u,publication=0\n",
            (unsigned long long)generation,gate.n[k],(guint)start_time_ok(&gate,add_now),
            (unsigned long long)(add_now>=gate.started?add_now-gate.started:GST_CLOCK_TIME_NONE),
            (unsigned long long)previous_run,(unsigned long long)previous_duration,
            (unsigned long long)run,(unsigned long long)GST_BUFFER_DURATION(normalized),
            (unsigned long long)delta,(unsigned long long)distance,(unsigned long long)START_TOL,
            (guint)(previous&&run<=previous_run));fflush(stderr);
        }
        /* A guarded transfer may fail before startup activation. Record the
         * actual terminal capacity predicate and already-owned anchor census;
         * do not alter startup limits, consume samples or retry admission. */
        if(hold_close_timing&&reason==RT_RANGE){
          guint anchors[3]={0};
          for(guint j=0;j<3;j++)
            for(guint i=0;i<gate.n[j];i++)
              if(GST_CLOCK_TIME_IS_VALID(gate.rows[j][i].ref))anchors[j]++;
          guint64 dur=GST_BUFFER_DURATION(normalized),size=gst_buffer_get_size(normalized);
          fprintf(stderr,"C545D_GUARDED_STARTUP_RANGE,track=%u,rows=%u/%u/%u,anchors=%u/%u/%u,media_ns=%llu/%llu/%llu,age_ns=%llu,next_ns=%llu,bytes=%llu,next_bytes=%llu,row_limit=%u,time_limit=%u,byte_limit=%u,publication=0\n",
            k,gate.n[0],gate.n[1],gate.n[2],anchors[0],anchors[1],anchors[2],
            (unsigned long long)gate.duration[0],(unsigned long long)gate.duration[1],(unsigned long long)gate.duration[2],
            (unsigned long long)(add_now>=gate.started?add_now-gate.started:GST_CLOCK_TIME_NONE),
            (unsigned long long)dur,(unsigned long long)gate.bytes,(unsigned long long)size,
            (guint)(gate.n[k]>=START_ROWS),(guint)(dur>START_TIME-gate.duration[k]),(guint)(size>START_BYTES-gate.bytes));fflush(stderr);
        }
        if(startup_manager_required&&reason==RT_RANGE){
          guint64 dur=GST_BUFFER_DURATION(normalized),size=gst_buffer_get_size(normalized);
          fprintf(stderr,"C545D_STARTUP_RANGE_BOUND,generation=%llu,track=%u,rows=%u,media_ns=%llu,next_ns=%llu,bytes=%llu,next_bytes=%llu,row_limit=%u,time_limit=%u,byte_limit=%u,publication=0\n",
            (unsigned long long)generation,k,gate.n[k],(unsigned long long)gate.duration[k],
            (unsigned long long)dur,(unsigned long long)gate.bytes,(unsigned long long)size,
            (guint)(gate.n[k]>=START_ROWS),(guint)(dur>START_TIME-gate.duration[k]),
            (guint)(size>START_BYTES-gate.bytes));fflush(stderr);
        }
        if(startup_reject_trace&&reason==RT_GAP){
          startup_reject.captured=TRUE;startup_reject.track=k;
          startup_reject.initial=reason;startup_reject.rows=gate.n[k];
          startup_reject.within_time=start_time_ok(&gate,add_now);
          startup_reject.age=add_now>=gate.started?add_now-gate.started:GST_CLOCK_TIME_NONE;
          startup_reject.checked=FALSE;startup_reject.checked_within_time=FALSE;
          startup_reject.checked_age=GST_CLOCK_TIME_NONE;
          startup_reject.prior_valid=FALSE;startup_reject.cur_valid=FALSE;
          startup_reject.prior_id=0;startup_reject.cur_id=0;
          startup_reject.proof=FALSE;startup_reject.oracle=FALSE;
          startup_reject.previous_run=gate.n[k]?gate.rows[k][gate.n[k]-1].run:GST_CLOCK_TIME_NONE;
          startup_reject.previous_duration=gate.n[k]?gate.rows[k][gate.n[k]-1].duration:GST_CLOCK_TIME_NONE;
          startup_reject.current_run=GST_BUFFER_PTS(normalized);
        }
        if(k<2){
          Decoded cur={GST_BUFFER_PTS(b),GST_BUFFER_DURATION(b),0,FALSE};
          cur.valid=barcode(pending[k],k,&cur.id);
          if(reason==RT_GAP&&prior[k]){
            attempted[k]++;
            gboolean evidence=au_prove(&tr[k],&au[k],prev[k].pts,cur.pts,prev[k].dur);
            gboolean oracle=prev[k].valid&&cur.valid&&cur.id==prev[k].id+1;
            if(evidence!=oracle)disagree[k]++;
            if(startup_reject_trace&&startup_reject.captured){
              startup_reject.prior_valid=prev[k].valid;startup_reject.cur_valid=cur.valid;
              startup_reject.prior_id=prev[k].id;startup_reject.cur_id=cur.id;
              startup_reject.proof=evidence;startup_reject.oracle=oracle;
            }
            if(evidence){
              guint64 checked_now=gst_util_get_timestamp();
              reason=start_add_checked(&gate,k,1,checked_now,&zero,normalized,TRUE);
              if(startup_reject_trace&&startup_reject.captured){
                startup_reject.checked=TRUE;
                startup_reject.checked_within_time=start_time_ok(&gate,checked_now);
                startup_reject.checked_age=checked_now>=gate.started?checked_now-gate.started:GST_CLOCK_TIME_NONE;
              }
              if(reason==RT_OK)proven[k]++;
            }
          }
          if(reason==RT_OK){prev[k]=cur;prior[k]=TRUE;}
        }
        if(startup_reject_trace&&startup_reject.captured){
          startup_reject.final=reason;
          /* A corrected initial gap is not a rejected startup. */
          if(reason==RT_OK)startup_reject.captured=FALSE;
        }
        gst_clear_buffer(&normalized);
        if(reason!=RT_OK)goto done;
      }else{
        if(sent[k]==G_MAXUINT64||life->accepted[k]==G_MAXUINT64)goto done;
        if(c545d_session_stopped(session))break;
        stage=6;RtResult why;GstFlowReturn flow;
        gboolean backlog_boundary=domain_backlog_trial&&drain.bytes&&
          drain.cursor[0]==startup[0]&&drain.cursor[1]==startup[1]&&drain.cursor[2]<startup[2];
        gboolean ordinary_boundary=!drain.bytes&&sent[0]>startup[0]+10&&
          sent[1]>startup[1]+10&&sent[2]>startup[2]+10;
        if(domain_trial&&!domain_injected&&k==0&&(backlog_boundary||ordinary_boundary)){
          NtpAudit audit;
          if(audit_ntp(b,&audit)!=RT_OK)goto done;
          if(audit.count){
            if(stop_phase==CLOCK_RANGE){
              /* Prove the unmodified sample can map using a private clock
               * copy, without enqueue or change to live state. */
              RtClock trial=clock;GstBuffer *normal=NULL,*mapped=NULL;GstSegment zero_seg;
              gst_segment_init(&zero_seg,GST_FORMAT_TIME);
              RtResult original=normalize_raw(&segs[k],b,&normal);
              if(original==RT_OK)original=rt_buffer(&trial,k,1,&zero_seg,normal,&mapped);
              gboolean original_ok=original==RT_OK&&mapped&&GST_BUFFER_PTS(mapped)>=drain.origin;
              gst_clear_buffer(&normal);gst_clear_buffer(&mapped);
              if(!original_ok)goto done;
            }
            GstSample *injected=domain_conflict_sample(pending[k],stop_phase);
            if(!injected)goto done;
            domain_before=clock;
            memcpy(domain_sent,sent,sizeof domain_sent);
            memcpy(domain_accepted,life->accepted,sizeof domain_accepted);
            if(domain_backlog_trial){
              for(guint j=0;j<3;j++){
                if(drain.cursor[j]>startup[j]||sent[j]>life->accepted[j]||
                   life->accepted[j]-sent[j]!=startup[j]-drain.cursor[j]){gst_sample_unref(injected);goto done;}
                domain_remaining[j]=startup[j]-drain.cursor[j];
              }
              domain_backlog_covered=backlog_boundary;
              fprintf(stderr,"C545D_DOMAIN_BACKLOG_BOUNDARY,covered=%u,remaining=%u/%u/%u,publication=0\n",
                (guint)domain_backlog_covered,domain_remaining[0],domain_remaining[1],domain_remaining[2]);fflush(stderr);
            }
            gst_sample_unref(pending[k]);pending[k]=injected;
            b=gst_sample_get_buffer(pending[k]);domain_injected=TRUE;
            fprintf(stderr,"C545D_DOMAIN_CONFLICT_INJECTED,track=0,variant=%s,publication=0\n",
              stop_phase==DOMAIN_CONFLICT?"timestamp":stop_phase==DOMAIN_DURATION?"duration":stop_phase==CLOCK_GAP?"gap":stop_phase==CLOCK_RANGE?"range":"caps");fflush(stderr);
          }
        }
        input_progress[k].offered_at=now;
        input_progress[k].pulls_after_offer=0;
        C545dRtAdmission ar=lead_enabled?
          c545d_retime_admit_guarded(&clock,k,1,&segs[k],b,drain.origin,src[k],limits[k],bytes[k],&why,&flow,
              &lead_guard,lead_since[k]!=0,lead_since[k],now):
          c545d_retime_admit(&clock,k,1,&segs[k],b,drain.origin,src[k],limits[k],bytes[k],&why,&flow);
        reason=why;
        if(lead_enabled&&(ar==C545D_RT_DEFER||ar==C545D_RT_WAIT_EXPIRED)){
          full_since[k]=0;
          if(!lead_since[k])lead_since[k]=now;
          if(lead_deferrals[k]==G_MAXUINT64)goto done;
          lead_deferrals[k]++;
          if(ar==C545D_RT_WAIT_EXPIRED){lead_expired=TRUE;break;}
          continue; /* retain the same single pending sample; no clock commit */
        }
        if(lead_enabled)lead_since[k]=0;
        if(domain_trial&&domain_injected&&
           (ar!=C545D_RT_REJECT||why!=(stop_phase==CLOCK_GAP?RT_GAP:stop_phase==CLOCK_RANGE?RT_RANGE:RT_DOMAIN)||!domain_clock_same(&clock,&domain_before)||
            memcmp(sent,domain_sent,sizeof domain_sent)||
            memcmp(life->accepted,domain_accepted,sizeof domain_accepted)))goto done;
        if(ar==C545D_RT_FULL){
          if(k==2)audio_full_attempts++;
          if(!full_since[k])full_since[k]=now;
          if(drain.bytes&&now-full_since[k]>3*GST_SECOND)goto done;
          continue;
        }
        if(ar!=C545D_RT_PUSHED){
          if(ar!=C545D_RT_REJECT||(why!=RT_DOMAIN&&why!=RT_GAP&&why!=RT_RANGE))goto done;
          NtpAudit n;
          if(why==RT_GAP){
            if(audit_ntp(b,&n)!=RT_OK||!n.count||!active||!drain.initialized)goto done;
            gap_stop=TRUE;gap_drain_at=gst_util_get_timestamp();
            cutoff_snapshot("C545D_NATIVE_CLOCK_GAP_CUTOFF",sink,pending,src,generation,sent,last_pts,last_dur);
            fprintf(stderr,"C545D_NATIVE_CLOCK_GAP_REJECT,generation=%llu,track=%u,reason=%u,publication=0\n",
              (unsigned long long)generation,k,(guint)why);fflush(stderr);
          }else if(why==RT_RANGE){
            /* Mapping was rejected before enqueue. Preserve only the
             * already admitted prefix through bounded EOS, without retry. */
            if(!active||!drain.initialized)goto done;
            range_stop=TRUE;gap_drain_at=gst_util_get_timestamp();
            cutoff_snapshot("C545D_NATIVE_CLOCK_RANGE_CUTOFF",sink,pending,src,generation,sent,last_pts,last_dur);
            fprintf(stderr,"C545D_NATIVE_CLOCK_RANGE_REJECT,generation=%llu,track=%u,reason=%u,publication=0\n",
              (unsigned long long)generation,k,(guint)why);fflush(stderr);
          }else{
            if(audit_ntp(b,&n)!=RT_DOMAIN)goto done;
            report_meta(b,k,4,a[k].seen,&n);
          }
          domain_stop=TRUE;domain_track=k;
          if(!c545d_epoch_request(life,C545D_E_DOMAIN))goto done;
          checkpoint("domain_stop_admission");
          fprintf(stderr,"C545D_RECOVERY_DOMAIN_DRAIN_BEGIN,track=%u,remaining_bytes=%llu,publication=0\n",k,(unsigned long long)drain.bytes);fflush(stderr);
          for(guint j=0;j<3;j++){
            if(pending[j]){gst_sample_unref(pending[j]);pending[j]=NULL;discarded++;}
          }
          if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
          progress=TRUE;
          break;
        }
        if(!c545d_epoch_accept(life,generation,k))goto done;
        /* clock commits only after successful enqueue; duration is taken
         * from the borrowed input, not a transferred buffer reference. */
        last_pts[k]=clock.last_run[k]>=drain.origin?clock.last_run[k]-drain.origin:GST_CLOCK_TIME_NONE;
        last_dur[k]=GST_BUFFER_DURATION(b);
        if(trace_rejection)last_committed_raw[k]=GST_BUFFER_PTS(b);
        if(lead_enabled){
          if(!GST_CLOCK_TIME_IS_VALID(last_pts[k])||!GST_CLOCK_TIME_IS_VALID(last_dur[k])||
             last_dur[k]>=GST_CLOCK_TIME_NONE-last_pts[k]||
             lead_guard.committed_end[k]!=last_pts[k]+last_dur[k])goto done;
          guint64 lo=MIN(lead_guard.committed_end[0],MIN(lead_guard.committed_end[1],lead_guard.committed_end[2]));
          guint64 hi=MAX(lead_guard.committed_end[0],MAX(lead_guard.committed_end[1],lead_guard.committed_end[2]));
          lead_peak=MAX(lead_peak,hi-lo);
        }
        if(k==2){
          gsize n=gst_buffer_get_size(b);
          if(!n||(n%2))audio_size_invalid++;
          else audio_live_samples+=n/2;
          if(forward_pending_trial)last_live_audio_id=retained_audio_id(pending[k]);
          audio_identity_admitted(b,generation,sent[k],1,last_pts[k],last_dur[k]);
        }else video_identity_admitted(b,caps[k],k,generation,sent[k],1,last_pts[k]);
        if(healthy_fresh_enabled&&!healthy_fresh_done&&!stall_injected&&!drain.bytes&&sent[k]>startup[k]+2)
          healthy_fresh_observe(&healthy_fresh_gate,&healthy_fresh_done,generation,k,b,&segs[k]);
        full_since[k]=0;sent[k]++;
        if(extra_audio)extra_audio_sent++;
      }
      gst_sample_unref(pending[k]);pending[k]=NULL;progress=TRUE;
    }
    if(forward_cut||capacity_declined){
      C545dDrainResult finish=c545d_drain_finish_eos(&drain,&batch,src,pending,eos);
      if(finish!=C545D_DRAIN_DONE)goto done;
      break;
    }
    if(!active&&gate_started){
      if(startup_manager&&!startup_manager_proof.valid&&now>=startup_manager_next){
        C545dStartupManagerSample v=c545d_manager_sample(startup_manager);
        startup_manager_last=v;startup_manager_samples++;
        startup_manager_errors|=v.diagnostic;if(v.valid)startup_manager_valid_samples++;
        if(v.valid&&v.video_packets&&v.audio_packets&&gate.n[0]&&gate.n[2])startup_manager_proof=v;
        startup_manager_next=now+C545D_AUDIO_INPUT_SAMPLE_MS*GST_MSECOND;
      }
      stage=4;track=3;
      guint64 observe_now=gst_util_get_timestamp();
      guint64 origin=(startup_retry||stop_phase==STOP_BEFORE_SPLIT)?input_play_at:gate.started;
      gboolean expired=GST_CLOCK_TIME_IS_VALID(origin)&&GST_CLOCK_TIME_IS_VALID(observe_now)&&
        observe_now>=origin&&observe_now-origin>=START_TIME;
      if(startup_manager_required&&((expired&&!startup_absence.deadline_seen)||observe_now>=startup_absence.next)){
        startup_absence_observe(&startup_absence,startup_manager,upstream_taps,sink,pending,life,expired,!started_output);
        startup_absence.next=observe_now+C545D_AUDIO_INPUT_SAMPLE_MS*GST_MSECOND;
      }
      if((startup_retry||stop_phase==STOP_BEFORE_SPLIT)&&expired&&startup_absence.candidate){
        startup_absence_exit=TRUE;startup_retry_deadline=startup_retry;reason=RT_GAP;goto done;
      }
      reason=start_activate(&gate,gst_util_get_timestamp(),TRUE,TRUE,&clock,&batch);
      if(reason==RT_OK){
        if(startup_manager_required&&!startup_absence.audio_seen)
          startup_absence_observe(&startup_absence,startup_manager,upstream_taps,sink,pending,life,FALSE,!started_output);
        if(startup_manager_required&&!upstream)
          for(guint k=0;k<3;k++)c545d_rtp_tap_detach(&upstream_taps[k]);
        if(startup_manager){startup_manager_batch_video=batch.n[0];startup_manager_batch_audio=batch.n[2];}
        if(startup_manager&&!startup_manager_proof.valid){
          C545dStartupManagerSample v=c545d_manager_sample(startup_manager);
        startup_manager_last=v;startup_manager_samples++;
        startup_manager_errors|=v.diagnostic;if(v.valid)startup_manager_valid_samples++;
          if(v.valid&&v.video_packets&&v.audio_packets&&batch.n[0]&&batch.n[2])startup_manager_proof=v;
        }
        inferred=batch.inferred;
        for(guint k=0;k<3;k++)startup[k]=batch.n[k];
        for(guint j=0;j<batch.n[2];j++){
          GstBuffer *ab=batch.buf[2][j];
          gsize n=ab?gst_buffer_get_size(ab):0;
          if(!n||(n%2))audio_size_invalid++;
          else audio_start_samples+=n/2;
        }
        if(!c545d_drain_init(&drain,&batch))goto done;
        /* Startup rows are qualified once, not counted again on transfer. */
        for(guint k=0;k<3;k++)for(guint j=0;j<startup[k];j++)
          if(!c545d_epoch_accept(life,generation,k))goto done;
        for(guint k=0;k<2;k++)for(guint j=0;j<startup[k];j++){
          GstBuffer *vb=batch.buf[k][j];
          video_identity_admitted(vb,caps[k],k,generation,j,0,GST_BUFFER_PTS(vb)-drain.origin);
        }
        for(guint j=0;j<startup[2];j++){
          GstBuffer *ab=batch.buf[2][j];
          audio_identity_admitted(ab,generation,j,0,GST_BUFFER_PTS(ab)-drain.origin,GST_BUFFER_DURATION(ab));
        }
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
        if(audio_restored){
        fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=startup_activated,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,(unsigned long long)GetTickCount64());fflush(stderr);
        }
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
      if(active&&(!track_progress.initialized||drain.bytes)&&gst_util_get_timestamp()-progress_at>5*GST_SECOND){
        stage=drain.bytes?5:6;reason=RT_WAIT;checkpoint("no_progress");goto done;
      }
      g_usleep(1000);
    }
  }
  track=3;
  if(!active||drain.bytes||!eos[0]||!eos[1]||!eos[2]||(stop_path&&!operator_stop&&!watchdog_stop&&!forward_cut&&!capacity_declined&&!split.refusal&&!gap_stop&&!range_stop)||(fault_mode&&!fault&&!domain_stop&&!watchdog_stop&&!forward_cut&&!capacity_declined&&!split.refusal)){
    stage=active?(drain.bytes?5:6):4;reason=RT_WAIT;goto done;
  }
  stage=7;
  if(hold_close_timing&&holding){
    close_timing_started=TRUE;close_timing[0]=gst_util_get_timestamp();
    close_initial_fragments=split.closed;
  }
  /* A finite normal trial may close one track while others still admit.
   * Reflect the common drain boundary only after all actual EOS calls. */
  if(!domain_stop&&!fault&&!watchdog_stop&&!forward_cut&&!capacity_declined&&!split.refusal&&!c545d_epoch_request(life,C545D_E_OPERATOR))goto done;
  for(guint k=0;k<3;k++){
    if(pending[k]||drain.cursor[k]!=startup[k]||life->accepted[k]!=sent[k]||
       !c545d_epoch_track_eos(life,generation,k))goto done;
  }
  if(!holding){checkpoint("input_stop_begin");if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;checkpoint("input_stop_end");}
  if(close_timing_started)close_timing[1]=gst_util_get_timestamp();
  checkpoint("output_eos_wait_begin");
  guint64 eos_deadline=gst_util_get_timestamp()+60*GST_SECOND;
  while((!split.eos||(holding&&forward_cut&&forward_backlog_trial&&forward_extra.n<3))&&
        gst_util_get_timestamp()<eos_deadline){
    if(holding){
      GstMessage *late=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
      if(late){hold_reject=1;gst_message_unref(late);}
      if(gst_util_get_timestamp()-hold_at>=240*GST_MSECOND)hold_reject=2;
      if((stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS))||c545d_session_stopped(session))hold_reject=3;
      for(guint k=0;k<3;k++){
        guint64 dropped=0;g_object_get(sink[k],"dropped",&dropped,NULL);
        if(dropped||gst_app_sink_is_eos(GST_APP_SINK(sink[k]))||
           gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]))>=8)hold_reject=4;
      }
      if(!hold_reject&&forward_cut&&forward_backlog_trial&&!backlog_released){
        guint64 level=gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[2]));
        if(level>=4&&level<8){
          backlog_level=level;backlog_us=(gst_util_get_timestamp()-hold_at)/GST_USECOND;
          backlog_released=TRUE;
          fprintf(stderr,"C545D_FORWARD_BACKLOG_RELEASE,level=%llu,elapsed_us=%llu,old_eos_observed=%u,publication=0\n",
            (unsigned long long)level,(unsigned long long)backlog_us,(guint)split.eos);fflush(stderr);
        }
      }
      /* Nonblocking sample capture; stress arm defers only audio pulls until
       * four queued samples actually exist. Continue observing old EOS.
       * Do not count post-EOS pulls as pre-EOS proof. */
      if(!hold_reject&&independent_early_video&&!prospective_mask&&!split.eos){
        for(guint k=0;k<2;k++){
          if(early_first[k]&&early_second[k])continue;
          if(gst_util_get_timestamp()-hold_at>=240*GST_MSECOND)break;
          GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
          if(!sample)continue;
          if(!early_first[k]){early_first[k]=sample;early_mask|=1u<<k;}
          else{early_second[k]=sample;early_second_mask|=1u<<k;}
        }
      }
      if(!hold_reject&&early_sr_window){
        for(guint k=0;k<3;k++){
          if(forward_cut&&forward_backlog_trial&&k==2&&!backlog_released)continue;
          gboolean extra=early_first[k]&&early_second[k];
          if(extra&&(!forward_cut||k!=2||forward_extra.n>=RETAIN_AUDIO_SLOTS-2))continue;
          GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
          if(!sample)continue;
          if(k==2)audio_ingress_row(audio_ingress,1,gst_sample_get_buffer(sample));
          if(extra){
            if(!retained_audio_append(&forward_extra,&sample)){
              gst_sample_unref(sample);hold_reject=6;break;
            }
          }else if(!early_first[k]){early_first[k]=sample;if(!split.eos)early_mask|=1u<<k;}
          else{early_second[k]=sample;if(!split.eos)early_second_mask|=1u<<k;}
          if(split.eos&&k==2)backlog_after_eos++;
        }
      }
      if(!hold_reject&&prospective_trial&&prospective_mask!=7){
        for(guint k=0;k<3;k++)if(!prospective[k]){
          prospective[k]=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
          if(prospective[k]){
            prospective_mask|=1u<<k;
            if(k==2)audio_ingress_row(audio_ingress,1,gst_sample_get_buffer(prospective[k]));
          }
        }
        if(prospective_mask==7){
          prospective_pass=retained_prospective(prospective,&retained_handoff,session,ib,sink,stop_path,
            caps,segs,&clock,last_dur,transfer_injected,attr,reject_rtp,last_committed_raw);
          fprintf(stderr,"C545D_PROSPECTIVE_BEFORE_EOS,pass=%u,mask=7,before_eos_observed=1,fixture_only=1,new_admissions=0,publication=0\n",(guint)prospective_pass);fflush(stderr);
          if(!prospective_pass)hold_reject=5;
        }
      }
      if(hold_reject){
        holding=FALSE;
        if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
        fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=input_null_return,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,(unsigned long long)GetTickCount64());fflush(stderr);
      }
    }
    if(!split.eos){
      msg=gst_bus_timed_pop(ob,holding?GST_MSECOND:GST_SECOND);
      if(msg){
        guint64 prior_closed=split.closed;
        gboolean good=output_trial_message(msg,&split,life,&busgate,&output_trial);gst_message_unref(msg);msg=NULL;
        if(close_timing_started&&split.closed!=prior_closed){
          if(split.closed==prior_closed+1&&split.closed<=G_N_ELEMENTS(close_fragment_at))
            close_fragment_at[split.closed-1]=gst_util_get_timestamp();
          else close_timing_overflow=TRUE;
        }
        if(!good)goto done;
      }
      if(split.eos&&forward_cut&&forward_backlog_trial){
        fprintf(stderr,"C545D_FORWARD_BACKLOG_OLD_EOS,elapsed_us=%llu,publication=0\n",
          (unsigned long long)((gst_util_get_timestamp()-hold_at)/GST_USECOND));fflush(stderr);
      }
    }else if(holding)g_usleep(1000);
  }
  if(close_timing_started&&split.eos)close_timing[2]=gst_util_get_timestamp();
  if(ownership_recovery&&split.eos){
        fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=output_eos,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,(unsigned long long)GetTickCount64());fflush(stderr);
  }
  if(holding){
    /* The legacy bus/fragment gate, not a synthetic count, proves EOS.
     * Keep the 240ms input hold separate from the ordinary 60s EOS wait. */
    hold_closed=split.eos&&life->output_eos&&split.opened&&split.opened==split.closed&&
      c545d_fragment_complete(&busgate.fragments,life)&&!drain.bytes;
    if(forward_cut&&forward_backlog_trial&&(!backlog_released||forward_extra.n<3))hold_closed=FALSE;
    for(guint k=0;k<3;k++)if(pending[k]||gst_app_src_get_current_level_buffers(src[k])||
       gst_app_src_get_current_level_bytes(src[k]))hold_closed=FALSE;
    if(hold_closed){
      if(close_timing_started)close_timing[3]=gst_util_get_timestamp();
      hold_closed=gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
        gst_element_get_state(out,NULL,NULL,0)==GST_STATE_CHANGE_SUCCESS;
      if(close_timing_started)close_timing[4]=gst_util_get_timestamp();
    }
    guint64 took=gst_util_get_timestamp()-hold_at;
    if(close_timing_started)close_timing[5]=hold_at+took;
    GstMessage *late=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(late){gst_message_unref(late);hold_closed=FALSE;}
    if(took>=240*GST_MSECOND||(stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS))||
       c545d_session_stopped(session))hold_closed=FALSE;
    for(guint k=0;k<3;k++){
      guint64 dropped=0;g_object_get(sink[k],"dropped",&dropped,NULL);
      if(dropped||gst_app_sink_is_eos(GST_APP_SINK(sink[k]))||
         gst_app_sink_get_current_level_buffers(GST_APP_SINK(sink[k]))>=8)hold_closed=FALSE;
    }
    fprintf(stderr,"C545D_WORKER_HOLD_CLOSE,pass=%u,elapsed_us=%llu,fragments=%u,output_only=1,publication=0\n",
      (guint)hold_closed,(unsigned long long)(took/GST_USECOND),split.closed);fflush(stderr);
    if(hold_closed&&transfer_trial&&(!prospective_trial||prospective_pass)){
      early_video_handed=independent_early_video&&!prospective_mask&&early_mask!=0;
      transfer_result=worker_retained_output(path,stop_path,session,forward_cut?&forward_ticket.hold:&retained_handoff,ib,w,t,sink,caps,segs,&clock,last_dur,transfer_injected,&retained_old,&deferred_guard,&prepared_output,audio_ingress,reject_rtp,attr,last_committed_raw,(prospective_trial||(natural_entry&&prospective_mask==7&&prospective_pass))?prospective:NULL,
         entry_second,(early_sr_window||early_video_handed)?early_first:NULL,(early_sr_window||early_video_handed)?early_second:NULL,forward_cut?&forward_ticket:NULL,forward_cut?&forward_extra:NULL);
      if(transfer_result){
        /* Keep old ledger intact for original cleanup/readback. New owner
         * is finalized only after actual input and both outputs are NULL. */
        life=&retained_old;ok=transfer_result>0;goto done;
      }
    }
    /* A strict wire contradiction control must never enter fallback. */
    if(wire_cross_refuse){ok=FALSE;goto done;}
    /* Declined before reservation: retain the existing reconnect path. */
    holding=FALSE;
    if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)goto done;
        fprintf(stderr,"C545D_OWNERSHIP_TIMING,generation=%llu,stage=input_null_return,tick_ms=%llu,publication=0\n",
          (unsigned long long)generation,(unsigned long long)GetTickCount64());fflush(stderr);
  }
  if(capacity_declined||wire_cross_refuse)goto done;
  if(forward_cut){
    /* Never turn a declined forward ticket into ownership-loss reconnect.
     * Old accepted prefix was drained; report failure, retain no authority. */
    fprintf(stderr,"C545D_WORKER_FORWARD_DECLINED,old_eos=%u,legacy_reconnect=0,publication=0\n",(guint)split.eos);fflush(stderr);
    goto done;
  }
  if(hold_trial)fprintf(stderr,"C545D_WORKER_HOLD_RESULT,closed=%u,reject=%u,legacy_reconnect=1,publication=0\n",
    (guint)hold_closed,hold_reject);
  checkpoint("output_eos_wait_end");
  if(!split.eos){
    fprintf(stderr,"C545D_NATIVE_OUTPUT_EOS_MISSING,generation=%llu,phase=%u,eos_mask=%u,opened=%u,closed=%u,publication=0\n",
      (unsigned long long)generation,(guint)life->phase,life->eos_mask,split.opened,split.closed);fflush(stderr);
  }
  elapsed=gst_util_get_timestamp()-wall;
  if(split.refusal){
    gboolean safe=split.eos&&split.opened==split.closed&&split.refusal_id<split.closed&&
      life->reason==C545D_E_MUX_REFUSAL&&!drain.bytes;
    for(guint k=0;k<3;k++)if(!eos[k]||pending[k]||drain.cursor[k]!=startup[k]||
      life->accepted[k]!=sent[k]||gst_app_src_get_current_level_buffers(src[k])||
      gst_app_src_get_current_level_bytes(src[k]))safe=FALSE;
    gboolean quiesced=safe&&gst_element_get_state(in,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&
      gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
      gst_element_get_state(out,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
    refusal_drained=quiesced&&c545d_epoch_seal(life,generation,TRUE,TRUE)&&
      !c545d_epoch_recoverable(life);
    fprintf(stderr,"C545D_NATIVE_MUX_REFUSAL_DRAIN,id=%u,closed=%u,observed_cutoff=%u,unadmitted_discarded=%u,closure=%u,media_readback=0,publication=0\n",
      split.refusal_id,split.closed,refusal_cutoff?1u:0u,refusal_discarded,refusal_drained?1u:0u);fflush(stderr);
    goto done; /* Closure is not a normal recording or recovery success. */
  }
  if(watchdog_stop){
    gboolean safe=split.eos&&split.opened&&split.opened==split.closed&&!drain.bytes;
    for(guint k=0;k<3;k++)if(!eos[k]||pending[k]||drain.cursor[k]!=startup[k]||
      gst_app_src_get_current_level_buffers(src[k])||gst_app_src_get_current_level_bytes(src[k]))safe=FALSE;
    if(upstream)upstream_safe=upstream_ready&&safe;
    if((upstream_safe&&audio_recovery&&life->reason==C545D_E_AUDIO_SOURCE_LOSS)||
       (safe&&ownership_recovery&&ownership_proven&&life->reason==C545D_E_AUDIO_OWNERSHIP_LOSS&&
        sent[2]==stall_baseline[2]&&!discarded)){
      gboolean quiesced=gst_element_get_state(in,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&
        gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
        gst_element_get_state(out,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
      ok=c545d_epoch_seal(life,generation,TRUE,quiesced)&&c545d_epoch_recoverable(life);
    }
    fprintf(stderr,"%s,mask=%u,eos_and_queues_ok=%u,recoverable=%u,publication=0\n",
      audio_recovery?"C545D_AUDIO_RECOVERY_DRAIN":"C545D_NATIVE_TRACK_STALL_DRAIN",
      watchdog_mask,safe?1u:0u,ok?1u:0u);fflush(stderr);
    if(ownership_trial)ownership_drained=safe&&ownership_proven&&watchdog_mask==4&&
      life->reason==C545D_E_STALL&&sent[2]==stall_baseline[2];
    if(stall_injected&&safe&&watchdog_mask==(1u<<stall_track)){
      stall_drained=TRUE;
      for(guint k=0;k<3;k++)if(k!=stall_track&&sent[k]<=stall_baseline[k])stall_drained=FALSE;
    }
    goto done; /* This closure alone does not prove media recovery. */
  }
  if(domain_stop){
    gboolean safe=split.eos&&split.closed&&split.opened==split.closed&&
      (gap_stop||range_stop||split.closed==1)&&!drain.bytes;
    for(guint k=0;k<3;k++)if(!eos[k]||pending[k]||drain.cursor[k]!=startup[k]||
      gst_app_src_get_current_level_buffers(src[k])||gst_app_src_get_current_level_bytes(src[k]))safe=FALSE;
    if(gap_stop||range_stop){
      gboolean quiesced=safe&&gst_element_get_state(in,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&
        gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
        gst_element_get_state(out,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
      safe=quiesced&&c545d_epoch_seal(life,generation,TRUE,TRUE)&&!c545d_epoch_recoverable(life);
      fprintf(stderr,"%s,closed=%u,closure=%u,normal_av_pass=0,publication=0\n",
        range_stop?"C545D_NATIVE_CLOCK_RANGE_DRAIN":"C545D_NATIVE_CLOCK_GAP_DRAIN",split.closed,safe?1u:0u);fflush(stderr);
    }
    domain_safe=safe;
    fprintf(stderr,"C545D_RECOVERY_DOMAIN_SAFE_STOP,ok=%u,eos=%u,transport_recovery_qualified=0,publication=0\n",safe,split.eos);fflush(stderr);
    /* A safe close is not a successful transport-fault recovery trial. */
    goto done;
  }
  if(!split.eos||!split.closed||split.opened!=split.closed||
     (!operator_stop&&((multi?split.closed<2:split.closed!=1)||split.last_close<7*GST_SECOND))||
     (!fault_mode&&discarded)||
     !hour_census(elapsed,sent,src))goto done;
  stage=8;ok=TRUE;
  for(guint k=0;k<3;k++)if(gst_app_src_get_current_level_buffers(src[k])||gst_app_src_get_current_level_bytes(src[k]))ok=FALSE;
  if(ownership_healthy){
    gboolean covered=ownership_started&&ownership_checks&&sent[2]>ownership_sent&&!ownership_fault;
    fprintf(stderr,"C545D_AUDIO_OWNERSHIP_HEALTHY,generation=%llu,baseline=%u,checks=%llu,admitted_delta=%llu,fault=%u,pass=%u,publication=0\n",
      (unsigned long long)generation,(guint)ownership_started,(unsigned long long)ownership_checks,
      (unsigned long long)(ownership_started&&sent[2]>=ownership_sent?sent[2]-ownership_sent:0),
      (guint)ownership_fault,(guint)covered);fflush(stderr);
    if(!covered)ok=FALSE; /* hosted qualification, not a product policy */
  }
  if(ok){
    gboolean quiesced=gst_element_get_state(in,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&
      gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
      gst_element_get_state(out,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
    ok=c545d_epoch_seal(life,generation,TRUE,quiesced)&&
      c545d_epoch_recoverable(life)==(fault_mode!=FALSE);
  }
  /* Report an early, safely finalized stop separately from the required
   * multi-fragment coverage. It must not satisfy the hosted test gate. */
  if(operator_stop){
    stop_media_sealed=ok;
    ok=ok&&stop_ready&&(stop_phase==STOP_AFTER_SPLIT?
      split.closed>=2&&split.last_close>=7*GST_SECOND:split.closed==1);
  }
  fprintf(stderr,"C545D_NATIVE_GATE_SEAL,generation=%llu,phase=%u,admitted=%llu/%llu/%llu,closed=%llu,recoverable=%u,pass=%u\n",
    (unsigned long long)generation,(guint)life->phase,(unsigned long long)life->accepted[0],(unsigned long long)life->accepted[1],(unsigned long long)life->accepted[2],
    (unsigned long long)life->closed_fragments,c545d_epoch_recoverable(life)?1u:0u,ok?1u:0u);fflush(stderr);
done:
  if(close_timing_started){
    static const gchar *const stages[]={"drain_gate_begin","bus_wait_begin","bus_eos_observed","null_begin","null_return","hold_close"};
    for(guint i=0;i<G_N_ELEMENTS(close_timing);i++){
      guint64 at=close_timing[i];gboolean reached=at!=0&&at>=hold_at;
      fprintf(stderr,"C545D_OLD_CLOSE_TIMING,step=%u,name=%s,reached=%u,elapsed_us=%llu,publication=0\n",
        i,stages[i],(guint)reached,(unsigned long long)(reached?(at-hold_at)/GST_USECOND:0));
    }
    fprintf(stderr,"C545D_OLD_CLOSE_CENSUS,initial=%llu,final=%llu,overflow=%u,publication=0\n",
      (unsigned long long)close_initial_fragments,(unsigned long long)split.closed,(guint)close_timing_overflow);
    for(guint i=0;i<G_N_ELEMENTS(close_fragment_at);i++)if(close_fragment_at[i]>=hold_at&&close_fragment_at[i])
      fprintf(stderr,"C545D_OLD_CLOSE_FRAGMENT,id=%u,elapsed_us=%llu,publication=0\n",
        i,(unsigned long long)((close_fragment_at[i]-hold_at)/GST_USECOND));
  }
  if(barrier)entry_barrier_release(&barrier);
  if(prepared_output){
    gst_element_set_state(prepared_output,GST_STATE_NULL);
    gst_object_unref(prepared_output);prepared_output=NULL;
    fprintf(stderr,"C545D_RETAINED_PREBUILD_UNUSED_RELEASE,publication=0\n");
  }
  /* The worker clears prospective[] when taking ownership. If the
   * hold failed earlier, preserve the owned audio in CI isolation. */
  if(natural_entry&&prospective[2]&&g_getenv("C545D_CI_REFUSED_PCM"))
    refused_take(prospective[2]);
  for(guint k=0;k<2;k++)if(entry_second[k])gst_sample_unref(entry_second[k]);
  if(entry_second[2]){
    if(g_getenv("C545D_CI_REFUSED_PCM"))refused_take(entry_second[2]);
    gst_sample_unref(entry_second[2]);entry_second[2]=NULL;
  }
  for(guint k=0;k<3;k++){
    if(prospective[k]){gst_sample_unref(prospective[k]);prospective[k]=NULL;}
    if(early_first[k]){gst_sample_unref(early_first[k]);early_first[k]=NULL;if(capacity_reject_injected)capacity_proof_released++;}
    if(early_second[k]){gst_sample_unref(early_second[k]);early_second[k]=NULL;if(capacity_reject_injected)capacity_proof_released++;}
  }
  if(forward_backlog_trial)fprintf(stderr,"C545D_FORWARD_BACKLOG_CENSUS,cut=%u,released=%u,level=%llu,post_eos_audio_pulls=%u,publication=0\n",
    (guint)forward_cut,(guint)backlog_released,(unsigned long long)backlog_level,backlog_after_eos);
  if(forward_cut){
    guint remaining=forward_extra.n;
    retained_audio_clear(&forward_extra);
    fprintf(stderr,"C545D_FORWARD_EXTRA_FIFO,received=%u,retired=%u,discarded=%u,remaining_before_cleanup=%u,extra_slots=6,total_audio_slots=8,publication=0\n",
      forward_extra.received,forward_extra.retired,forward_extra.discarded,remaining);fflush(stderr);
  }
  if(early_sr_window)fprintf(stderr,"C545D_SR_EARLY_WINDOW,first=%u,second=%u,pre_eos_observed=1,admission=0,publication=0\n",early_mask,early_second_mask);
  if(independent_early_video)fprintf(stderr,"C545D_INDEPENDENT_EARLY_VIDEO,first=%u,second=%u,handed=%u,pre_eos_observed=1,admission=0,publication=0\n",early_mask,early_second_mask,(guint)early_video_handed);
  if(prospective_trial)fprintf(stderr,"C545D_PROSPECTIVE_CENSUS,mask=%u,pass=%u,publication=0\n",prospective_mask,(guint)prospective_pass);
  if(hold_trial&&!stall_injected&&!forward_cut){
    fprintf(stderr,"C545D_WORKER_HOLD_NOT_READY,active=%u,old_audio=%llu,publication=0\n",
      (guint)active,(unsigned long long)sent[2]);fflush(stderr);
  }
  if(startup_absence_exit){
    guint64 end=gst_util_get_timestamp();
    fprintf(stderr,"C545D_STARTUP_ABSENCE_DEADLINE,generation=%llu,receiver_age_ns=%llu,media_gate_age_ns=%llu,rows=%u/%u/%u,media_ns=%llu/%llu/%llu,bytes=%llu,publication=0\n",
      (unsigned long long)generation,(unsigned long long)(end-input_play_at),
      (unsigned long long)(end-gate.started),gate.n[0],gate.n[1],gate.n[2],
      (unsigned long long)gate.duration[0],(unsigned long long)gate.duration[1],(unsigned long long)gate.duration[2],
      (unsigned long long)gate.bytes);fflush(stderr);
  }
  if(startup_manager_required){
    C545dStartupManagerSample v=startup_manager_last;
    fprintf(stderr,"C545D_STARTUP_MANAGER_DIAGNOSTIC,generation=%llu,samples=%u,valid_samples=%u,last_error=%u,errors_seen=%u,bad_reasons=%u,selected=%u,slots=%u,counted=%u,active=%u,linked=%u,video_id=%u,audio_id=%u,observed_video=%llu,observed_audio=%llu,batch_video=%u,batch_audio=%u,publication=0\n",
      (unsigned long long)generation,startup_manager_samples,startup_manager_valid_samples,v.diagnostic,startup_manager_errors,v.bad_reasons,v.selected,v.slots,v.counted,v.active,v.linked,v.id_video,v.id_audio,
      (unsigned long long)v.observed_video,(unsigned long long)v.observed_audio,startup_manager_batch_video,startup_manager_batch_audio);
    fprintf(stderr,"C545D_STARTUP_MANAGER_OBSERVATION,generation=%llu,valid=%u,video_packets=%llu,audio_packets=%llu,before_output=1,absence_proof=0,publication=0\n",
      (unsigned long long)generation,startup_manager_proof.valid?1u:0u,
      (unsigned long long)startup_manager_proof.video_packets,(unsigned long long)startup_manager_proof.audio_packets);
    fprintf(stderr,"C545D_STARTUP_ABSENCE_ADAPTER,generation=%llu,samples=%u,valid_samples=%u,audio_seen=%u,deadline_seen=%u,candidate=%u,retry_authorized=0,publication=0\n",
      (unsigned long long)generation,startup_absence.samples,startup_absence.valid_samples,
      (guint)startup_absence.audio_seen,(guint)startup_absence.deadline_seen,(guint)startup_absence.candidate);
    if(ok&&(!startup_manager_proof.valid||!startup_absence.audio_seen||startup_absence.candidate))ok=FALSE; /* CI-only healthy observation control */
  }
  fprintf(stderr,"C545D_NATIVE_AUDIO_QUEUE_RESULT,generation=%llu,observed_peak_buffers=%llu,observed_peak_bytes=%llu,live_full_attempts=%llu,pass=%u\n",
    (unsigned long long)generation,(unsigned long long)audio_peak_buffers,
    (unsigned long long)audio_peak_bytes,(unsigned long long)audio_full_attempts,ok?1u:0u);
  fprintf(stderr,"C545D_NATIVE_AUDIO_ADMISSION,generation=%llu,startup_samples_8k=%llu,live_samples_8k=%llu,invalid_size=%llu,last_mapped_pts_ns=%llu,last_duration_ns=%llu,pass=%u\n",
    (unsigned long long)generation,(unsigned long long)audio_start_samples,(unsigned long long)audio_live_samples,
    (unsigned long long)audio_size_invalid,(unsigned long long)last_pts[2],(unsigned long long)last_dur[2],ok?1u:0u);
  if(stop_path){
    fprintf(stderr,"C545D_NATIVE_OPERATOR_OUTCOME,before_activation=%u,media_sealed=%u,trial_coverage=%u,publication=0\n",
      stop_before_activation?1u:0u,stop_media_sealed?1u:0u,ok?1u:0u);
  }
  if(stop_path){fprintf(stderr,"C545D_NATIVE_OPERATOR_STOP,ready=%u,observed=%u,unadmitted_discarded=%u,pass=%u\n",stop_ready?1u:0u,operator_stop?1u:0u,stop_discarded,ok?1u:0u);fflush(stderr);}
  fprintf(stderr,"C545D_NATIVE_DOMAIN_RESULT,observed=%u,track=%u,discarded=%u,eos=%u,pass=%u\n",domain_stop?1u:0u,domain_track,discarded,split.eos?1u:0u,ok?1u:0u);fflush(stderr);
  fprintf(stderr,"C545D_NATIVE_HOUR_RESULT,elapsed_ns=%llu,samples=%u,opened=%u,closed=%u,first_close_ns=%llu,last_close_ns=%llu,pass=%u\n",
    (unsigned long long)elapsed,samples,split.opened,split.closed,(unsigned long long)split.first_close,(unsigned long long)split.last_close,ok?1u:0u);fflush(stderr);
  fprintf(stderr,"C545D_NATIVE_FAULT_RESULT,mode=%u,armed=%u,detected=%u,pending_discarded=%u,output_eos=%u\n",fault_mode?1u:0u,armed?1u:0u,fault,discarded,ok?1u:0u);fflush(stderr);
  fprintf(stderr,"C545D_NATIVE_LIVE_EXIT,stage=%u,track=%u,reason=%u,active=%u\n",stage,track,reason,active?1u:0u);fflush(stderr);
  for(guint k=0;k<3;k++){
    fprintf(stderr,"C545D_NATIVE_LIVE_QUEUE,track=%u,startup=%u,cursor=%u,sent=%llu,eos=%u,level=%llu,bytes=%llu,pending=%u\n",
      k,startup[k],drain.cursor[k],(unsigned long long)sent[k],eos[k]?1u:0u,
      (unsigned long long)(src[k]?gst_app_src_get_current_level_buffers(src[k]):0),
      (unsigned long long)(src[k]?gst_app_src_get_current_level_bytes(src[k]):0),pending[k]?1u:0u);
  }
  fflush(stderr);
  if(startup_absence_exit){
    /* Deadline is explicit, never relabel another RT_GAP. Recheck terminal
     * bus messages before NULL flushes them, and the stop latch after cleanup. */
    GstMessage *late_in=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    GstMessage *late_out=gst_bus_pop_filtered(ob,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(late_in||late_out)startup_absence_exit=FALSE;
    if(late_in)gst_message_unref(late_in);
    if(late_out)gst_message_unref(late_out);
    for(guint k=0;k<3;k++)
      if(pending[k]||sent[k]||gst_app_src_get_current_level_buffers(src[k])||
         gst_app_src_get_current_level_bytes(src[k]))startup_absence_exit=FALSE;
    if(!startup_absence_exit){startup_retry_deadline=FALSE;startup_absence.candidate=FALSE;}
  }
  if(healthy_fresh_enabled&&!healthy_fresh_done){
    guint n0=healthy_fresh_gate?healthy_fresh_gate->n[0]:0,n1=healthy_fresh_gate?healthy_fresh_gate->n[1]:0,n2=healthy_fresh_gate?healthy_fresh_gate->n[2]:0;
    healthy_fresh_finish(&healthy_fresh_gate,&healthy_fresh_done,6,RT_WAIT,n0,n1,n2,0,0,0,0);
  }
  checkpoint("cleanup_input_begin");
  gboolean input_stopped=in&&gst_element_set_state(in,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
    gst_element_get_state(in,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;
  checkpoint("cleanup_input_end");
  if(tele_choice){
    gint v=g_atomic_int_get(&tele_choice->video),a=g_atomic_int_get(&tele_choice->audio),o=g_atomic_int_get(&tele_choice->other);
    gboolean selected=input_stopped&&v==1&&a==1&&!o;
    fprintf(stderr,"C545D_TELE_SELECTION,generation=%llu,video_selected=%d,audio_skipped=%d,other=%d,quiesced=%u,pass=%u,publication=0\n",
      (unsigned long long)generation,v,a,o,(guint)input_stopped,(guint)selected);
    ok=ok&&selected;
  }
  gint64 ingress_log_start=g_get_monotonic_time();
  audio_ingress_finish(audio_ingress,audio_ingress_pad,audio_ingress_token,generation,input_stopped);
  if(trace_rejection)fprintf(stderr,"C545D_REJECT_INGRESS_FINISH,generation=%llu,elapsed_us=%lld,publication=0\n",
    (unsigned long long)generation,(long long)(g_get_monotonic_time()-ingress_log_start));
  c545d_manager_close(startup_manager,w);
  for(guint k=0;k<3;k++)c545d_rtp_tap_detach(&upstream_taps[k]);
  checkpoint("cleanup_output_begin");
  gboolean tail_quiesced=out?(gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE&&
    gst_element_get_state(out,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS):
    (receive_first&&stop_before_activation&&!started_output);
  for(guint k=0;k<2;k++)vr_meta_finish(&vr_provenance[k],tail_quiesced,tail[k].n,tail[k+2].n,sent[k]);
  for(guint k=0;k<TAIL_TAPS;k++)tail_finish(&tail[k],tail_quiesced);
  checkpoint("cleanup_output_end");
  if(deferred_guard.count){
    gboolean refused=deferred_guard.refused;
    gboolean expired=deferred_guard.terminal_expiry;
    gboolean sr_refused=deferred_guard.terminal_sr_refusal;
    gboolean disposition=(expired||sr_refused)?(!refused&&transfer_result<0&&
      life==&retained_old&&life->output_eos&&life->eos_mask==7&&
      life->opened_fragments==life->closed_fragments&&life->closed_fragments==deferred_guard.count&&
      retained_handoff.consumed&&!retained_handoff.armed&&retained_handoff.requalification_spent&&
      retained_handoff.rejected_guard_mode):refused?(forward_cut&&transfer_result==0&&
      !forward_ticket.hold.armed&&forward_ticket.hold.consumed):transfer_result>0;
    gboolean audited=retained_guard_finish(&deferred_guard,input_stopped&&tail_quiesced&&disposition);
    guard_refusal_audited=refused&&audited;
    if(expired)fprintf(stderr,"C545D_POST_REJECT_GUARD_EXPIRED_AUDIT,pass=%u,recovery_pass=0,publication=0\n",(guint)audited);
    if(sr_refused)fprintf(stderr,"C545D_POST_REJECT_GUARD_SR_REFUSED_AUDIT,pass=%u,recovery_pass=0,publication=0\n",(guint)audited);
    ok=ok&&audited;
  }
  if(startup_reject_trace){
    const char *startup_trace_name=live_eos_trial?"C545D_PHASE19":audio_recovery?"C545D_AUDIO_RECOVERY":"C545D_UPSTREAM";
    fprintf(stderr,"%s_STARTUP_DECISION,activated=%u,stage=%u,reason=%u,reject_captured=%u,publication=0\n",
      startup_trace_name,active?1u:0u,stage,reason,startup_reject.captured?1u:0u);
    if(startup_reject.captured){
      fprintf(stderr,"%s_STARTUP_REJECT,track=%u,initial=%u,final=%u,rows=%u,within_time=%u,age_ns=%llu,prev_run_ns=%llu,prev_duration_ns=%llu,run_ns=%llu,prior_valid=%u,prior_id=%u,cur_valid=%u,cur_id=%u,au_proof=%u,oracle=%u,checked=%u,checked_within_time=%u,checked_age_ns=%llu,publication=0\n",
        startup_trace_name,startup_reject.track,startup_reject.initial,startup_reject.final,startup_reject.rows,
        (guint)startup_reject.within_time,(unsigned long long)startup_reject.age,
        (unsigned long long)startup_reject.previous_run,(unsigned long long)startup_reject.previous_duration,
        (unsigned long long)startup_reject.current_run,(guint)startup_reject.prior_valid,startup_reject.prior_id,
        (guint)startup_reject.cur_valid,startup_reject.cur_id,(guint)startup_reject.proof,(guint)startup_reject.oracle,
        (guint)startup_reject.checked,(guint)startup_reject.checked_within_time,
        (unsigned long long)startup_reject.checked_age);
    }
    fflush(stderr);
  }
  if((stall_track==2||audio_recovery||ownership_recovery)&&
     !g_strcmp0(g_getenv("C545D_CI_DISPOSITION_BIND"),"1")){
    gboolean proof=watchdog_stop&&(stall_drained||((audio_recovery||ownership_recovery)&&ok))&&
      fault_disposition_closure(life,&busgate.fragments,!drain.bytes,input_stopped&&tail_quiesced);
    fprintf(stderr,"C545D_DISPOSITION_CLOSURE_RESULT,proof=%u,session_changed=0,publication=0\n",proof?1u:0u);
    fflush(stderr);
  }
  if(output_trial.handler&&mux)g_signal_handler_disconnect(mux,output_trial.handler);
  if(stop_before_activation){
    ok=(stop_phase!=STOP_BEFORE_CLOCK||stop_ready)&&life->stop_latched&&!split.opened&&
      !life->accepted[0]&&!life->accepted[1]&&!life->accepted[2]&&tail_quiesced&&input_stopped;
    fprintf(stderr,"C545D_NATIVE_PRE_CLOCK_CANCEL,graphs_null=%u,admitted=0,opened=%u,pass=%u\n",
      ok?1u:0u,split.opened,ok?1u:0u);
  }
  if(audio_recovery||ownership_recovery)ok=ok&&input_stopped&&tail_quiesced;
  for(guint k=0;k<2;k++)for(guint j=0;j<4;j++){
    MetaProbe *p=&probes[k][j];
    if(p->token)gst_pad_remove_probe(p->pad,p->token);
    if(p->pad)gst_object_unref(p->pad);
    fprintf(stderr,"C545D_NATIVE_META_STAGE,track=%u,stage=%u,seen=%llu,missing=%llu,duplicate=%llu,conflict=%llu\n",k,j,(unsigned long long)p->seen,(unsigned long long)p->missing,(unsigned long long)p->duplicate,(unsigned long long)p->conflict);
  }
  if(reject_rtp_pad&&reject_rtp_token)gst_pad_remove_probe(reject_rtp_pad,reject_rtp_token);
  if(reject_rtp&&reject_rtp->identity_trace){
    g_mutex_lock(&reject_rtp->lock);
    guint unknown=0;
    for(guint j=0;j<reject_rtp->n;j++)if(reject_rtp->row[j].fixture_id<0)unknown++;
    fprintf(stderr,"C545D_REJECT_RTP_ID_SUMMARY,generation=%llu,quiesced=%u,rows=%u,unknown=%u,overflow=%u,lists=%u,publication=0\n",
      (unsigned long long)generation,(guint)input_stopped,reject_rtp->n,unknown,reject_rtp->overflow,reject_rtp->lists);
    if(input_stopped&&!reject_rtp->overflow&&!reject_rtp->lists)
      for(guint j=0;j<reject_rtp->n;j++){
        RejectRtpRow *r=&reject_rtp->row[j];
        fprintf(stderr,"C545D_REJECT_RTP_ID_ROW,generation=%llu,row=%u,id=%d,seq=%u,rtp=%u,ssrc=%u,bytes=%u,pts_ns=%llu,ref_valid=%u,ref_ns=%llu,publication=0\n",
          (unsigned long long)generation,j,r->fixture_id,r->seq,r->tick,r->ssrc,r->bytes,
          (unsigned long long)r->pts,(guint)r->valid,(unsigned long long)r->ref);
      }
    g_mutex_unlock(&reject_rtp->lock);fflush(stderr);
  }
  if(reject_rtp_pad)gst_object_unref(reject_rtp_pad);
  reject_pre_finish(reject_pre,w,input_stopped);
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
    printf("C545D_NATIVE_LIVE_TRACK,track=%u,seen=%llu,prefix_missing=%llu,post_missing=%llu,conflict=%llu,duplicate=%llu,first_ref=%llu,wait_ns=%llu,max_gap_ns=%llu,startup=%u,sent=%llu\n",
      k,(unsigned long long)a[k].seen,(unsigned long long)a[k].prefix,(unsigned long long)a[k].post,(unsigned long long)a[k].conflict,(unsigned long long)a[k].duplicate,(unsigned long long)a[k].first_ref,
      (unsigned long long)a[k].first_wait,(unsigned long long)a[k].max_gap,startup[k],(unsigned long long)sent[k]);
    if(pending[k])gst_sample_unref(pending[k]);if(caps[k])gst_caps_unref(caps[k]);
    if(sink[k])gst_object_unref(sink[k]);if(elem[k])gst_object_unref(elem[k]);
  }
  if(sample)gst_sample_unref(sample);gst_clear_buffer(&normalized);start_batch_clear(&batch);start_clear(&gate);
  if(msg)gst_message_unref(msg);if(ib)gst_object_unref(ib);if(ob)gst_object_unref(ob);
  if(split.notice_mux)gst_object_unref(split.notice_mux);
  if(w)gst_object_unref(w);if(t)gst_object_unref(t);if(mux)gst_object_unref(mux);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);
  printf("C545D_NATIVE_LIVE_RESULT,stage=%u,track=%u,reason=%u,activated=%u,inferred=%u,eos=%u,pass=%u\n",
    stage,track,reason,active?1u:0u,inferred,split.eos?1u:0u,ok?1u:0u);
  gboolean retry_clean=FALSE;
  if(startup_retry&&startup_retry_deadline&&startup_absence.candidate){
    if(stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS))
      c545d_session_request_stop(session,session->id);
    gboolean empty=!active&&!started_output&&!split.opened&&!split.closed&&!split.eos&&
      !drain.initialized&&!drain.bytes&&!life->opened_fragments&&!life->closed_fragments&&
      !life->eos_mask&&!life->output_eos&&!life->accepted[0]&&!life->accepted[1]&&!life->accepted[2];
    retry_clean=c545d_session_finish_audio_startup(session,generation,TRUE,!started_output,
      empty,input_stopped&&tail_quiesced);
  }
  if(ownership_recovery&&stop_path&&g_file_test(stop_path,G_FILE_TEST_EXISTS))
    c545d_session_request_stop(session,session->id);
  if(transfer_result){
    ok=ok&&input_stopped&&tail_quiesced&&c545d_epoch_seal(&session->epoch,2,TRUE,TRUE);
    gboolean clean_transfer=c545d_session_finish_graph(session,ok);
    if(transfer_result==2){
      gboolean retry=clean_transfer&&session->state==C545D_SESSION_SEALED&&c545d_epoch_recoverable(&session->epoch);
      fprintf(stderr,"C545D_WORKER_TRANSFER_RETRY_SEALED,pass=%u,input_null=%u,old_output_null=%u,generation=2,publication=0\n",(guint)retry,(guint)input_stopped,(guint)tail_quiesced);fflush(stderr);
      return retry;
    }
    gboolean transferred=clean_transfer&&session->state==C545D_SESSION_STOPPED;
    fprintf(stderr,"C545D_WORKER_TRANSFER_TERMINAL,pass=%u,input_null=%u,old_output_null=%u,input_restarts=0,publication=0\n",
      (guint)transferred,(guint)input_stopped,(guint)tail_quiesced);fflush(stderr);
    return transferred;
  }
  gboolean clean=retry_clean||c545d_session_finish_graph(session,ok);
  if(wire_cross_refuse){
    gboolean prefix=hold_closed&&split.eos&&life->output_eos&&life->eos_mask==7&&split.closed>0&&
      split.closed==split.opened&&life->closed_fragments==split.closed&&
      life->opened_fragments==split.opened&&!drain.bytes&&
      !memcmp(life->accepted,retained_handoff.accepted,sizeof life->accepted)&&
      !memcmp(life->accepted,sent,sizeof life->accepted);
    gboolean denied=!clean&&session->state==C545D_SESSION_FAILED&&life->generation==1&&
      !c545d_epoch_recoverable(life)&&!transfer_result&&
      retained_handoff.consumed&&!retained_handoff.armed;
    fprintf(stderr,"C545D_WIRE_CROSS_TERMINAL,denied=%u,prefix=%u,graphs_null=%u,closed=%u,pass=%u,recovery_pass=0,publication=0\n",
      (guint)denied,(guint)prefix,(guint)(input_stopped&&tail_quiesced),split.closed,
      (guint)(denied&&prefix&&input_stopped&&tail_quiesced));fflush(stderr);
    return FALSE;
  }
  if(capacity_declined){
    gboolean prefix=split.eos&&life->output_eos&&life->eos_mask==7&&split.closed>0&&
      split.closed==split.opened&&life->closed_fragments==split.closed&&
      life->opened_fragments==split.opened&&!drain.bytes&&
      !memcmp(life->accepted,capacity_prefix,sizeof capacity_prefix)&&
      !memcmp(life->accepted,sent,sizeof capacity_prefix);
    gboolean denied=!clean&&session->state==C545D_SESSION_FAILED&&life->generation==1&&
      life->reason==C545D_E_STALL&&!c545d_epoch_recoverable(life)&&
      !forward_ticket.hold.armed&&!forward_cut&&!transfer_result;
    fprintf(stderr,"C545D_FORWARD_CAPACITY_LIMIT_TERMINAL,denied=%u,prefix=%u,graphs_null=%u,closed=%u,pass=%u,recovery_pass=0,publication=0\n",
      (guint)denied,(guint)prefix,(guint)(input_stopped&&tail_quiesced),split.closed,
      (guint)(denied&&prefix&&input_stopped&&tail_quiesced));fflush(stderr);
    return FALSE;
  }
  if(forward_cut&&!g_strcmp0(g_getenv("C545D_CI_FORWARD_PREFLIGHT_REJECT"),"1")){
    gboolean empty=forward_extra.n==0&&forward_extra.bytes==0;
    for(guint i=0;i<RETAIN_AUDIO_SLOTS;i++)if(forward_extra.slot[i])empty=FALSE;
    gboolean prefix=split.eos&&life->output_eos&&life->eos_mask==7&&split.closed>0&&
      split.closed==split.opened&&life->closed_fragments==split.closed&&
      life->opened_fragments==split.opened&&!drain.bytes&&
      !memcmp(life->accepted,forward_ticket.hold.accepted,sizeof life->accepted)&&
      !memcmp(life->accepted,sent,sizeof capacity_prefix);
    gboolean denied=!clean&&session->state==C545D_SESSION_FAILED&&life->generation==1&&
      !c545d_epoch_recoverable(life)&&!forward_ticket.hold.armed&&forward_ticket.hold.consumed;
    gboolean released=empty&&forward_extra.received>0&&forward_extra.retired==0&&
      forward_extra.discarded==forward_extra.received;
    if(!g_strcmp0(g_getenv("C545D_CI_FORWARD_GUARD"),"1")){
      fprintf(stderr,"C545D_FORWARD_GUARD_REFUSED_AUDIT,pass=%u,recovery_pass=0,publication=0\n",(guint)guard_refusal_audited);fflush(stderr);
      prefix=prefix&&guard_refusal_audited;
    }
    fprintf(stderr,"C545D_FORWARD_PREFLIGHT_NEGATIVE_TERMINAL,denied=%u,prefix=%u,graphs_null=%u,closed=%u,fifo_released=%u,pass=%u,recovery_pass=0,publication=0\n",
      (guint)denied,(guint)prefix,(guint)(input_stopped&&tail_quiesced),split.closed,(guint)released,
      (guint)(denied&&prefix&&input_stopped&&tail_quiesced&&released));fflush(stderr);
    return FALSE;
  }
  if(capacity_reject_trial){
    gboolean empty=forward_extra.n==0&&forward_extra.bytes==0;
    for(guint i=0;i<RETAIN_AUDIO_SLOTS;i++)if(forward_extra.slot[i])empty=FALSE;
    gboolean prefix=split.eos&&life->output_eos&&life->eos_mask==7&&split.closed>0&&
      split.closed==split.opened&&life->closed_fragments==split.closed&&
      life->opened_fragments==split.opened&&!drain.bytes&&
      !memcmp(life->accepted,forward_ticket.hold.accepted,sizeof life->accepted);
    gboolean denied=capacity_reject_injected&&hold_reject==7&&forward_cut&&!transfer_result&&
      !clean&&session->state==C545D_SESSION_FAILED&&life->generation==1&&
      !c545d_epoch_recoverable(life)&&!forward_ticket.hold.armed&&forward_ticket.hold.consumed;
    gboolean released=empty&&capacity_proof_released==2&&
      forward_extra.received==1&&forward_extra.retired==0&&forward_extra.discarded==1;
    fprintf(stderr,"C545D_FORWARD_CAPACITY_NEGATIVE_TERMINAL,denied=%u,prefix=%u,graphs_null=%u,closed=%u,proof_released=%u,fifo_empty=%u,released=%u,pass=%u,recovery_pass=0,publication=0\n",
      (guint)denied,(guint)prefix,(guint)(input_stopped&&tail_quiesced),split.closed,
      capacity_proof_released,(guint)empty,(guint)released,
      (guint)(denied&&prefix&&input_stopped&&tail_quiesced&&released));fflush(stderr);
    /* This fixture is expected to exit as a failed recording session.
     * Only independent host readback may qualify the negative test. */
    return FALSE;
  }
  if(startup_manager_required&&startup_absence.candidate&&!startup_retry){
    gboolean empty=!active&&!started_output&&!split.opened&&!split.closed&&!split.eos&&
      !life->opened_fragments&&!life->closed_fragments&&!life->eos_mask&&!life->output_eos&&
      !life->accepted[0]&&!life->accepted[1]&&!life->accepted[2];
    gboolean qualified=startup_absence_exit&&startup_absence.deadline_seen&&reason==RT_GAP&&stage==4&&
      !operator_stop&&!c545d_session_stopped(session)&&life->reason==C545D_E_NONE;
    gboolean terminal=!clean&&session->state==C545D_SESSION_FAILED&&!c545d_epoch_recoverable(life);
    fprintf(stderr,"C545D_STARTUP_ABSENCE_EMPTY_TEARDOWN,qualified=%u,empty=%u,graphs_null=%u,terminal=%u,retry_authorized=0,publication=0\n",
      (guint)qualified,(guint)empty,(guint)(input_stopped&&tail_quiesced),(guint)terminal);fflush(stderr);
  }
  if(output_trial.enabled){
    gchar *after=output_trial.first_hash?output_error_hash(output_trial.prefix):NULL;
    gboolean hash_ok=output_trial.fail_at==0?!output_trial.first_hash:
      after&&output_trial.first_hash&&!strcmp(after,output_trial.first_hash);
    gboolean pass=output_trial.error&&g_atomic_int_get(&output_trial.requested_bad)>0&&
      !output_trial.hash_bad&&hash_ok&&split.closed==output_trial.fail_at&&
      life->closed_fragments==split.closed&&!split.eos&&!life->output_eos&&
      life->phase==C545D_E_FAILED&&!clean&&session->state==C545D_SESSION_FAILED&&
      !c545d_epoch_recoverable(life)&&input_stopped&&tail_quiesced&&
      !g_file_test(output_trial.absent,G_FILE_TEST_EXISTS);
    fprintf(stderr,"C545D_OUTPUT_ERROR_FIXTURE,fail_at=%u,closed=%u,prior_hash_ok=%u,graphs_null=%u,recoverable=0,pass=%u,publication=0\n",
      output_trial.fail_at,split.closed,hash_ok?1u:0u,(input_stopped&&tail_quiesced)?1u:0u,pass?1u:0u);fflush(stderr);
    g_free(after);g_free(output_trial.first_hash);g_free(output_trial.prefix);g_free(output_trial.absent);
    return pass;
  }
  if(live_eos_trial){
    gchar *after=live_eos_hash?output_error_hash(live_eos_prefix):NULL;
    gboolean hash_ok=after&&live_eos_hash&&!strcmp(after,live_eos_hash);
    gboolean pass=live_eos_failed&&hash_ok&&input_stopped&&tail_quiesced&&
      split.closed==1&&life->closed_fragments==1&&!split.eos&&!life->output_eos&&
      life->phase==C545D_E_FAILED&&!clean&&session->state==C545D_SESSION_FAILED&&!c545d_epoch_recoverable(life);
    fprintf(stderr,"C545D_LIVE_EOS_FIXTURE,closed=%u,prior_hash_ok=%u,graphs_null=%u,recoverable=%u,pass=%u,publication=0\n",
      split.closed,hash_ok?1u:0u,input_stopped&&tail_quiesced?1u:0u,
      c545d_epoch_recoverable(life)?1u:0u,pass?1u:0u);fflush(stderr);
    g_free(after);g_free(live_eos_hash);g_free(live_eos_prefix);
    return pass;
  }
  if(domain_trial){
    gboolean transfer_ok=!memcmp(sent,domain_sent,sizeof domain_sent);
    if(domain_backlog_trial){
      transfer_ok=TRUE;
      for(guint k=0;k<3;k++)if(sent[k]<domain_sent[k]||sent[k]-domain_sent[k]!=domain_remaining[k]||
         sent[k]!=domain_accepted[k]||drain.cursor[k]!=startup[k])transfer_ok=FALSE;
      fprintf(stderr,"C545D_DOMAIN_BACKLOG_FINAL,covered=%u,transferred=%u/%u/%u,exact=%u,publication=0\n",
        (guint)domain_backlog_covered,domain_remaining[0],domain_remaining[1],domain_remaining[2],(guint)transfer_ok);fflush(stderr);
    }
    gboolean unchanged=domain_injected&&domain_clock_same(&clock,&domain_before)&&
      transfer_ok&&!memcmp(life->accepted,domain_accepted,sizeof domain_accepted);
    gboolean pass=domain_injected&&domain_stop&&domain_track==0&&domain_safe&&unchanged&&
      gap_stop==(stop_phase==CLOCK_GAP)&&range_stop==(stop_phase==CLOCK_RANGE)&&
      discarded>0&&!clean&&session->state==C545D_SESSION_FAILED&&life->reason==C545D_E_DOMAIN&&
      !c545d_epoch_recoverable(life)&&input_stopped&&tail_quiesced&&split.closed==1&&
      life->closed_fragments==1&&life->output_eos;
    fprintf(stderr,"C545D_DOMAIN_CONFLICT_FIXTURE,injected=%u,observed=%u,unchanged=%u,safe=%u,graphs_null=%u,closed=%u,recoverable=%u,pass=%u,publication=0\n",
      domain_injected?1u:0u,domain_stop?1u:0u,unchanged?1u:0u,domain_safe?1u:0u,
      input_stopped&&tail_quiesced?1u:0u,split.closed,c545d_epoch_recoverable(life)?1u:0u,pass?1u:0u);fflush(stderr);
    return pass;
  }
  if(upstream){
    fprintf(stderr,"C545D_UPSTREAM_AUDIO_ONSET,seen=%u,first_ms=%llu,span_ms=%llu,first_admitted=%llu,cutoff_ms=%llu,admission_advanced_after=%u,history_bad=%u,publication=0\n",
      audio_onset.seen?1u:0u,(unsigned long long)audio_onset.first_ms,
      (unsigned long long)audio_onset.span_ms,(unsigned long long)audio_onset.first_admitted,
      (unsigned long long)audio_onset.cutoff_ms,audio_onset.admission_advanced_after?1u:0u,
      upstream_history.bad?1u:0u);fflush(stderr);
    gboolean pass=upstream_safe&&input_stopped&&tail_quiesced&&
      (audio_recovery?clean&&session->state==C545D_SESSION_SEALED&&
        life->reason==C545D_E_AUDIO_SOURCE_LOSS&&c545d_epoch_recoverable(life):
        !clean&&session->state==C545D_SESSION_FAILED&&!c545d_epoch_recoverable(life));
    fprintf(stderr,"C545D_UPSTREAM_SAFE_STOP,mask=%u,closed=%u,pass=%u,publication=0\n",
      watchdog_mask,split.closed,pass?1u:0u);fflush(stderr);
    return pass;
  }
  if(ownership_recovery){
    gboolean pass=clean&&input_stopped&&tail_quiesced&&life->output_eos&&
      session->state==C545D_SESSION_SEALED&&life->reason==C545D_E_AUDIO_OWNERSHIP_LOSS&&c545d_epoch_recoverable(life);
    fprintf(stderr,"C545D_AUDIO_OWNERSHIP_RECOVERY_SEAL,qualified=%u,graphs_null=%u,closed=%u,pass=%u,publication=0\n",
      (guint)ownership_proven,(guint)(input_stopped&&tail_quiesced),split.closed,(guint)pass);fflush(stderr);
    return pass;
  }
  if(ownership_trial){
    gboolean pass=ownership_drained&&!clean&&session->state==C545D_SESSION_FAILED&&
      !c545d_epoch_recoverable(life)&&input_stopped&&tail_quiesced&&life->output_eos;
    fprintf(stderr,"C545D_AUDIO_OWNERSHIP_FIXTURE,cutoff=%u,graphs_null=%u,closed=%u,pass=%u,publication=0\n",
      (guint)ownership_proven,(guint)(input_stopped&&tail_quiesced),split.closed,(guint)pass);fflush(stderr);
    return pass;
  }
  if(stall_track<3){
    gboolean pass=stall_drained&&!clean&&session->state==C545D_SESSION_FAILED&&
      !c545d_epoch_recoverable(life)&&input_stopped&&tail_quiesced;
    /* Separate bounded admission progress from drain and graph teardown.
     * Numeric diagnostics only; the original acceptance predicate is unchanged. */
    guint progress_mask=0;
    for(guint k=0;k<3;k++)if(k!=stall_track&&sent[k]>stall_baseline[k])progress_mask|=1u<<k;
    fprintf(stderr,"C545D_NATIVE_STALL_PREDICATES,track=%u,injected=%u,drained=%u,progress_mask=%u,required_mask=%u,baseline=%llu/%llu/%llu,sent=%llu/%llu/%llu,clean=%u,session_failed=%u,recoverable=%u,input_null=%u,output_null=%u,guarded=%u,publication=0\n",
      stall_track,stall_injected?1u:0u,stall_drained?1u:0u,progress_mask,7u^(1u<<stall_track),
      (unsigned long long)stall_baseline[0],(unsigned long long)stall_baseline[1],(unsigned long long)stall_baseline[2],
      (unsigned long long)sent[0],(unsigned long long)sent[1],(unsigned long long)sent[2],
      clean?1u:0u,session->state==C545D_SESSION_FAILED?1u:0u,c545d_epoch_recoverable(life)?1u:0u,
      input_stopped?1u:0u,tail_quiesced?1u:0u,lead_enabled?1u:0u);
    fprintf(stderr,"C545D_NATIVE_STALL_FIXTURE,track=%u,mask=%u,closed=%u,pass=%u\n",
      stall_track,watchdog_mask,split.closed,pass?1u:0u);
    return pass;
  }
  return clean;
}

/* Run actual output-failure graph through the session driver as well.
 * The diagnostic result is NOT a successful graph/session. */
typedef struct {const gchar *path;StopPhase phase;guint graphs,probes;gboolean diagnostic;} OutputDriverTrial;
static gboolean output_driver_graph(C545dSession *s,uint64_t generation,gpointer data){
  OutputDriverTrial *d=data;d->graphs++;
  if(d->graphs!=1||generation!=1)return FALSE;
  d->diagnostic=run(d->path,FALSE,generation,s,!domain_phase(d->phase),NULL,d->phase);
  return d->diagnostic;
}
static gboolean output_driver_probe(GCancellable *cancel,gpointer data){
  (void)cancel;OutputDriverTrial *d=data;d->probes++;return FALSE;
}
static gboolean output_driver_trial(const gchar *path,StopPhase phase){
  C545dSession session={0};c545d_session_init(&session);
  OutputDriverTrial d={path,phase,0,0,FALSE};
  gboolean result=c545d_session_run(&session,output_driver_graph,output_driver_probe,NULL,&d,G_TIME_SPAN_SECOND,1);
  gboolean pass=!result&&d.diagnostic&&d.graphs==1&&!d.probes&&
    session.state==C545D_SESSION_FAILED&&session.epoch.generation==1&&!c545d_epoch_recoverable(&session.epoch);
  fprintf(stderr,"%s,graphs=%u,probes=%u,pass=%u,publication=0\n",
    domain_phase(phase)?"C545D_DOMAIN_CONFLICT_DRIVER":phase==LIVE_EOS_FAILURE?"C545D_LIVE_EOS_DRIVER":"C545D_OUTPUT_ERROR_DRIVER",d.graphs,d.probes,pass?1u:0u);
  fflush(stderr);c545d_session_clear(&session);return pass;
}

/* Fixture-specific transport endpoint, diagnostics and retry budget. */
static gboolean probe(GCancellable *cancel,gpointer data){
  (void)data;
  GSocketClient *client=g_socket_client_new();
  g_socket_client_set_enable_proxy(client,FALSE);
  g_socket_client_set_timeout(client,1);
  GSocketConnection *conn=g_socket_client_connect_to_host(client,"127.0.0.1",554,cancel,NULL);
  gboolean ok=conn!=NULL;
  if(conn){ok=g_io_stream_close(G_IO_STREAM(conn),NULL,NULL);g_object_unref(conn);}
  g_object_unref(client);return ok;
}

static void log_probe(uint64_t attempts,gboolean connected,uint32_t delay,gpointer data){
  (void)data;
  fprintf(stderr,"C545D_NATIVE_RECONNECT_ATTEMPT,attempt=%llu,connected=%u,delay_ms=%u\n",
    (unsigned long long)attempts,connected?1u:0u,delay);
  if(connected)
    fprintf(stderr,"C545D_NATIVE_RECONNECT_READY,failed=%llu,attempts=%llu\n",
      (unsigned long long)(attempts-1),(unsigned long long)attempts);
  fflush(stderr);
}

static C545dSessionRetry wait_recovery(C545dSession *s,guint delay,guint *attempts){
  C545dRetryPolicy policy={0};
  if(!c545d_retry_init(&policy,g_get_monotonic_time(),90*G_TIME_SPAN_SECOND,64,delay,4000))
    return C545D_RETRY_FAILED;
  C545dSessionRetry result=c545d_session_retry(s,&policy,probe,log_probe,NULL);
  *attempts=(guint)policy.attempts;
  return result;
}
/* Independent CI stop arm after both servers have exited. Synchronize on
 * actual backoff entry, not a guessed sleep; use the maximum fixture delay. */
typedef struct {C545dSession *s;gboolean observed;gint64 requested_at;} StopTrial;
static gpointer stop_thread(gpointer arg){
  StopTrial *t=arg;C545dSession *s=t->s;
  gint64 deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
  g_mutex_lock(&s->lock);
  while(!s->waiting&&!s->stopped)
    if(!g_cond_wait_until(&s->cond,&s->lock,deadline))break;
  t->observed=s->waiting;g_mutex_unlock(&s->lock);
  t->requested_at=g_get_monotonic_time();c545d_session_request_stop(s,s->id);return NULL;
}
static gboolean stop_trial(void){
  C545dSession s={0};c545d_session_init(&s);
  StopTrial t={&s,FALSE,0};
  GThread *thread=g_thread_new("stop-fixture",stop_thread,&t);
  guint n=0;C545dSessionRetry rc=wait_recovery(&s,4000,&n);
  gint64 returned=g_get_monotonic_time();g_thread_join(thread);
  gint64 elapsed=returned-t.requested_at;
  gboolean backoff=t.observed&&rc==C545D_RETRY_STOPPED&&n==1&&elapsed>=0&&elapsed<=G_TIME_SPAN_SECOND;
  /* Once stopped, a fresh retry call must not issue another probe. */
  guint again=99;gboolean latched=wait_recovery(&s,250,&again)==C545D_RETRY_STOPPED&&again==0;
  /* Exercise actual GIO API with a pre-cancelled token. No claim about
   * cancellation of an in-flight DNS/TCP operation on a physical network. */
  GSocketClient *client=g_socket_client_new();GError *err=NULL;
  g_socket_client_set_enable_proxy(client,FALSE);g_socket_client_set_timeout(client,1);
  GSocketConnection *conn=g_socket_client_connect_to_host(client,"127.0.0.1",554,s.cancel,&err);
  gboolean cancelled=!conn&&g_error_matches(err,G_IO_ERROR,G_IO_ERROR_CANCELLED);
  if(conn){g_io_stream_close(G_IO_STREAM(conn),NULL,NULL);g_object_unref(conn);}
  g_clear_error(&err);g_object_unref(client);
  /* Exercise the already-latched cancellation at the actual resume gate.
   * The fixture has no active recording graph; this is not an EOS test. */
  s.epoch=(C545dEpochGate){.generation=1,.phase=C545D_E_SEALED,.reason=C545D_E_TRANSPORT};
  gboolean resume_blocked=!c545d_session_resume(&s,2)&&s.epoch.generation==1&&s.epoch.stop_latched&&!c545d_epoch_recoverable(&s.epoch);
  fprintf(stderr,"C545D_NATIVE_STOP_RESUME_GATE,blocked=%u,generation=%llu\n",resume_blocked?1u:0u,(unsigned long long)s.epoch.generation);
  c545d_session_clear(&s);
  printf("C545D_NATIVE_STOP_TRIAL,backoff=%u,attempts=%u,latched=%u,pre_cancel=%u,latency_us=%lld\n",
    backoff?1u:0u,n,latched?1u:0u,cancelled?1u:0u,(long long)elapsed);
  return backoff&&latched&&cancelled&&resume_blocked;
}

/* Stop after an actual successful loopback probe, before epoch advancement. */
static gboolean stop_ready_trial(const gchar *path){
  if(g_file_test(path,G_FILE_TEST_EXISTS))return FALSE;
  C545dSession stop={0};c545d_session_init(&stop);
  guint attempts=0;
  gboolean ready=wait_recovery(&stop,250,&attempts)==C545D_RETRY_READY;
  gboolean blocked=FALSE;
  if(ready){
    checkpoint("retry_stop_ready");
    gint64 deadline=g_get_monotonic_time()+10*G_TIME_SPAN_SECOND;
    while(!g_file_test(path,G_FILE_TEST_EXISTS)&&g_get_monotonic_time()<deadline)g_usleep(1000);
    if(g_file_test(path,G_FILE_TEST_EXISTS)){
      c545d_session_request_stop(&stop,stop.id);
      stop.epoch=(C545dEpochGate){.generation=1,.phase=C545D_E_SEALED,.reason=C545D_E_TRANSPORT};
      blocked=!c545d_session_resume(&stop,2)&&stop.epoch.generation==1&&
        stop.epoch.stop_latched&&!c545d_epoch_recoverable(&stop.epoch);
    }
  }
  c545d_session_clear(&stop);
  fprintf(stderr,"C545D_NATIVE_RETRY_READY_STOP,ready=%u,blocked=%u,attempts=%u\n",
    ready?1u:0u,blocked?1u:0u,attempts);
  return ready&&blocked;
}

static gboolean census(guint epoch){
  if(!frozen_modules(epoch))return FALSE;
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD handles=0;
  m.cb=sizeof m;
  if(!GetProcessHandleCount(GetCurrentProcess(),&handles)||
     !GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m))return FALSE;
  fprintf(stderr,"C545D_NATIVE_EPOCH_RESOURCE,epoch=%u,pid=%lu,handles=%lu,private=%llu,working_set=%llu\n",
    epoch,(unsigned long)GetCurrentProcessId(),(unsigned long)handles,
    (unsigned long long)m.PrivateUsage,(unsigned long long)m.WorkingSetSize);
  fflush(stderr);return TRUE;
}
static gboolean epoch(const gchar *path,guint n,C545dSession *session,gboolean multi,const gchar *stop_path){
  if(multi&&n!=3)return FALSE;
  if(!proof_selftest()||!au_proof_selftest())return FALSE;
  fprintf(stderr,"C545D_NATIVE_AU_SELFTEST_PASS,negative=11,wrap=1\n");fflush(stderr);
  puts("C545D_NATIVE_START_PROOF_SELFTEST_PASS,negative=9,wrap=1");
  if(!run(path,n<3,n,session,multi,stop_path,STOP_AFTER_SPLIT)||!census(n)){c545d_epoch_fail(&session->epoch);return FALSE;}
  puts("C545D_NATIVE_SR_LATCH_RECOVERY_EPOCH_PASS,tracks=3,rtsp=1,eos=1,real_camera=0,production_integrated=0");
  fprintf(stderr,"C545D_NATIVE_SAME_PROCESS_DONE,epoch=%u,pid=%lu\n",n,(unsigned long)GetCurrentProcessId());
  fflush(stderr);return TRUE;
}
typedef struct {
  const gchar *paths[3],*stop_path;
  gboolean multi;
} RecoveryFixture;

static gboolean recovery_graph(C545dSession *session,uint64_t generation,gpointer data){
  RecoveryFixture *fixture=data;
  if(generation>G_N_ELEMENTS(fixture->paths))return FALSE;
  if(generation>1){
    fprintf(stderr,"C545D_NATIVE_GATE_RESUME,generation=%llu,ready=1,publication=0\n",
      (unsigned long long)generation);fflush(stderr);
  }
  gboolean final=generation==G_N_ELEMENTS(fixture->paths);
  return epoch(fixture->paths[generation-1],(guint)generation,session,fixture->multi&&final,
    final?fixture->stop_path:NULL);
}

typedef struct {
  C545dSession *session;
  const gchar *paths[3],*stop_path,*verified_source,*verified_source_second;
  guint graphs,expected_graphs;
  gboolean initial_startup,ownership_recovery;
} AudioRecoveryFixture;

static gboolean audio_recovery_stopped(AudioRecoveryFixture *fixture){
  if(g_file_test(fixture->stop_path,G_FILE_TEST_EXISTS))
    c545d_session_request_stop(fixture->session,fixture->session->id);
  return c545d_session_stopped(fixture->session);
}

/* The rejected handoff has a measured 156ms NULL-to-PLAY interval but no
 * stage attribution. Keep a bounded common Windows uptime trace only for
 * that hosted negative arm; no media operations or retry-policy changes. */
static void fallback_timing(guint64 generation,const char *stage){
  if(!g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER_REJECT"),"1")){
    fprintf(stderr,"C545D_FALLBACK_TIMING,generation=%llu,stage=%s,tick_ms=%llu,publication=0\n",
      (unsigned long long)generation,stage,(unsigned long long)GetTickCount64());fflush(stderr);
  }
}
static gboolean audio_recovery_probe(GCancellable *cancel,gpointer data){
  AudioRecoveryFixture *fixture=data;
  /* The parent independently verifies old media, then starts the new
   * synthetic source. The old listening socket is not a recovery signal. */
  const gchar *ready=fixture->graphs==1?fixture->verified_source:fixture->verified_source_second;
  if(audio_recovery_stopped(fixture))return FALSE;
  /* The ownership arm keeps its source process alive and records the old
   * sealed-file hash in the owner before retry. No parent-ready handshake. */
  gboolean postclaim=!g_strcmp0(g_getenv("C545D_CI_WORKER_POSTCLAIM_RETRY"),"1")&&fixture->graphs==2;
  if((!fixture->ownership_recovery||postclaim)&&(!ready||!g_file_test(ready,G_FILE_TEST_IS_REGULAR)))
    return FALSE;
  fallback_timing(fixture->graphs+1,"probe_begin");
  gboolean connected=probe(cancel,NULL);
  fallback_timing(fixture->graphs+1,"probe_end");
  return !audio_recovery_stopped(fixture)&&connected;
}

static gboolean audio_recovery_graph(C545dSession *session,uint64_t generation,gpointer data){
  AudioRecoveryFixture *fixture=data;
  if(audio_recovery_stopped(fixture))return TRUE;
  if(generation!=fixture->graphs+1||generation>fixture->expected_graphs||
     generation>G_N_ELEMENTS(fixture->paths)||!fixture->paths[generation-1])return FALSE;
  fixture->graphs++;
  StopPhase phase=generation==fixture->expected_graphs?AUDIO_LOSS_RESTORED:
    fixture->initial_startup?AUDIO_STARTUP_RETRY:fixture->ownership_recovery?AUDIO_OWNERSHIP_RECOVER:AUDIO_LOSS_RECOVER;
  fprintf(stderr,"C545D_AUDIO_RECOVERY_GRAPH,generation=%llu,pid=%lu\n",
    (unsigned long long)generation,(unsigned long)GetCurrentProcessId());fflush(stderr);
  fallback_timing(generation,"graph_begin");
  if(!run(fixture->paths[generation-1],FALSE,generation,session,TRUE,fixture->stop_path,phase))return FALSE;
  fallback_timing(generation,"graph_return");
  if(!census((guint)generation))return FALSE;
  fallback_timing(generation,"census_end");
  if(generation==1&&fixture->ownership_recovery&&fixture->expected_graphs==3&&
     !g_strcmp0(g_getenv("C545D_CI_WORKER_POSTCLAIM_RETRY"),"1")&&session->epoch.generation==2&&
     session->state==C545D_SESSION_SEALED&&session->epoch.reason==C545D_E_TRANSPORT&&c545d_epoch_recoverable(&session->epoch)){
    fixture->graphs=2;return census(2);
  }
  if(generation==1&&fixture->ownership_recovery&&
     !g_strcmp0(g_getenv("C545D_CI_WORKER_TRANSFER"),"1")&&session->epoch.generation==2&&
     session->state==C545D_SESSION_STOPPED){
    fixture->graphs=2;return census(2);
  }
  if(generation<fixture->expected_graphs&&fixture->initial_startup){
    if(session->epoch.phase!=C545D_E_EMPTY_AUDIO_ABORT||!session->audio_episode||
       !c545d_epoch_recoverable(&session->epoch))return FALSE;
    fprintf(stderr,"C545D_INITIAL_AUDIO_EMPTY,pid=%lu,generation=%llu,recoverable=1,publication=0\n",
      (unsigned long)GetCurrentProcessId(),(unsigned long long)generation);fflush(stderr);
  }else if(generation==1&&c545d_epoch_recoverable(&session->epoch)){
    if(fixture->ownership_recovery){
      if(session->epoch.reason!=C545D_E_AUDIO_OWNERSHIP_LOSS||!ownership_fragment_count_ok(session->epoch.closed_fragments))return FALSE;
      gchar *dir=g_path_get_dirname(fixture->paths[0]);
      gchar *prefix=g_build_filename(dir,"segment-",NULL);
      for(guint id=0;id<session->epoch.closed_fragments;id++){
        guint64 hash_start=GetTickCount64();
        gchar *sum=closed_fixture_hash(prefix,id);
        if(!sum){g_free(prefix);g_free(dir);return FALSE;}
        fprintf(stderr,"C545D_AUDIO_OWNERSHIP_OLD_HASH,");
        if(session->epoch.closed_fragments>1)fprintf(stderr,"id=%u,",id);
        fprintf(stderr,"sha256=%s,snapshot_ms=%llu,publication=0\n",
          sum,(unsigned long long)(GetTickCount64()-hash_start));
        g_free(sum);
      }
      g_free(prefix);g_free(dir);fflush(stderr);
    }
    fallback_timing(generation,"old_seal_ready");
    fprintf(stderr,"C545D_AUDIO_RECOVERY_OLD_SEALED,pid=%lu,closed=%llu\n",
      (unsigned long)GetCurrentProcessId(),(unsigned long long)session->epoch.closed_fragments);
    fflush(stderr);
  }
  return TRUE;
}

static gboolean audio_recovery_trial(const gchar *root,gboolean initial_startup,gboolean repeat_startup,gboolean ownership_recovery){
  C545dSession session={0};c545d_session_init(&session);
  gchar *old=g_build_filename(root,"old","segment-%010d.mp4",NULL);
  gchar *restored=g_build_filename(root,"restored","segment-%010d.mp4",NULL);
  gchar *stop=g_build_filename(root,"stop.request",NULL);
  gchar *ready=g_build_filename(root,"verified-source.ready",NULL);
  gchar *ready_second=g_build_filename(root,"verified-source-2.ready",NULL);
  gchar *still_absent=g_build_filename(root,"still-absent","segment-%010d.mp4",NULL);
  gboolean postclaim=ownership_recovery&&!g_strcmp0(g_getenv("C545D_CI_WORKER_POSTCLAIM_RETRY"),"1");
  gchar *fresh=g_build_filename(root,"postclaim-restored","segment-%010d.mp4",NULL);
  AudioRecoveryFixture fixture={&session,{old,repeat_startup?still_absent:restored,postclaim?fresh:repeat_startup?restored:NULL},
    stop,ready,ready_second,0,(repeat_startup||postclaim)?3u:2u,initial_startup,ownership_recovery};
  gboolean ok=proof_selftest()&&au_proof_selftest()&&census(0)&&
    c545d_session_run(&session,audio_recovery_graph,audio_recovery_probe,log_probe,&fixture,
      90*G_TIME_SPAN_SECOND,64);
  ok=ok&&fixture.graphs==fixture.expected_graphs&&session.epoch.generation==fixture.expected_graphs&&
    session.state==C545D_SESSION_STOPPED&&session.epoch.reason==C545D_E_OPERATOR&&
    session.epoch.phase==C545D_E_SEALED&&session.epoch.stop_latched&&
    !c545d_epoch_recoverable(&session.epoch);
  fprintf(stderr,"C545D_AUDIO_RECOVERY_TERMINAL,pid=%lu,graphs=%u,pass=%u\n",
    (unsigned long)GetCurrentProcessId(),fixture.graphs,ok?1u:0u);fflush(stderr);
  c545d_session_clear(&session);
  g_free(old);g_free(restored);g_free(stop);g_free(ready);g_free(ready_second);g_free(still_absent);g_free(fresh);
  return ok;
}

int main(int argc,char **argv){
  if((argc!=2&&argc!=3)||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  if(argc==3){
    if(!g_strcmp0(argv[2],"--audio-auto-recovery")||!g_strcmp0(argv[2],"--audio-startup-recovery")||
       !g_strcmp0(argv[2],"--audio-startup-repeat")||!g_strcmp0(argv[2],"--audio-ownership-recovery")){
      /* Hosted comparison only; configure before this process's first
       * stderr operation. All existing explicit flushes stay in place. */
      static char recovery_stderr[128*1024];
      gboolean buffered=!g_strcmp0(g_getenv("C545D_CI_BUFFER_REJECT_LOGS"),"1");
      if(buffered){
        if(g_strcmp0(argv[2],"--audio-ownership-recovery")||
           g_strcmp0(g_getenv("C545D_CI_FAST_REJECT"),"1")||
           setvbuf(stderr,recovery_stderr,_IOFBF,sizeof recovery_stderr)!=0)return 8;
        fprintf(stderr,"C545D_REJECT_LOG_BUFFER,enabled=1,bytes=%u,explicit_flush=1,publication=0\n",(guint)sizeof recovery_stderr);
        if(fflush(stderr)!=0)return 8;
      }
      gst_init(NULL,NULL);
      if(!g_strcmp0(g_getenv("C545D_CI_INDEPENDENT_SOURCE"),"1")&&!retained_source_contract())return 8;
      gboolean repeat=!g_strcmp0(argv[2],"--audio-startup-repeat");
      gboolean ok=audio_recovery_trial(argv[1],repeat||!g_strcmp0(argv[2],"--audio-startup-recovery"),repeat,
        !g_strcmp0(argv[2],"--audio-ownership-recovery"));
      if(!refused_finish())ok=FALSE;
      gst_deinit();
      if(buffered){
        gboolean flushed=fflush(stderr)==0&&!ferror(stderr);
        fprintf(stderr,"C545D_REJECT_LOG_BUFFER_END,write_ok=%u,publication=0\n",flushed?1u:0u);
        ok=ok&&flushed&&fflush(stderr)==0&&!ferror(stderr);
      }
      return ok?0:8;
    }
    if(!g_strcmp0(argv[2],"--stop-retry-ready")){
      gst_init(NULL,NULL);
      gboolean ok=frozen_modules(3)&&stop_ready_trial(argv[1]);
      gst_deinit();
      return ok?0:6;
    }
    StopPhase phase=STOP_AFTER_SPLIT;
    if(!g_strcmp0(argv[2],"--stop-before-clock"))phase=STOP_BEFORE_CLOCK;
    else if(!g_strcmp0(argv[2],"--stop-startup-drain"))phase=STOP_STARTUP_DRAIN;
    else if(!g_strcmp0(argv[2],"--stop-before-split"))phase=STOP_BEFORE_SPLIT;
    else if(!g_strcmp0(argv[2],"--stall-left"))phase=STALL_LEFT;
    else if(!g_strcmp0(argv[2],"--stall-right"))phase=STALL_RIGHT;
    else if(!g_strcmp0(argv[2],"--stall-audio"))phase=STALL_AUDIO;
    else if(!g_strcmp0(argv[2],"--stall-audio-hourly"))phase=STALL_AUDIO_HOURLY;
    else if(!g_strcmp0(argv[2],"--audio-ownership-stop"))phase=AUDIO_OWNERSHIP_STOP;
    else if(!g_strcmp0(argv[2],"--audio-ownership-boundary"))phase=AUDIO_OWNERSHIP_BOUNDARY;
    else if(!g_strcmp0(argv[2],"--upstream-observe"))phase=UPSTREAM_OBSERVE;
    else if(!g_strcmp0(argv[2],"--output-error-first"))phase=OUTPUT_ERROR_FIRST;
    else if(!g_strcmp0(argv[2],"--output-error-second"))phase=OUTPUT_ERROR_SECOND;
    else if(!g_strcmp0(argv[2],"--domain-conflict"))phase=DOMAIN_CONFLICT;
    else if(!g_strcmp0(argv[2],"--domain-duration"))phase=DOMAIN_DURATION;
    else if(!g_strcmp0(argv[2],"--domain-caps"))phase=DOMAIN_CAPS;
    else if(!g_strcmp0(argv[2],"--clock-gap"))phase=CLOCK_GAP;
    else if(!g_strcmp0(argv[2],"--clock-range"))phase=CLOCK_RANGE;
    else if(!g_strcmp0(argv[2],"--live-eos-failure"))phase=LIVE_EOS_FAILURE;
    else if(g_strcmp0(argv[2],"--multi-final")&&g_strcmp0(argv[2],"--operator-stop-final"))return 2;
    if(phase==OUTPUT_ERROR_FIRST||phase==OUTPUT_ERROR_SECOND||domain_phase(phase)||phase==LIVE_EOS_FAILURE){
      gchar *path=g_build_filename(argv[1],"segment-%010d.mp4",NULL);
      gst_init(NULL,NULL);
      gboolean ok=census(0)&&output_driver_trial(path,phase)&&census(3);
      gst_deinit();g_free(path);return ok?0:5;
    }
    if(phase!=STOP_AFTER_SPLIT){
      gchar *path=g_build_filename(argv[1],"segment-%010d.mp4",NULL);
      gchar *request=phase<STALL_LEFT?g_build_filename(argv[1],"stop.request",NULL):NULL;
      C545dSession session={0};c545d_session_init(&session);
      gst_init(NULL,NULL);
      gboolean ok=c545d_epoch_begin(&session.epoch,3)&&census(0)&&
        run(path,FALSE,3,&session,phase!=STALL_AUDIO_HOURLY,request,phase)&&
        (phase>=STALL_LEFT||session.epoch.stop_latched)&&
        !c545d_epoch_recoverable(&session.epoch)&&census(3);
      c545d_session_clear(&session);
      gst_deinit();g_free(path);g_free(request);
      fprintf(stderr,"C545D_NATIVE_STOP_PHASE,phase=%u,pass=%u\n",(guint)phase,ok?1u:0u);
      return ok?0:5;
    }
  }
  if(argc==2&&!g_strcmp0(argv[1],"--boundary-test")){
    gst_init(NULL,NULL);
    gboolean ok=frozen_modules(3)&&boundary_trials();
    gst_deinit();return ok?0:7;
  }
  gboolean multi=argc==3;
  gboolean external_stop=multi&&!g_strcmp0(argv[2],"--operator-stop-final");
  /* This trial cancels retry backoff and checks the resume gate. The
   * stop.request path below is separate and only used in the final epoch. */
  if(!g_strcmp0(argv[1],"--stop-test")){
    if(multi)return 2;
    gst_init(NULL,NULL);gboolean ok=frozen_modules(3)&&stop_trial();gst_deinit();return ok?0:4;
  }
  gchar *first=g_build_filename(argv[1],"fault","segment-%010d.mp4",NULL);
  gchar *second=g_build_filename(argv[1],"fault2","segment-%010d.mp4",NULL);
  gchar *third=g_build_filename(argv[1],"normal","segment-%010d.mp4",NULL);
  gchar *stop_path=external_stop?g_build_filename(argv[1],"normal","stop.request",NULL):NULL;
  setvbuf(stdout,NULL,_IONBF,0);checkpoint("gst_init_begin");gst_init(NULL,NULL);checkpoint("gst_init_end");
  C545dSession stop={0};c545d_session_init(&stop);
  RecoveryFixture fixture={{first,second,third},stop_path,multi};
  gboolean ok=census(0)&&c545d_session_run(&stop,recovery_graph,probe,log_probe,&fixture,
    90*G_TIME_SPAN_SECOND,64);
  if(ok)ok=stop.epoch.phase==C545D_E_SEALED&&stop.epoch.generation==3&&
    stop.epoch.stop_latched&&!c545d_epoch_recoverable(&stop.epoch);
  c545d_session_clear(&stop);
  checkpoint("gst_deinit_begin");gst_deinit();checkpoint("gst_deinit_end");
  g_free(first);g_free(second);g_free(third);g_free(stop_path);
  if(!ok)return 3;
  fprintf(stderr,"C545D_NATIVE_SR_LATCH_AUTORECOVERY_PASS,epochs=3,gst_init=1,gst_deinit=1,external_server_ready=0,real_camera=0\n");
  fflush(stderr);return 0;
}
