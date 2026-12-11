/* CI-only audio SR replay derived from c545d_rtcp_reference_meta_ci.c.
 * Actual RTCP packets, not receiver metadata edits, RTSP or MP4.
 * First SR 520 ticks behind packet44; second at packet117:
 * 23880 ticks / 8000 Hz = 2985 ms. Only fault SR2 NTP shifts -12.111 ms. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <stdio.h>
#include <string.h>
#include "c545d_audio_identity_ci.h"
#define N 125
#define REPORTS 2
#define SHIFT_NS G_GUINT64_CONSTANT(12111000)
static guint64 epoch_ns,ref_time[N][2],pts_time[N][2];
static guint decoded_count[2];
static gboolean forward_step;
static guint64 shift_reference(guint64 ns){return forward_step?ns+SHIFT_NS:ns-SHIFT_NS;}
static guint64 slew(guint arm){(void)arm;return 1000000;}
typedef struct { GstElement *sink[2],*raw[2],*tee[2]; GstElement *jb[2]; GstElement *rb[2]; GMutex lock; gboolean failed; guint arm; gint received[2][REPORTS],handled[2][REPORTS]; } Link;
static GstClockTime input_ts(guint i){return 100*GST_MSECOND+(guint64)i*40*GST_MSECOND;}
static GstClockTime arrival(guint arm,guint t,guint i){(void)arm;(void)t;return input_ts(i);}
static guint32 ssrc(guint t){return 1234+t;}
static guint32 stamp(guint i){return 90000u+i*320u;}
static guint report_packet(guint j){return j==0?45u:118u;}
static guint32 report_tick(guint j){return j==0?stamp(44)-520u:stamp(117);}
static guint64 report_ns(guint t,guint j){
  guint64 ns=epoch_ns+input_ts(report_packet(j)-1);
  if(j==0)ns-=65*GST_MSECOND;
  if(t==1&&j==1)ns=shift_reference(ns);
  return ns;
}
static guint64 report_ntp(guint t,guint j){
  guint64 ns=report_ns(t,j);
  return ((ns/GST_SECOND)<<32)+gst_util_uint64_scale(ns%GST_SECOND,G_GUINT64_CONSTANT(4294967296),GST_SECOND);
}
static gint report_index(guint arm,guint track,guint32 rtp){
  (void)arm;(void)track;
  for(guint j=0;j<REPORTS;j++)if(rtp==report_tick(j))return (gint)j;
  return -1;
}
static guint8 payload_byte(guint i,guint j){return (guint8)((i+j*3u)&255u);}
static GstPadProbeReturn rtcp_observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Link *l=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(b&&gst_rtcp_buffer_map(b,GST_MAP_READ,&r)){
    if(gst_rtcp_buffer_get_first_packet(&r,&p)&&gst_rtcp_packet_get_type(&p)==GST_RTCP_TYPE_SR){
      guint32 id=0,rtp=0;guint64 ntp=0;gst_rtcp_packet_sr_get_sender_info(&p,&id,&ntp,&rtp,NULL,NULL);
      gint i=id>=1234&&id<1236?report_index(l->arm,id-1234,rtp):-1;
      if(id>=1234&&id<1236&&i>=0&&ntp==report_ntp(id-1234,(guint)i)){
        g_atomic_int_inc(&l->received[id-1234][i]);
        g_print("C545D_RTCP_REPORT_RECEIVED,arm=%u,track=%u,report=%d,rtp=%u,ntp=%llu\n",l->arm,id-1234,i,rtp,(unsigned long long)ntp);
      }
    }
    gst_rtcp_buffer_unmap(&r);
  }
  return GST_PAD_PROBE_OK;
}
static void sync_observe(GstElement *jb,GstStructure *s,gpointer data){
  (void)jb;Link *l=data;guint id=0,rate=0;guint64 sr=0,ntp=0,base=0,time=0;
  guint sync_interval=0,min_sync_interval=0;
  g_object_get(jb,"sync-interval",&sync_interval,"min-sync-interval",&min_sync_interval,NULL);
  gboolean fields_ok=gst_structure_get_uint(s,"ssrc",&id)&&gst_structure_get_uint(s,"clock-rate",&rate)&&
     gst_structure_get_uint64(s,"sr-ext-rtptime",&sr)&&gst_structure_get_uint64(s,"sr-ntpnstime",&ntp)&&
     gst_structure_get_uint64(s,"base-rtptime",&base)&&gst_structure_get_uint64(s,"base-time",&time);
  g_print("C545D_RTCP_CALLBACK,arm=%u,fields_ok=%d,ssrc=%u,sr_rtp=%llu,sync_interval_ms=%u,min_sync_interval_ms=%u\n",
    l->arm,fields_ok,id,(unsigned long long)sr,sync_interval,min_sync_interval);
  if(!fields_ok)return;
  gint i=id>=1234&&id<1236?report_index(l->arm,id-1234,(guint32)sr):-1;
  if(id<1234||id>=1236||i<0||rate!=8000)return;
  g_print("C545D_RTCP_REPORT_SYNC,arm=%u,track=%u,report=%d,sr_rtp=%llu,sr_ntp_ns=%llu,base_rtp=%llu,base_ns=%llu,rate=%u,cname_present=%d\n",
    l->arm,id-1234,i,(unsigned long long)sr,(unsigned long long)ntp,(unsigned long long)base,(unsigned long long)time,rate,gst_structure_has_field(s,"cname"));
  g_atomic_int_inc(&l->handled[id-1234][i]);
}
static void new_jitter(GstElement *bin,GstElement *jb,guint session,guint id,gpointer data){
  Link *l=data;
  if(bin==l->rb[1])session+=1;
  g_mutex_lock(&l->lock);
  if(session>=2||id!=ssrc(session)||l->jb[session])l->failed=TRUE;
  else {
    l->jb[session]=gst_object_ref(jb);
    g_signal_connect_after(jb,"handle-sync",G_CALLBACK(sync_observe),l);
  }
  g_mutex_unlock(&l->lock);
}
static void new_pad(GstElement *bin,GstPad *pad,gpointer data){
  Link *l=data;guint session,id,pt;
  if(sscanf(GST_PAD_NAME(pad),"recv_rtp_src_%u_%u_%u",&session,&id,&pt)!=3)return;
  if(bin==l->rb[1])session+=1;
  gboolean ok=session<2&&id==ssrc(session)&&pt==8;
  GstPad *dest=ok?gst_element_get_static_pad(l->tee[session],"sink"):NULL;
  ok=dest&&gst_pad_link(pad,dest)==GST_PAD_LINK_OK;
  if(dest)gst_object_unref(dest);
  if(!ok){g_mutex_lock(&l->lock);l->failed=TRUE;g_mutex_unlock(&l->lock);}
}
/* Independent G.711 A-law expansion oracle for the generated bytes. */
static gint16 expected_pcm(guint8 a){
  guint u=a^0x55u,seg=(u>>4)&7u;
  gint value=(gint)((u&15u)<<4);
  if(!seg)value+=8;
  else {value+=0x108; if(seg>1)value<<=seg-1;}
  return (gint16)((u&0x80u)?value:-value);
}
static gboolean decoded_row(GstSample *sample,guint t,guint i){
  GstBuffer *b=sample?gst_sample_get_buffer(sample):NULL;
  GstCaps *caps=sample?gst_sample_get_caps(sample):NULL;
  const GstStructure *st=caps&&gst_caps_get_size(caps)==1?gst_caps_get_structure(caps,0):NULL;
  gint rate=0,channels=0;GstMapInfo m;
  if(!b||!st||!gst_structure_has_name(st,"audio/x-raw")||
     g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")||
     g_strcmp0(gst_structure_get_string(st,"layout"),"interleaved")||
     !gst_structure_get_int(st,"rate",&rate)||rate!=8000||
     !gst_structure_get_int(st,"channels",&channels)||channels!=1||
     GST_BUFFER_DURATION(b)!=40*GST_MSECOND||
     GST_BUFFER_PTS(b)!=pts_time[i][t]||
     GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||
     GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED))return FALSE;
  GstCaps *ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstReferenceTimestampMeta *ref=gst_buffer_get_reference_timestamp_meta(b,ntp);
  gboolean ok=ref_time[i][t]==GST_CLOCK_TIME_NONE?!ref:(ref&&ref->timestamp==ref_time[i][t]);
  gst_caps_unref(ntp);
  if(!ok||!gst_buffer_map(b,&m,GST_MAP_READ))return FALSE;
  ok=m.size==640;
  if(ok)for(guint j=0;j<320;j++)
    if(GST_READ_UINT16_LE(m.data+2*j)!=(guint16)expected_pcm(payload_byte(i,j)))ok=FALSE;
  gst_buffer_unmap(b,&m);
  if(ok)decoded_count[t]++;
  else g_print("C545D_AUDIO_SR_DECODE_MISMATCH,track=%u,id=%u,publication=0\n",t,i);
  return ok;
}
static GstBuffer *rtp(guint arm,guint t,guint i){
  GstBuffer *b=gst_rtp_buffer_new_allocate(320,0,0);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_WRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gst_rtp_buffer_set_payload_type(&r,8);gst_rtp_buffer_set_ssrc(&r,ssrc(t));
  gst_rtp_buffer_set_seq(&r,(guint16)(1000+i));gst_rtp_buffer_set_timestamp(&r,stamp(i));
  gst_rtp_buffer_set_marker(&r,i==0);guint8 *data=gst_rtp_buffer_get_payload(&r);
  for(guint j=0;j<320;j++)data[j]=payload_byte(i,j);
  gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=arrival(arm,t,i);GST_BUFFER_DURATION(b)=input_ts(i+1)-input_ts(i);return b;
}
static GstBuffer *report(guint arm,guint t,guint i){
  GstBuffer *b=gst_rtcp_buffer_new(256);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  const gchar *cname="fixture-a";
  guint j=i==44?0u:1u;
  guint64 ns=report_ns(t,j);
  if(i!=report_packet(j)-1||ns/GST_SECOND>=G_GUINT64_CONSTANT(4294967296)){if(b)gst_buffer_unref(b);return NULL;}
  guint64 ntp=report_ntp(t,j);
  if(!b||!gst_rtcp_buffer_map(b,GST_MAP_READWRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gboolean ok=gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SR,&p);
  if(ok)gst_rtcp_packet_sr_set_sender_info(&p,ssrc(t),ntp,report_tick(j),i+1,(i+1)*320);
  ok=ok&&gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SDES,&p)&&gst_rtcp_packet_sdes_add_item(&p,ssrc(t))&&
     gst_rtcp_packet_sdes_add_entry(&p,GST_RTCP_SDES_CNAME,(guint8)strlen(cname),(const guint8*)cname);
  gst_rtcp_buffer_unmap(&r);
  if(!ok||!gst_rtcp_buffer_validate(b)){gst_buffer_unref(b);return NULL;}
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=arrival(arm,t,i);
  return b;
}
static gboolean run(void){
  const guint arm=0;
  GError *err=NULL;Link l={0};l.arm=arm;g_mutex_init(&l.lock);
  gchar *props=g_strdup_printf("ntp-sync=true add-reference-timestamp-meta=true ntp-time-source=ntp rtcp-sync=always rtcp-sync-interval=0 latency=50 buffer-mode=slave max-ts-offset-adjustment=%llu",(unsigned long long)slew(arm));
  const gchar *right="rb1";guint right_session=0;
  gchar *second=g_strdup_printf("rtpbin name=rb1 %s ",props);
  gchar *desc=g_strdup_printf(
    "rtpbin name=rb %s %s"
    "appsrc name=r0 is-live=true format=time caps=\"application/x-rtp,media=audio,clock-rate=8000,encoding-name=PCMA,payload=8\" ! rb.recv_rtp_sink_0 "
    "appsrc name=r1 is-live=true format=time caps=\"application/x-rtp,media=audio,clock-rate=8000,encoding-name=PCMA,payload=8\" ! %s.recv_rtp_sink_%u "
    "appsrc name=c0 is-live=true format=time caps=application/x-rtcp ! rb.recv_rtcp_sink_0 "
    "appsrc name=c1 is-live=true format=time caps=application/x-rtcp ! %s.recv_rtcp_sink_%u "
    "tee name=d0 ! queue max-size-buffers=16 max-size-bytes=0 max-size-time=0 ! appsink name=s0 sync=false async=false "
    "d0. ! queue max-size-buffers=16 max-size-bytes=0 max-size-time=0 ! rtppcmadepay ! alawdec ! audioconvert ! audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! appsink name=a0 sync=false async=false "
    "tee name=d1 ! queue max-size-buffers=16 max-size-bytes=0 max-size-time=0 ! appsink name=s1 sync=false async=false "
    "d1. ! queue max-size-buffers=16 max-size-bytes=0 max-size-time=0 ! rtppcmadepay ! alawdec ! audioconvert ! audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! appsink name=a1 sync=false async=false",props,second,right,right_session,right,right_session);
  GstElement *p=gst_parse_launch(desc,&err);g_free(desc);g_free(second);g_free(props);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);g_mutex_clear(&l.lock);return FALSE;}
  GstElement *rb=gst_bin_get_by_name(GST_BIN(p),"rb"),*r[2]={0},*c[2]={0};
  l.rb[0]=rb;l.rb[1]=gst_bin_get_by_name(GST_BIN(p),"rb1");
  gboolean ok=rb&&l.rb[1];
  for(guint t=0;t<2;t++){
    r[t]=gst_bin_get_by_name(GST_BIN(p),t?"r1":"r0");c[t]=gst_bin_get_by_name(GST_BIN(p),t?"c1":"c0");
    l.sink[t]=gst_bin_get_by_name(GST_BIN(p),t?"s1":"s0");
    l.raw[t]=gst_bin_get_by_name(GST_BIN(p),t?"a1":"a0");
    l.tee[t]=gst_bin_get_by_name(GST_BIN(p),t?"d1":"d0");
    ok=ok&&r[t]&&c[t]&&l.sink[t]&&l.raw[t]&&l.tee[t];
    GObject *session=NULL;if(l.rb[t])g_signal_emit_by_name(l.rb[t],"get-internal-session",0u,&session);
    if(session){g_object_set(session,"probation",0u,NULL);g_object_unref(session);}else ok=FALSE;
  }
  if(ok)for(guint k=0;k<2;k++){
    gboolean ntp=FALSE;gint source=-1;gint64 maxoffset=-1;guint64 minoffset=1,adjust=0;guint smooth=1;
    g_object_get(l.rb[k],"ntp-sync",&ntp,"ntp-time-source",&source,"max-ts-offset",&maxoffset,"min-ts-offset",&minoffset,"max-ts-offset-adjustment",&adjust,"ts-offset-smoothing-factor",&smooth,NULL);
    g_print("C545D_WALL_NTP_EFFECTIVE,arm=%u,bin=%u,ntp_sync=%d,source=%d,max_offset_ns=%lld,min_offset_ns=%llu,slew_ns=%llu,smooth=%u\n",arm,k,ntp,source,(long long)maxoffset,(unsigned long long)minoffset,(unsigned long long)adjust,smooth);
    if(!ntp||source!=0||maxoffset!=0||minoffset!=0||adjust!=slew(arm)||smooth!=0)ok=FALSE;
    g_signal_connect(l.rb[k],"new-jitterbuffer",G_CALLBACK(new_jitter),&l);g_signal_connect(l.rb[k],"pad-added",G_CALLBACK(new_pad),&l);
  }
  ok=ok&&gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  if(ok){
    GstState state=GST_STATE_NULL,pending=GST_STATE_VOID_PENDING;
    GstStateChangeReturn result=gst_element_get_state(p,&state,&pending,3*GST_SECOND);
    ok=result!=GST_STATE_CHANGE_FAILURE&&state==GST_STATE_PLAYING;
    g_print("C545D_AUDIO_SR_INITIAL_STATE,result=%u,state=%u,pending=%u,playing=%u\n",
      (guint)result,(guint)state,(guint)pending,(guint)ok);
    GstClock *clock=gst_element_get_clock(p);
    GstClockTime base=gst_element_get_base_time(p);
    guint64 best=G_MAXUINT64;epoch_ns=0;
    if(clock&&GST_CLOCK_TIME_IS_VALID(base)){
      for(guint j=0;j<16;j++){
        gint64 before=g_get_real_time();GstClockTime now=gst_clock_get_time(clock);gint64 after=g_get_real_time();
        if(before<=0||after<before||now<base)continue;
        guint64 width=(guint64)(after-before)*GST_USECOND;
        guint64 wall=(guint64)(before+(after-before)/2)*GST_USECOND+G_GUINT64_CONSTANT(2208988800)*GST_SECOND;
        if(wall<now-base)continue;
        if(width<best){best=width;epoch_ns=wall-(now-base);}
      }
      for(guint t=0;t<2;t++){GstClock *other=gst_element_get_clock(l.rb[t]);if(other!=clock||gst_element_get_base_time(l.rb[t])!=base)ok=FALSE;if(other)gst_object_unref(other);}
    }
    if(clock)gst_object_unref(clock);
    if(best>GST_MSECOND||!epoch_ns)ok=FALSE;
    g_print("C545D_WALL_NTP_ANCHOR,arm=%u,bracket_ns=%llu,qualified=%d\n",arm,(unsigned long long)best,ok);
  }
  for(guint base=0;ok&&base<N;){
    guint end=MIN(base+10u,N);
    for(guint j=0;j<REPORTS;j++)if(base<report_packet(j))end=MIN(end,report_packet(j));
    for(guint i=base;ok&&i<end;i++)for(guint t=0;ok&&t<2;t++){
      GstBuffer *b=rtp(arm,t,i);
      ok=b&&gst_app_src_push_buffer(GST_APP_SRC(r[t]),b)==GST_FLOW_OK;
    }
    for(guint i=base;ok&&i<end;i++)for(guint t=0;ok&&t<2;t++){
      GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(l.sink[t]),3*GST_SECOND);
      if(!sample){ok=FALSE;break;}
      GstBuffer *b=gst_sample_get_buffer(sample);GstRTPBuffer pkt=GST_RTP_BUFFER_INIT;
      if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&pkt))ok=FALSE;
      else{
        ok=gst_rtp_buffer_get_ssrc(&pkt)==ssrc(t)&&gst_rtp_buffer_get_seq(&pkt)==1000+i&&
           gst_rtp_buffer_get_timestamp(&pkt)==stamp(i)&&gst_rtp_buffer_get_payload_type(&pkt)==8&&
           gst_rtp_buffer_get_payload_len(&pkt)==320&&GST_BUFFER_PTS_IS_VALID(b);
        if(ok){
          const guint8 *data=gst_rtp_buffer_get_payload(&pkt);
          for(guint j=0;j<320;j++)if(data[j]!=payload_byte(i,j))ok=FALSE;
          pts_time[i][t]=GST_BUFFER_PTS(b);
          GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
          GstReferenceTimestampMeta *m=gst_buffer_get_reference_timestamp_meta(b,caps);
          ref_time[i][t]=m?m->timestamp:GST_CLOCK_TIME_NONE;
          gst_caps_unref(caps);
        }
        gst_rtp_buffer_unmap(&pkt);
      }
      gst_sample_unref(sample);
    }
    for(guint i=base;ok&&i<end;i++)for(guint t=0;ok&&t<2;t++){
      GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(l.raw[t]),3*GST_SECOND);
      ok=decoded_row(sample,t,i);
      if(sample)gst_sample_unref(sample);
      if(!ok)g_print("C545D_AUDIO_SR_DECODE_REJECT,track=%u,id=%u,publication=0\n",t,i);
    }
    if(!ok)break;
    if(base==0){
      g_mutex_lock(&l.lock);
      for(guint t=0;t<2;t++){
        gboolean meta=FALSE;
        if(!l.jb[t]){ok=FALSE;continue;}
        g_object_get(l.jb[t],"add-reference-timestamp-meta",&meta,NULL);
        GstPad *pad=gst_element_get_static_pad(l.jb[t],"sink_rtcp");
        if(!meta||!pad||!gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,rtcp_observe,&l,NULL))ok=FALSE;
        if(pad)gst_object_unref(pad);
      }
      ok=ok&&!l.failed;g_mutex_unlock(&l.lock);
    }
    for(guint j=0;ok&&j<REPORTS;j++)if(end==report_packet(j)){
      for(guint t=0;ok&&t<2;t++){
        GstBuffer *b=report(arm,t,end-1);
        ok=b&&gst_app_src_push_buffer(GST_APP_SRC(c[t]),b)==GST_FLOW_OK;
        gint64 deadline=g_get_monotonic_time()+2000000;
        while(ok&&g_get_monotonic_time()<deadline&&!g_atomic_int_get(&l.handled[t][j]))g_usleep(1000);
        gint got=g_atomic_int_get(&l.received[t][j]),handled=g_atomic_int_get(&l.handled[t][j]);
        g_print("C545D_AUDIO_SR_REPORT,track=%u,report=%u,tick=%u,ntp=%llu,received=%d,sync=%d\n",
          t,j,report_tick(j),(unsigned long long)report_ntp(t,j),got,handled);
        if(got!=1||handled!=1)ok=FALSE;
      }
    }
    base=end;
  }
  if(ok){
    for(guint t=0;t<2;t++){
      guint early=0,missing=0,valid=0;guint64 peak=0;
      for(guint i=0;i<N;i++){
        guint64 ts=ref_time[i][t];
        if(i<45){if(GST_CLOCK_TIME_IS_VALID(ts))early++;continue;}
        if(!GST_CLOCK_TIME_IS_VALID(ts)){missing++;continue;}
        guint64 expected=epoch_ns+input_ts(i);
        if(t==1&&i>=118)expected=shift_reference(expected);
        guint64 error=ts>=expected?ts-expected:expected-ts;
        peak=MAX(peak,error);valid++;
      }
      g_print("C545D_AUDIO_SR_REPLAY_TRACK,track=%u,packets=%u,early=%u,valid=%u,missing=%u,peak_ref_error_ns=%llu\n",
        t,(guint)N,early,valid,missing,(unsigned long long)peak);
      if(early||missing||valid!=N-45||peak>3)ok=FALSE;
      for(guint j=0;j<REPORTS;j++)if(g_atomic_int_get(&l.received[t][j])!=1||g_atomic_int_get(&l.handled[t][j])!=1)ok=FALSE;
      for(guint i=1;i<N;i++)if(pts_time[i][t]<=pts_time[i-1][t])ok=FALSE;
    }
    for(guint i=116;i<=120;i++){
      if(!GST_CLOCK_TIME_IS_VALID(ref_time[i][0])||!GST_CLOCK_TIME_IS_VALID(ref_time[i][1])||
         !GST_CLOCK_TIME_IS_VALID(ref_time[i-1][0])||!GST_CLOCK_TIME_IS_VALID(ref_time[i-1][1])||
         ref_time[i][0]<ref_time[i-1][0]||ref_time[i][1]<ref_time[i-1][1]){ok=FALSE;break;}
      gint64 control=(gint64)(ref_time[i][0]-ref_time[i-1][0]);
      gint64 shifted=(gint64)(ref_time[i][1]-ref_time[i-1][1]);
      gint64 want=i==118?(forward_step?52111000:27889000):40000000;
      g_print("C545D_AUDIO_SR_REPLAY_EDGE,id=%u,control_ref_delta_ns=%lld,fault_ref_delta_ns=%lld,control_pts_delta_ns=%lld,fault_pts_delta_ns=%lld\n",
        i,(long long)control,(long long)shifted,(long long)(pts_time[i][0]-pts_time[i-1][0]),(long long)(pts_time[i][1]-pts_time[i-1][1]));
      if(ABS(control-40000000)>3||ABS(shifted-want)>3)ok=FALSE;
      if(i==118){
        /* Same 320-sample content and RTP cadence, distinct reference intervals.
         * No recording authority and no timestamp/payload edits in receiver. */
        gboolean overlap=shifted<40000000;
        gboolean cadence_refused=ABS(shifted-40000000)>5000000;
        if(overlap==forward_step||!cadence_refused)ok=FALSE;
        g_print("C545D_AUDIO_SR_BOUNDARY,forward=%u,delta_ns=%lld,overlap=%u,cadence_refused=%u,content_missing=0,publication=0\n",
          (guint)forward_step,(long long)shifted,(guint)overlap,(guint)cadence_refused);
      }
    }
  }
  for(guint t=0;t<2;t++){
    g_print("C545D_AUDIO_SR_DECODE_CENSUS,track=%u,blocks=%u,samples=%u,publication=0\n",t,decoded_count[t],decoded_count[t]*320u);
    if(decoded_count[t]!=N)ok=FALSE;
  }
  g_mutex_lock(&l.lock);ok=ok&&!l.failed;g_mutex_unlock(&l.lock);
  if(gst_element_set_state(p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)ok=FALSE;
  GstState terminal=GST_STATE_VOID_PENDING;
  if(gst_element_get_state(p,&terminal,NULL,3*GST_SECOND)==GST_STATE_CHANGE_FAILURE||terminal!=GST_STATE_NULL)ok=FALSE;
  if(rb)g_signal_handlers_disconnect_by_data(rb,&l);
  if(l.rb[1]){g_signal_handlers_disconnect_by_data(l.rb[1],&l);gst_object_unref(l.rb[1]);}
  for(guint t=0;t<2;t++){if(l.jb[t]){g_signal_handlers_disconnect_by_data(l.jb[t],&l);gst_object_unref(l.jb[t]);}if(l.sink[t])gst_object_unref(l.sink[t]);if(l.raw[t])gst_object_unref(l.raw[t]);if(l.tee[t])gst_object_unref(l.tee[t]);if(r[t])gst_object_unref(r[t]);if(c[t])gst_object_unref(c[t]);}
  if(rb)gst_object_unref(rb);gst_object_unref(p);g_mutex_clear(&l.lock);
  return ok;
}
/* Separate audio-only output experiment: use the observed reference
 * intervals with the existing marker waveform and recorder audio chain.
 * Not the original PCMA payload, not a full AV graph or recovery claim. */
