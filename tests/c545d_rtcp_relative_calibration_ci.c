/* Hosted-only RTCP sender report calibration. No network, no real media.
 * Two RTP sessions with equal RTP clocks, vary only the RTCP CNAME grouping. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <stdio.h>
#include <string.h>
#define N 90
#define B 30
static GstClockTime origin_ns=0;
static gboolean ceil_input=FALSE;
typedef struct { GstElement *sink[2]; GstElement *jb[2]; GMutex lock; gboolean failed; guint arm; gint received[2][2],handled[2][2]; } Link;
static GstClockTime nominal(guint i){return gst_util_uint64_scale(i,GST_SECOND,15);}
static GstClockTime input_ts(guint i){return origin_ns+(ceil_input?gst_util_uint64_scale_ceil(i,GST_SECOND,15):nominal(i));}
static guint32 ssrc(guint t){return 1234+t;}
static gint report_index(guint32 t){return t==90000+29*6000?0:t==90000+59*6000?1:-1;}
static GstPadProbeReturn rtcp_observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Link *l=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(b&&gst_rtcp_buffer_map(b,GST_MAP_READ,&r)){
    if(gst_rtcp_buffer_get_first_packet(&r,&p)&&gst_rtcp_packet_get_type(&p)==GST_RTCP_TYPE_SR){
      guint32 id=0,rtp=0;guint64 ntp=0;gst_rtcp_packet_sr_get_sender_info(&p,&id,&ntp,&rtp,NULL,NULL);
      gint i=report_index(rtp);
      if(id>=1234&&id<1236&&i>=0){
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
  gint i=report_index((guint32)sr);
  if(id<1234||id>=1236||i<0)return;
  g_print("C545D_RTCP_REPORT_SYNC,arm=%u,track=%u,report=%d,sr_rtp=%llu,sr_ntp_ns=%llu,base_rtp=%llu,base_ns=%llu,rate=%u,cname_present=%d\n",
    l->arm,id-1234,i,(unsigned long long)sr,(unsigned long long)ntp,(unsigned long long)base,(unsigned long long)time,rate,gst_structure_has_field(s,"cname"));
  g_atomic_int_inc(&l->handled[id-1234][i]);
}
static void new_jitter(GstElement *bin,GstElement *jb,guint session,guint id,gpointer data){
  (void)bin;Link *l=data;
  g_mutex_lock(&l->lock);
  if(session>=2||id!=ssrc(session)||l->jb[session])l->failed=TRUE;
  else {
    l->jb[session]=gst_object_ref(jb);
    g_signal_connect_after(jb,"handle-sync",G_CALLBACK(sync_observe),l);
  }
  g_mutex_unlock(&l->lock);
}
static void new_pad(GstElement *bin,GstPad *pad,gpointer data){
  (void)bin;Link *l=data;guint session,id,pt;
  if(sscanf(GST_PAD_NAME(pad),"recv_rtp_src_%u_%u_%u",&session,&id,&pt)!=3)return;
  gboolean ok=session<2&&id==ssrc(session)&&pt==96;
  GstPad *dest=ok?gst_element_get_static_pad(l->sink[session],"sink"):NULL;
  ok=dest&&gst_pad_link(pad,dest)==GST_PAD_LINK_OK;
  if(dest)gst_object_unref(dest);
  if(!ok){g_mutex_lock(&l->lock);l->failed=TRUE;g_mutex_unlock(&l->lock);}
}
static GstBuffer *rtp(guint t,guint i){
  GstBuffer *b=gst_rtp_buffer_new_allocate(8,0,0);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_WRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gst_rtp_buffer_set_payload_type(&r,96);gst_rtp_buffer_set_ssrc(&r,ssrc(t));
  gst_rtp_buffer_set_seq(&r,(guint16)(1000+i));gst_rtp_buffer_set_timestamp(&r,90000+i*6000);
  gst_rtp_buffer_set_marker(&r,TRUE);memset(gst_rtp_buffer_get_payload(&r),0,8);gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=input_ts(i);GST_BUFFER_DURATION(b)=input_ts(i+1)-input_ts(i);return b;
}
static GstBuffer *report(guint arm,guint t,guint i){
  GstBuffer *b=gst_rtcp_buffer_new(256);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  const gchar *cname=arm==0&&t==1?"fixture-b":"fixture-a";
  guint64 ns=nominal(i)+(t==1&&i==29?20*GST_MSECOND:0);
  guint64 ntp=(G_GUINT64_CONSTANT(0xe0000000)<<32)+gst_util_uint64_scale(ns,G_GUINT64_CONSTANT(4294967296),GST_SECOND);
  if(!b||!gst_rtcp_buffer_map(b,GST_MAP_READWRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gboolean ok=gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SR,&p);
  if(ok)gst_rtcp_packet_sr_set_sender_info(&p,ssrc(t),ntp,90000+i*6000,i+1,(i+1)*8);
  ok=ok&&gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SDES,&p)&&gst_rtcp_packet_sdes_add_item(&p,ssrc(t))&&
     gst_rtcp_packet_sdes_add_entry(&p,GST_RTCP_SDES_CNAME,(guint8)strlen(cname),(const guint8*)cname);
  gst_rtcp_buffer_unmap(&r);
  if(!ok||!gst_rtcp_buffer_validate(b)){gst_buffer_unref(b);return NULL;}
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=input_ts(i);
  return b;
}
static gboolean run(guint arm,gint64 observed[3][2],gint64 out[3][2]){
  GError *err=NULL;Link l={0};l.arm=arm;g_mutex_init(&l.lock);
  GstElement *p=gst_parse_launch(
    "rtpbin name=rb ntp-sync=false rtcp-sync=always rtcp-sync-interval=0 latency=50 buffer-mode=slave min-ts-offset=0 max-ts-offset=0 max-ts-offset-adjustment=0 ts-offset-smoothing-factor=0 "
    "appsrc name=r0 is-live=true format=time caps=\"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96\" ! rb.recv_rtp_sink_0 "
    "appsrc name=r1 is-live=true format=time caps=\"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96\" ! rb.recv_rtp_sink_1 "
    "appsrc name=c0 is-live=true format=time caps=application/x-rtcp ! rb.recv_rtcp_sink_0 "
    "appsrc name=c1 is-live=true format=time caps=application/x-rtcp ! rb.recv_rtcp_sink_1 "
    "appsink name=s0 sync=false async=false appsink name=s1 sync=false async=false",&err);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);g_mutex_clear(&l.lock);return FALSE;}
  GstElement *rb=gst_bin_get_by_name(GST_BIN(p),"rb"),*r[2]={0},*c[2]={0};
  gboolean ok=rb!=NULL;
  for(guint t=0;t<2;t++){
    r[t]=gst_bin_get_by_name(GST_BIN(p),t?"r1":"r0");c[t]=gst_bin_get_by_name(GST_BIN(p),t?"c1":"c0");
    l.sink[t]=gst_bin_get_by_name(GST_BIN(p),t?"s1":"s0");ok=ok&&r[t]&&c[t]&&l.sink[t];
    GObject *session=NULL;if(rb)g_signal_emit_by_name(rb,"get-internal-session",t,&session);
    if(session){g_object_set(session,"probation",0u,NULL);g_object_unref(session);}else ok=FALSE;
  }
  if(ok){g_signal_connect(rb,"new-jitterbuffer",G_CALLBACK(new_jitter),&l);g_signal_connect(rb,"pad-added",G_CALLBACK(new_pad),&l);}
  ok=ok&&gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  for(guint block=0;ok&&block<3;block++){
    guint base=block*B;
    for(guint i=base;ok&&i<base+B;i++)for(guint t=0;ok&&t<2;t++){
      GstBuffer *b=rtp(t,i);if(!b){ok=FALSE;break;}
      ok=gst_app_src_push_buffer(GST_APP_SRC(r[t]),b)==GST_FLOW_OK;
    }
    for(guint i=base;ok&&i<base+B;i++)for(guint t=0;ok&&t<2;t++){
      GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(l.sink[t]),3*GST_SECOND);
      if(!sample){ok=FALSE;break;}
      GstBuffer *b=gst_sample_get_buffer(sample);GstRTPBuffer pkt=GST_RTP_BUFFER_INIT;
      if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&pkt))ok=FALSE;
      else{
        ok=gst_rtp_buffer_get_ssrc(&pkt)==ssrc(t)&&gst_rtp_buffer_get_seq(&pkt)==1000+i&&
           gst_rtp_buffer_get_timestamp(&pkt)==90000+i*6000&&GST_BUFFER_PTS_IS_VALID(b);
        if(ok&&i==base+B-1)out[block][t]=(gint64)GST_BUFFER_PTS(b);
        gst_rtp_buffer_unmap(&pkt);
      }
      gst_sample_unref(sample);
    }
    if(!ok)break;
    g_mutex_lock(&l.lock);
    for(guint t=0;t<2;t++){
      if(!l.jb[t])ok=FALSE;
      else g_object_get(l.jb[t],"ts-offset",&observed[block][t],NULL);
      printf("C545D_RTCP_CALIBRATION_BLOCK,arm=%u,track=%u,block=%u,offset_ns=%lld,output_ns=%lld\n",arm,t,block,(long long)observed[block][t],(long long)out[block][t]);
    }
    ok=ok&&!l.failed;g_mutex_unlock(&l.lock);
    if(block==0&&ok){
      for(guint t=0;t<2;t++){
        guint interval=0,minimum=0;
        g_object_get(l.jb[t],"sync-interval",&interval,"min-sync-interval",&minimum,NULL);
        g_print("C545D_RTCP_EFFECTIVE,arm=%u,track=%u,sync_interval_ms=%u,min_sync_interval_ms=%u\n",arm,t,interval,minimum);
        GstPad *pad=gst_element_get_static_pad(l.jb[t],"sink_rtcp");
        if(!pad){ok=FALSE;break;}
        if(!gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,rtcp_observe,&l,NULL))ok=FALSE;
        gst_object_unref(pad);
      }
    }
    if(block<2&&ok){
      for(guint t=0;ok&&t<2;t++){
        GstBuffer *b=report(arm,t,base+B-1);if(!b){ok=FALSE;break;}
        ok=gst_app_src_push_buffer(GST_APP_SRC(c[t]),b)==GST_FLOW_OK;
      }
      /* The controlled report is queued on separate appsrc tasks. A bounded
       * settling interval is not a substitute for the final offset gate. */
      gint64 deadline=g_get_monotonic_time()+2000000;
      while(g_get_monotonic_time()<deadline&&
         (!g_atomic_int_get(&l.handled[0][block])||!g_atomic_int_get(&l.handled[1][block])))g_usleep(10000);
      for(guint t=0;t<2;t++)g_print("C545D_RTCP_REPORT_COVERAGE,arm=%u,track=%u,report=%u,received=%d,sync=%d\n",
        arm,t,block,g_atomic_int_get(&l.received[t][block]),g_atomic_int_get(&l.handled[t][block]));
      /* Retain the next block even on missing notifications. Its original
       * offset/PTS gate remains unchanged. */
    }
  }
  for(guint t=0;t<2;t++)for(guint i=0;i<2;i++)if(!g_atomic_int_get(&l.received[t][i])||!g_atomic_int_get(&l.handled[t][i]))ok=FALSE;
  gst_element_set_state(p,GST_STATE_NULL);
  if(rb)g_signal_handlers_disconnect_by_data(rb,&l);
  for(guint t=0;t<2;t++){if(l.jb[t]){g_signal_handlers_disconnect_by_data(l.jb[t],&l);gst_object_unref(l.jb[t]);}if(l.sink[t])gst_object_unref(l.sink[t]);if(r[t])gst_object_unref(r[t]);if(c[t])gst_object_unref(c[t]);}
  if(rb)gst_object_unref(rb);gst_object_unref(p);g_mutex_clear(&l.lock);
  printf("C545D_RTCP_CALIBRATION_ARM,arm=%u,complete=%d,same_cname=%d\n",arm,ok,arm==1);return ok;
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  if(argc!=2||(strcmp(argv[1],"0")&&strcmp(argv[1],"1")&&strcmp(argv[1],"100000000")&&strcmp(argv[1],"ceil")))return 2;
  ceil_input=!strcmp(argv[1],"ceil");
  origin_ns=ceil_input?0:g_ascii_strtoull(argv[1],NULL,10);
  printf("C545D_RTCP_ORIGIN,ns=%llu,ceil_input=%d\n",(unsigned long long)origin_ns,ceil_input);
  gst_init(NULL,NULL);gint64 offset[2][3][2]={0},out[2][3][2]={0};gboolean ok=TRUE;
  for(guint arm=0;arm<2;arm++)if(!run(arm,offset[arm],out[arm]))ok=FALSE;
  gint64 peak=0;
  for(guint b=0;b<3;b++){
    gint64 actual=offset[1][b][1]-offset[1][b][0],expected=b==1?20000000:0;
    gint64 delta=(out[1][b][1]-out[1][b][0])-(out[0][b][1]-out[0][b][0]);
    gint64 err=MAX(ABS(actual-expected),ABS(delta-actual));
    peak=MAX(peak,err);
    printf("C545D_RTCP_CALIBRATION_COMPARE,block=%u,expected_ns=%lld,actual_ns=%lld,output_delta_ns=%lld,control_offset0_ns=%lld,control_offset1_ns=%lld\n",b,(long long)expected,(long long)actual,(long long)delta,(long long)offset[0][b][0],(long long)offset[0][b][1]);
    if(offset[0][b][0]!=0||offset[0][b][1]!=0)ok=FALSE;
  }
  printf("C545D_RTCP_CALIBRATION_SUMMARY,arms=2,max_error_ns=%lld,ntp_sync=0,rtsp_proven=0,release_HOLD=1\n",(long long)peak);
  if(!ok||peak>2)return 4;
  puts("C545D_RTCP_CALIBRATION_PASS,relative_sr_mapping=1,qualification_not_implied=1");
  return 0;
}
