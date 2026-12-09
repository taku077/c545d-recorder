/* Hosted Windows CI only: actual loopback RTSP/TCP, synthetic PCMA.
 * No recorder change, no live camera, no MP4 or cross-track clock proof.
 * Shift only the NTP field of observed audio SRs after the first.
 * Independently join sender RTP/PCM, outgoing SR and received SR metadata.
 */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtsp-server/rtsp-server.h>
#include <stdio.h>
#include "c545d_audio_identity_ci.h"
#include "c545d_reference_normalize_ci.h"
#include "c545d_native_sr_observe_ci.h"
#define N 200u
#define TARGET 160u
#define REPORT_LIMIT 16u
#define SHIFT_NS G_GUINT64_CONSTANT(12111000)
typedef struct { guint32 ssrc,tick; guint16 seq; guint8 pcm[640]; } SourcePacket;
typedef struct { SrRow original,wire; } SourceReport;
typedef struct { guint id; guint64 ref,pts; } RawRow;
static GMutex lock;
static SourcePacket packets[N];
static SourceReport reports[REPORT_LIMIT];
static guint packet_count,report_count,marker_count,attach_count,prepared_count,errors;
static RawRow raw[TARGET];
static guint raw_count;
static void fail_source(void){g_mutex_lock(&lock);errors++;g_mutex_unlock(&lock);}
static gint16 expand_alaw(guint8 a){
  guint u=a^0x55u,seg=(u>>4)&7u;gint value=(gint)((u&15u)<<4);
  if(!seg)value+=8;else{value+=0x108;if(seg>1)value<<=seg-1;}
  return (gint16)((u&0x80u)?value:-value);
}
static GstPadProbeReturn mark_audio(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;(void)data;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstMapInfo m;
  guint id;
  g_mutex_lock(&lock);id=marker_count++;g_mutex_unlock(&lock);
  if(!b||id>=N){fail_source();return GST_PAD_PROBE_DROP;}
  b=gst_buffer_make_writable(b);GST_PAD_PROBE_INFO_DATA(info)=b;
  if(!b||!gst_buffer_map(b,&m,GST_MAP_WRITE)){fail_source();return GST_PAD_PROBE_DROP;}
  gboolean ok=c545d_audio_id_fill(m.data,m.size,id)!=0;
  gst_buffer_unmap(b,&m);if(!ok){fail_source();return GST_PAD_PROBE_DROP;}
  return GST_PAD_PROBE_OK;
}
static void source_packet(GstBuffer *b){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;SourcePacket row={0};
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r)){fail_source();return;}
  gboolean ok=gst_rtp_buffer_get_payload_type(&r)==8&&gst_rtp_buffer_get_payload_len(&r)==320;
  if(ok){
    row.ssrc=gst_rtp_buffer_get_ssrc(&r);row.tick=gst_rtp_buffer_get_timestamp(&r);row.seq=gst_rtp_buffer_get_seq(&r);
    const guint8 *data=gst_rtp_buffer_get_payload(&r);
    for(guint j=0;j<320;j++)GST_WRITE_UINT16_LE(row.pcm+2*j,(guint16)expand_alaw(data[j]));
  }
  gst_rtp_buffer_unmap(&r);
  gint id=ok?c545d_audio_id_read(row.pcm,sizeof row.pcm):-1;
  g_mutex_lock(&lock);
  guint i=packet_count;
  if(!ok||id<0||(guint)id!=i||i>=N||
     (i&&(row.ssrc!=packets[i-1].ssrc||row.tick-packets[i-1].tick!=320u||
       (guint16)(row.seq-packets[i-1].seq)!=1u)))errors++;
  else {packets[i]=row;packet_count++;}
  g_mutex_unlock(&lock);
}
static GstPadProbeReturn pay_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;(void)data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)source_packet(GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)source_packet(gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean outgoing_sr(GObject *session,GstBuffer *b,gboolean early,gpointer data){
  (void)session;(void)early;(void)data;
  GstRTCPBuffer rtcp=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(!b||!gst_rtcp_buffer_validate(b)||!gst_rtcp_buffer_map(b,GST_MAP_READWRITE,&rtcp)){fail_source();return FALSE;}
  g_mutex_lock(&lock);
  if(gst_rtcp_buffer_get_first_packet(&rtcp,&p))do{
    if(gst_rtcp_packet_get_type(&p)!=GST_RTCP_TYPE_SR)continue;
    guint32 ssrc,tick,pc,oc;guint64 ntp;
    gst_rtcp_packet_sr_get_sender_info(&p,&ssrc,&ntp,&tick,&pc,&oc);
    guint i=report_count;
    guint64 shift=i?gst_util_uint64_scale(SHIFT_NS,G_GUINT64_CONSTANT(1)<<32,GST_SECOND):0;
    if(i>=REPORT_LIMIT||ntp<=shift||(i&&ssrc!=reports[0].wire.ssrc)){errors++;continue;}
    SourceReport row={{ssrc,tick,ntp,0,0},{ssrc,tick,ntp-shift,0,0}};
    if(shift)gst_rtcp_packet_sr_set_sender_info(&p,ssrc,ntp-shift,tick,pc,oc);
    guint32 a,t,x,y;guint64 n;
    gst_rtcp_packet_sr_get_sender_info(&p,&a,&n,&t,&x,&y);
    if(a!=ssrc||t!=tick||x!=pc||y!=oc||n!=ntp-shift){errors++;continue;}
    reports[i]=row;report_count++;
  }while(gst_rtcp_packet_move_to_next(&p));
  g_mutex_unlock(&lock);gst_rtcp_buffer_unmap(&rtcp);
  return FALSE; /* preserve stock regular RTCP scheduling/suppression policy */
}
static void prepared(GstRTSPMedia *media,gpointer unused){
  (void)unused;
  GstRTSPStream *stream=gst_rtsp_media_get_stream(media,0);
  GObject *session=stream?gst_rtsp_stream_get_rtpsession(stream):NULL;
  gboolean ok=session&&g_object_class_find_property(G_OBJECT_GET_CLASS(session),"rtcp-min-interval")&&
    g_signal_lookup("on-sending-rtcp",G_OBJECT_TYPE(session));
  guint64 actual=0;
  if(ok){
    g_object_set(session,"rtcp-min-interval",(guint64)GST_SECOND,NULL);
    g_object_get(session,"rtcp-min-interval",&actual,NULL);
    ok=actual==GST_SECOND&&g_signal_connect(session,"on-sending-rtcp",G_CALLBACK(outgoing_sr),NULL)!=0;
  }
  g_mutex_lock(&lock);if(ok)prepared_count++;else errors++;g_mutex_unlock(&lock);
  g_print("C545D_RTSP_AUDIO_SR_SENDER,attached=%u,min_interval_ns=%llu\n",(guint)ok,(unsigned long long)actual);
  if(session)g_object_unref(session);
}
static void configure(GstRTSPMediaFactory *factory,GstRTSPMedia *media,gpointer unused){
  (void)factory;(void)unused;
  GstElement *bin=gst_rtsp_media_get_element(media);
  GstElement *marker=bin?gst_bin_get_by_name_recurse_up(GST_BIN(bin),"mark"):NULL;
  GstElement *pay=bin?gst_bin_get_by_name_recurse_up(GST_BIN(bin),"pay0"):NULL;
  GstPad *a=marker?gst_element_get_static_pad(marker,"src"):NULL,*b=pay?gst_element_get_static_pad(pay,"src"):NULL;
  gboolean ok=a&&b&&gst_pad_add_probe(a,GST_PAD_PROBE_TYPE_BUFFER,mark_audio,NULL,NULL)&&
    gst_pad_add_probe(b,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,pay_probe,NULL,NULL);
  if(ok)g_signal_connect(media,"prepared",G_CALLBACK(prepared),NULL);
  g_mutex_lock(&lock);if(ok)attach_count++;else errors++;g_mutex_unlock(&lock);
  if(a)gst_object_unref(a);if(b)gst_object_unref(b);
  if(marker)gst_object_unref(marker);if(pay)gst_object_unref(pay);if(bin)gst_object_unref(bin);
}
static gpointer server_loop(gpointer loop){g_main_loop_run(loop);return NULL;}
static gboolean inspect_raw(GstSample *s){
  GstBuffer *b=s?gst_sample_get_buffer(s):NULL;
  GstMapInfo m;NtpAudit audit;
  if(!b||GST_BUFFER_DURATION(b)!=40*GST_MSECOND||!GST_BUFFER_PTS_IS_VALID(b)||
     GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
     audit_ntp(b,&audit)!=RT_OK||!gst_buffer_map(b,&m,GST_MAP_READ))return FALSE;
  gint id=c545d_audio_id_read(m.data,m.size);
  gboolean ok=id>=0;
  g_mutex_lock(&lock);
  if(ok)ok=(guint)id<packet_count&&m.size==sizeof packets[0].pcm&&
    !memcmp(m.data,packets[id].pcm,m.size);
  g_mutex_unlock(&lock);gst_buffer_unmap(b,&m);
  if(!ok||raw_count>=TARGET)return FALSE;
  if(raw_count&&((guint)id!=raw[raw_count-1].id+1||GST_BUFFER_PTS(b)<=raw[raw_count-1].pts))return FALSE;
  GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstReferenceTimestampMeta *ref=gst_buffer_get_reference_timestamp_meta(b,caps);
  raw[raw_count++]=(RawRow){(guint)id,ref?ref->timestamp:GST_CLOCK_TIME_NONE,GST_BUFFER_PTS(b)};
  gst_caps_unref(caps);return TRUE;
}
/* All sender/receiver observations inspected after client NULL. The
 * old and shifted categories must be distinguishable by actual SR projection.
 * No claim of true capture time: original SR may have its own error. */
static gboolean verify(SrState *sr){
  gboolean ok=raw_count==TARGET&&!errors&&attach_count==1&&prepared_count==1&&
    report_count>=2&&report_count<=REPORT_LIMIT&&sr->total<=SR_CAP&&!sr->invalid&&!sr->failed;
  guint joined[REPORT_LIMIT]={0},old=0,shifted=0,missing=0,unknown=0,transition=0,following=0;
  guint prior_kind=0;guint64 prior_ref=0;
  for(guint i=0;i<report_count;i++){
    for(guint j=0;j<sr->total&&j<SR_CAP;j++){
      SrRow *v=&sr->rows[j],*w=&reports[i].wire;
      if(v->session==0&&v->ssrc==w->ssrc&&v->tick==w->tick&&v->ntp==w->ntp)joined[i]++;
    }
    g_print("C545D_RTSP_AUDIO_SR_REPORT,index=%u,ssrc=%u,tick=%u,original_ntp=%llu,wire_ntp=%llu,joined=%u\n",
      i,reports[i].wire.ssrc,reports[i].wire.tick,(unsigned long long)reports[i].original.ntp,
      (unsigned long long)reports[i].wire.ntp,joined[i]);
    if(joined[i]>1)ok=FALSE;
  }
  for(guint i=0;i<raw_count;i++){
    RawRow *v=&raw[i];guint kind=0;
    if(!GST_CLOCK_TIME_IS_VALID(v->ref)){missing++;if(prior_kind)ok=FALSE;continue;}
    if(v->id>=packet_count){ok=FALSE;break;}
    SourcePacket *q=&packets[v->id];
    for(guint j=0;j<report_count;j++){
      guint64 projected=0;
      if(joined[j]==1&&reports[j].wire.ssrc==q->ssrc&&sr_project_rate(&reports[j].wire,q->tick,8000,&projected)&&
          rt_distance(projected,v->ref)<=3)kind|=j?2u:1u;
    }
    if(kind==1)old++;else if(kind==2)shifted++;else{unknown++;ok=FALSE;}
    if(prior_kind==1&&kind==2){
      transition++;
      g_print("C545D_RTSP_AUDIO_SR_EDGE,id=%u,ref_delta_ns=%lld,pts_delta_ns=%llu\n",
        v->id,(long long)((gint64)v->ref-(gint64)prior_ref),(unsigned long long)(v->pts-raw[i-1].pts));
    }
    if(transition&&prior_kind==2&&kind==2&&v->ref>prior_ref&&v->ref-prior_ref==40*GST_MSECOND)following++;
    if(prior_kind==2&&kind==1)ok=FALSE;
    prior_kind=kind;prior_ref=v->ref;
  }
  g_print("C545D_RTSP_AUDIO_SR_CENSUS,source_packets=%u,raw=%u,old=%u,shifted=%u,missing_prefix=%u,unknown=%u,transition=%u,following=%u,errors=%u\n",
    packet_count,raw_count,old,shifted,missing,unknown,transition,following,errors);
  return ok&&old>=2&&shifted>=3&&transition==1&&following>=2&&!unknown;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);g_mutex_init(&lock);
  GstRTSPServer *server=gst_rtsp_server_new();gst_rtsp_server_set_address(server,"127.0.0.1");
  gst_rtsp_server_set_service(server,"15556");
  GstRTSPMountPoints *mounts=gst_rtsp_server_get_mount_points(server);
  GstRTSPMediaFactory *factory=gst_rtsp_media_factory_new();
  gst_rtsp_media_factory_set_protocols(factory,GST_RTSP_LOWER_TRANS_TCP);
  gst_rtsp_media_factory_set_launch(factory,"( audiotestsrc is-live=true num-buffers=200 samplesperbuffer=320 ! audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! identity name=mark ! alawenc ! rtppcmapay name=pay0 pt=8 )");
  g_signal_connect(factory,"media-configure",G_CALLBACK(configure),NULL);
  gst_rtsp_mount_points_add_factory(mounts,"/audio",factory);g_object_unref(mounts);
  guint token=gst_rtsp_server_attach(server,NULL);if(!token){g_object_unref(server);return 3;}
  GMainLoop *loop=g_main_loop_new(NULL,FALSE);GThread *thread=g_thread_new("server",server_loop,loop);
  GError *err=NULL;SrState sr={0};g_mutex_init(&sr.lock);
  GstElement *client=gst_parse_launch("rtspsrc name=src location=rtsp://127.0.0.1:15556/audio protocols=tcp latency=750 drop-on-latency=true add-reference-timestamp-meta=true ! application/x-rtp,media=audio ! queue max-size-buffers=400 max-size-bytes=4194304 max-size-time=3000000000 ! decodebin ! audioconvert ! audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! appsink name=sink sync=false async=false max-buffers=8 drop=false",&err);
  GstElement *src=client?gst_bin_get_by_name(GST_BIN(client),"src"):NULL,*sink=client?gst_bin_get_by_name(GST_BIN(client),"sink"):NULL;
  gboolean ok=client&&!err&&src&&sink;g_clear_error(&err);
  if(ok){sr.new_manager=g_signal_connect(src,"new-manager",G_CALLBACK(sr_manager),&sr);ok=sr.new_manager&&gst_element_set_state(client,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;}
  gint64 deadline=g_get_monotonic_time()+20*G_TIME_SPAN_SECOND;
  while(ok&&raw_count<TARGET&&g_get_monotonic_time()<deadline){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),GST_SECOND);
    if(!sample){if(gst_app_sink_is_eos(GST_APP_SINK(sink)))ok=FALSE;continue;}
    ok=inspect_raw(sample);gst_sample_unref(sample);
    if(!ok)g_print("C545D_RTSP_AUDIO_SR_RAW_REJECT,row=%u\n",raw_count);
  }
  GstState state=GST_STATE_VOID_PENDING;
  if(client){if(gst_element_set_state(client,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
    gst_element_get_state(client,&state,NULL,3*GST_SECOND)==GST_STATE_CHANGE_FAILURE||state!=GST_STATE_NULL)ok=FALSE;}
  if(state==GST_STATE_NULL){
    g_mutex_lock(&lock);ok=verify(&sr)&&ok;g_mutex_unlock(&lock);
    sr_close(&sr,src,0);
  }else ok=FALSE;
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);if(client)gst_object_unref(client);
  g_source_remove(token);g_main_loop_quit(loop);g_thread_join(thread);g_main_loop_unref(loop);g_object_unref(server);
  if(ok)puts("C545D_RTSP_AUDIO_SR_STEP_PASS,actual_rtsp=1,tcp=1,raw_blocks=160,pcm_exact=1,source_sr_join=1,publication=0");
  return ok?0:3;
}