static gboolean marker_mp4(const gchar *root,guint t,gboolean discont_trial){
  /* Positive, verified nonoverlap edge only; this is a separate test
   * graph. Do not reinterpret an overlapping or unknown-domain sample. */
  if(discont_trial&&(!forward_step||t!=1||
      !GST_CLOCK_TIME_IS_VALID(ref_time[117][t])||
      !GST_CLOCK_TIME_IS_VALID(ref_time[118][t])||
      ref_time[118][t]<=ref_time[117][t]||
      ref_time[118][t]-ref_time[117][t]<52110997u||
      ref_time[118][t]-ref_time[117][t]>52111003u))return FALSE;
  guint variant=discont_trial?2:t;
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "appsrc name=input format=time block=false caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! "
    "audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! audioconvert ! "
    "avenc_aac name=aac bitrate=192000 aac-coder=twoloop ! aacparse ! mp4mux ! filesink name=file",&err);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(p),"input"),*aac=gst_bin_get_by_name(GST_BIN(p),"aac"),
    *sink=gst_bin_get_by_name(GST_BIN(p),"file");
  GstBus *bus=gst_element_get_bus(p);
  gchar *path=g_build_filename(root,discont_trial?"fault-discont":t?"fault":"control","segment-0000000000.mp4",NULL);
  gboolean ok=src&&aac&&sink&&bus&&GST_CLOCK_TIME_IS_VALID(ref_time[45][t]);
  if(ok){
    gboolean perfect=FALSE,hard=FALSE;gint64 tolerance=0;
    g_object_get(aac,"perfect-timestamp",&perfect,"hard-resync",&hard,"tolerance",&tolerance,NULL);
    g_print("C545D_SR_MP4_ENCODER,track=%u,perfect=%u,hard=%u,tolerance_ns=%lld,publication=0\n",
      variant,(guint)perfect,(guint)hard,(long long)tolerance);
    g_object_set(sink,"location",path,NULL);
    ok=gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  }
  for(guint i=45;ok&&i<N;i++){
    guint64 ref=ref_time[i][t];GstBuffer *b=NULL;GstMapInfo m;
    if(!GST_CLOCK_TIME_IS_VALID(ref)||ref<ref_time[45][t]){ok=FALSE;break;}
    b=gst_buffer_new_allocate(NULL,C545D_AUDIO_ID_BYTES,NULL);
    if(!b||!gst_buffer_map(b,&m,GST_MAP_WRITE)){gst_clear_buffer(&b);ok=FALSE;break;}
    ok=c545d_audio_id_fill(m.data,m.size,i)!=0;gst_buffer_unmap(b,&m);
    if(!ok){gst_buffer_unref(b);break;}
    guint64 pts=ref-ref_time[45][t];
    GST_BUFFER_PTS(b)=pts;GST_BUFFER_DURATION(b)=40*GST_MSECOND;
    if(discont_trial&&i==118){
      GST_BUFFER_FLAG_SET(b,GST_BUFFER_FLAG_DISCONT);
      g_print("C545D_SR_MP4_FORWARD_DISCONT,id=118,ref_delta_ns=%llu,payload_unchanged=1,pts_unchanged=1,publication=0\n",
        (unsigned long long)(ref-ref_time[117][t]));
    }
    ok=gst_app_src_push_buffer(GST_APP_SRC(src),b)==GST_FLOW_OK;
    if(ok)g_print("C545D_SR_MP4_INPUT,track=%u,id=%u,pts_ns=%llu,duration_ns=40000000,publication=0\n",
      variant,i,(unsigned long long)pts);
  }
  if(ok)ok=gst_app_src_end_of_stream(GST_APP_SRC(src))==GST_FLOW_OK;
  if(ok){
    GstMessage *m=gst_bus_timed_pop_filtered(bus,15*GST_SECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    ok=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
    if(m)gst_message_unref(m);
  }
  if(gst_element_set_state(p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)ok=FALSE;
  GstState terminal=GST_STATE_VOID_PENDING;
  if(gst_element_get_state(p,&terminal,NULL,3*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS||terminal!=GST_STATE_NULL)ok=FALSE;
  g_print("C545D_SR_MP4_CLOSED,track=%u,pass=%u,publication=0\n",variant,(guint)ok);
  if(src)gst_object_unref(src);if(aac)gst_object_unref(aac);if(sink)gst_object_unref(sink);
  if(bus)gst_object_unref(bus);gst_object_unref(p);g_free(path);return ok;
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  if(argc>3||(argc>=2&&strcmp(argv[1],"--forward")&&strcmp(argv[1],"--backward"))||argc==2&&!strcmp(argv[1],"--backward"))return 2;
  forward_step=argc>=2&&!strcmp(argv[1],"--forward");
  gst_init(NULL,NULL);
  gboolean ok=run();
  if(ok&&!forward_step)puts("C545D_AUDIO_SR_REPLAY_PASS,tracks=2,packets_each=125,sr_each=2,rtp_delta=23880,ntp_delta_ns=2972889000,shift_ns=-12111000,payload_identity=1,actual_rtcp=1,actual_rtsp=0,actual_mp4=0,publication=0");
  if(ok&&forward_step)puts("C545D_AUDIO_SR_FORWARD_PASS,tracks=2,packets_each=125,sr_each=2,rtp_delta=23880,ntp_delta_ns=2997111000,shift_ns=12111000,payload_identity=1,actual_rtcp=1,actual_rtsp=0,actual_mp4=0,publication=0");
  if(ok)puts("C545D_AUDIO_SR_DECODE_PASS,blocks=250,pcm_samples=80000,pcm_exact=1,ref_exact=1,pts_exact_from_rtp=1,actual_rtsp=0,actual_mp4=0,publication=0");
  if(ok&&argc==3){
    gboolean a=marker_mp4(argv[2],0,FALSE),b=marker_mp4(argv[2],1,FALSE);
    gboolean d=TRUE;if(forward_step&&a&&b)d=marker_mp4(argv[2],1,TRUE);
    ok=a&&b&&d;
  }
  gst_deinit();return ok?0:3;
}
