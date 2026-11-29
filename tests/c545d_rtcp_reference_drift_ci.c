/* Hosted-only reconstructed NTP reference metadata calibration. No retiming, real RTSP or elapsed-time claim. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <stdio.h>
#include <string.h>
#define N 1800
#define BLOCKS 60
#define REPORTS 11
#define ARMS 8
static const gint ppm[ARMS]={0,0,100,-100,5000,-5000,0,100};
static guint phase(guint arm,guint t){(void)arm;(void)t;return 0;}
static guint report_count(guint arm,guint t){return (N-1-phase(arm,t))/150u;}
static guint report_packet(guint arm,guint t,guint j){return (j+1)*150u+phase(arm,t);}
static guint64 epoch_ns;
static guint64 ref_time[ARMS][N][2];
static guint64 slew(guint arm){(void)arm;return 1000000;}
#define B 30
static const GstClockTime origin_ns=100*GST_MSECOND;
typedef struct { GstElement *sink[2]; GstElement *jb[2]; GstElement *rb[2]; GMutex lock; gboolean failed; guint arm; gint received[2][REPORTS],handled[2][REPORTS]; } Link;
static GstClockTime nominal(guint i){return gst_util_uint64_scale(i,GST_SECOND,15);}
static GstClockTime input_ts(guint i){return origin_ns+nominal(i);}
/* Only track1 is perturbed; the sender NTP timestamp is independent of arrival. */
static guint64 delay_ns(guint arm,guint t,guint i){(void)i;return t&&arm?40*GST_MSECOND:0;}
static guint64 bias_ns(guint arm,guint t){return t&&arm>=6?40*GST_MSECOND:0;}
static GstClockTime arrival(guint arm,guint t,guint i){return input_ts(i)+delay_ns(arm,t,i);}
static guint32 ssrc(guint t){return 1234+t;}
static guint32 stamp(guint arm,guint t,guint i){return 90000u+(guint32)(((gint64)i*6000*(1000000+(t?ppm[arm]:0)))/1000000);}
static gint report_index(guint arm,guint track,guint32 rtp){for(guint j=0;j<report_count(arm,track);j++)if(rtp==stamp(arm,track,report_packet(arm,track,j)-1))return (gint)j;return -1;}
static GstPadProbeReturn rtcp_observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Link *l=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(b&&gst_rtcp_buffer_map(b,GST_MAP_READ,&r)){
    if(gst_rtcp_buffer_get_first_packet(&r,&p)&&gst_rtcp_packet_get_type(&p)==GST_RTCP_TYPE_SR){
      guint32 id=0,rtp=0;guint64 ntp=0;gst_rtcp_packet_sr_get_sender_info(&p,&id,&ntp,&rtp,NULL,NULL);
      gint i=id>=1234&&id<1236?report_index(l->arm,id-1234,rtp):-1;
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
  gint i=id>=1234&&id<1236?report_index(l->arm,id-1234,(guint32)sr):-1;
  if(id<1234||id>=1236||i<0)return;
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
  gboolean ok=session<2&&id==ssrc(session)&&pt==96;
  GstPad *dest=ok?gst_element_get_static_pad(l->sink[session],"sink"):NULL;
  ok=dest&&gst_pad_link(pad,dest)==GST_PAD_LINK_OK;
  if(dest)gst_object_unref(dest);
  if(!ok){g_mutex_lock(&l->lock);l->failed=TRUE;g_mutex_unlock(&l->lock);}
}
static GstBuffer *rtp(guint arm,guint t,guint i){
  GstBuffer *b=gst_rtp_buffer_new_allocate(8,0,0);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_WRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gst_rtp_buffer_set_payload_type(&r,96);gst_rtp_buffer_set_ssrc(&r,ssrc(t));
  gst_rtp_buffer_set_seq(&r,(guint16)(1000+i));gst_rtp_buffer_set_timestamp(&r,stamp(arm,t,i));
  gst_rtp_buffer_set_marker(&r,TRUE);memset(gst_rtp_buffer_get_payload(&r),0,8);gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=arrival(arm,t,i);GST_BUFFER_DURATION(b)=input_ts(i+1)-input_ts(i);return b;
}
static GstBuffer *report(guint arm,guint t,guint i){
  GstBuffer *b=gst_rtcp_buffer_new(256);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  const gchar *cname="fixture-a";
  guint64 ns=epoch_ns+input_ts(i)+bias_ns(arm,t);
  if(ns/GST_SECOND>=G_GUINT64_CONSTANT(4294967296)){gst_buffer_unref(b);return NULL;}
  guint64 ntp=((ns/GST_SECOND)<<32)+gst_util_uint64_scale(ns%GST_SECOND,G_GUINT64_CONSTANT(4294967296),GST_SECOND);
  if(!b||!gst_rtcp_buffer_map(b,GST_MAP_READWRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gboolean ok=gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SR,&p);
  if(ok)gst_rtcp_packet_sr_set_sender_info(&p,ssrc(t),ntp,stamp(arm,t,i),i+1,(i+1)*8);
  ok=ok&&gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SDES,&p)&&gst_rtcp_packet_sdes_add_item(&p,ssrc(t))&&
     gst_rtcp_packet_sdes_add_entry(&p,GST_RTCP_SDES_CNAME,(guint8)strlen(cname),(const guint8*)cname);
  gst_rtcp_buffer_unmap(&r);
  if(!ok||!gst_rtcp_buffer_validate(b)){gst_buffer_unref(b);return NULL;}
  GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=arrival(arm,t,i);
  return b;
}
static gboolean run(guint arm,gint64 observed[BLOCKS][2],gint64 out[N][2]){
  GError *err=NULL;Link l={0};l.arm=arm;g_mutex_init(&l.lock);
  gchar *props=g_strdup_printf("ntp-sync=true add-reference-timestamp-meta=true ntp-time-source=ntp rtcp-sync=always rtcp-sync-interval=0 latency=50 buffer-mode=slave max-ts-offset-adjustment=%llu",(unsigned long long)slew(arm));
  const gchar *right="rb1";guint right_session=0;
  gchar *second=g_strdup_printf("rtpbin name=rb1 %s ",props);
  gchar *desc=g_strdup_printf(
    "rtpbin name=rb %s %s"
    "appsrc name=r0 is-live=true format=time caps=\"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96\" ! rb.recv_rtp_sink_0 "
    "appsrc name=r1 is-live=true format=time caps=\"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96\" ! %s.recv_rtp_sink_%u "
    "appsrc name=c0 is-live=true format=time caps=application/x-rtcp ! rb.recv_rtcp_sink_0 "
    "appsrc name=c1 is-live=true format=time caps=application/x-rtcp ! %s.recv_rtcp_sink_%u "
    "appsink name=s0 sync=false async=false appsink name=s1 sync=false async=false",props,second,right,right_session,right,right_session);
  GstElement *p=gst_parse_launch(desc,&err);g_free(desc);g_free(second);g_free(props);
  if(!p||err){g_clear_error(&err);if(p)gst_object_unref(p);g_mutex_clear(&l.lock);return FALSE;}
  GstElement *rb=gst_bin_get_by_name(GST_BIN(p),"rb"),*r[2]={0},*c[2]={0};
  l.rb[0]=rb;l.rb[1]=gst_bin_get_by_name(GST_BIN(p),"rb1");
  gboolean ok=rb&&l.rb[1];
  for(guint t=0;t<2;t++){
    r[t]=gst_bin_get_by_name(GST_BIN(p),t?"r1":"r0");c[t]=gst_bin_get_by_name(GST_BIN(p),t?"c1":"c0");
    l.sink[t]=gst_bin_get_by_name(GST_BIN(p),t?"s1":"s0");ok=ok&&r[t]&&c[t]&&l.sink[t];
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
    GstState state=GST_STATE_NULL;
    ok=gst_element_get_state(p,&state,NULL,3*GST_SECOND)!=GST_STATE_CHANGE_FAILURE&&state==GST_STATE_PLAYING;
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
  for(guint block=0;ok&&block<BLOCKS;block++){
    guint base=block*B;
    for(guint i=base;ok&&i<base+B;i++)for(guint t=0;ok&&t<2;t++){
      GstBuffer *b=rtp(arm,t,i);if(!b){ok=FALSE;break;}
      ok=gst_app_src_push_buffer(GST_APP_SRC(r[t]),b)==GST_FLOW_OK;
    }
    for(guint i=base;ok&&i<base+B;i++)for(guint t=0;ok&&t<2;t++){
      GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(l.sink[t]),3*GST_SECOND);
      if(!sample){ok=FALSE;break;}
      GstBuffer *b=gst_sample_get_buffer(sample);GstRTPBuffer pkt=GST_RTP_BUFFER_INIT;
      if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&pkt))ok=FALSE;
      else{
        ok=gst_rtp_buffer_get_ssrc(&pkt)==ssrc(t)&&gst_rtp_buffer_get_seq(&pkt)==1000+i&&
           gst_rtp_buffer_get_timestamp(&pkt)==stamp(arm,t,i)&&GST_BUFFER_PTS_IS_VALID(b);
        if(ok){
          out[i][t]=(gint64)GST_BUFFER_PTS(b);
          GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
          GstReferenceTimestampMeta *m=gst_buffer_get_reference_timestamp_meta(b,caps);
          ref_time[arm][i][t]=m?m->timestamp:GST_CLOCK_TIME_NONE;
          gst_caps_unref(caps);
        }
        gst_rtp_buffer_unmap(&pkt);
      }
      gst_sample_unref(sample);
    }
    if(!ok)break;
    g_mutex_lock(&l.lock);
    for(guint t=0;t<2;t++){
      if(!l.jb[t])ok=FALSE;
      else g_object_get(l.jb[t],"ts-offset",&observed[block][t],NULL);
      printf("C545D_RTCP_CALIBRATION_BLOCK,arm=%u,track=%u,block=%u,offset_ns=%lld,output_ns=%lld\n",arm,t,block,(long long)observed[block][t],(long long)out[base+B-1][t]);
    }
    ok=ok&&!l.failed;g_mutex_unlock(&l.lock);
    if(block==0&&ok){
      for(guint t=0;t<2;t++){
        guint interval=0,minimum=0;gboolean meta=FALSE;
        g_object_get(l.jb[t],"add-reference-timestamp-meta",&meta,NULL);
        if(!meta){ok=FALSE;break;}
        g_object_get(l.jb[t],"sync-interval",&interval,"min-sync-interval",&minimum,NULL);
        g_print("C545D_RTCP_EFFECTIVE,arm=%u,track=%u,sync_interval_ms=%u,min_sync_interval_ms=%u\n",arm,t,interval,minimum);
        GstPad *pad=gst_element_get_static_pad(l.jb[t],"sink_rtcp");
        if(!pad){ok=FALSE;break;}
        if(!gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,rtcp_observe,&l,NULL))ok=FALSE;
        gst_object_unref(pad);
      }
    }
    for(guint t=0;ok&&t<2;t++){
      guint sent=(block+1)*B;
      if(sent>=N||sent<=phase(arm,t)||(sent-phase(arm,t))%150u)continue;
      guint report_id=(sent-phase(arm,t))/150u-1;
      if(report_id>=report_count(arm,t)){ok=FALSE;break;}
      GstBuffer *b=report(arm,t,base+B-1);
      if(!b){ok=FALSE;break;}
      ok=gst_app_src_push_buffer(GST_APP_SRC(c[t]),b)==GST_FLOW_OK;
      gint64 deadline=g_get_monotonic_time()+2000000;
      while(g_get_monotonic_time()<deadline&&!g_atomic_int_get(&l.handled[t][report_id]))g_usleep(10000);
      gint got=g_atomic_int_get(&l.received[t][report_id]),handled=g_atomic_int_get(&l.handled[t][report_id]);
      g_print("C545D_RTCP_REPORT_COVERAGE,arm=%u,track=%u,report=%u,received=%d,sync=%d\n",arm,t,report_id,got,handled);
      if(got!=1||handled!=1)ok=FALSE;
    }
  }
  for(guint t=0;t<2;t++){
    guint missing=0,early=0,available=0;guint64 peak=0;gint64 true_min=0,true_max=0;
    guint first=report_packet(arm,t,0);
    for(guint i=0;i<N&&ok;i++){
      guint64 ts=ref_time[arm][i][t];
      if(i<first){if(GST_CLOCK_TIME_IS_VALID(ts))early++;continue;}
      if(!GST_CLOCK_TIME_IS_VALID(ts)){missing++;continue;}
      guint anchor=(i/150u)*150u-1;
      guint64 expected=epoch_ns+input_ts(anchor)+bias_ns(arm,t)+
          gst_util_uint64_scale((guint32)(stamp(arm,t,i)-stamp(arm,t,anchor)),GST_SECOND,90000);
      gint64 truth=(gint64)(ts-(epoch_ns+input_ts(i)));
      true_min=MIN(true_min,truth);true_max=MAX(true_max,truth);
      guint64 error=ts>=expected?ts-expected:expected-ts;
      peak=MAX(peak,error);available++;
    }
    printf("C545D_META_DRIFT_TRACK,arm=%u,track=%u,first_report_packet=%u,early=%u,available=%u,missing=%u,peak_error_ns=%llu\n",arm,t,first,early,available,missing,(unsigned long long)peak);
    printf("C545D_META_TRUTH_TRACK,arm=%u,track=%u,ppm=%d,bias_ns=%llu,true_min_ns=%lld,true_max_ns=%lld\n",arm,t,t?ppm[arm]:0,(unsigned long long)bias_ns(arm,t),(long long)true_min,(long long)true_max);
    if(early||missing||available!=N-first||peak>3)ok=FALSE;
  }
  if(ok){
    guint first=MAX(report_packet(arm,0,0),report_packet(arm,1,0));
    guint64 meta_peak=0;gint64 pts_peak=0,meta_min=G_MAXINT64,meta_max=G_MININT64;guint backward=0;
    for(guint i=first;i<N;i++){
      guint64 a=ref_time[arm][i][0],b=ref_time[arm][i][1];
      meta_peak=MAX(meta_peak,a>=b?a-b:b-a);
      gint64 skew=(gint64)b-(gint64)a;
      meta_min=MIN(meta_min,skew);meta_max=MAX(meta_max,skew);
      if(i>first)for(guint t=0;t<2;t++)if(ref_time[arm][i][t]<ref_time[arm][i-1][t])backward++;
      if(i==first||i==N-1||i%150u==0||i%150u==149u)
        printf("C545D_META_TRUTH_POINT,arm=%u,index=%u,meta_skew_ns=%lld,pts_skew_ns=%lld\n",arm,i,(long long)skew,(long long)(out[i][1]-out[i][0]));
      pts_peak=MAX(pts_peak,ABS(out[i][1]-out[i][0]));
    }
    printf("C545D_META_DRIFT_PAIR,arm=%u,paired=%u,meta_peak_ns=%llu,pts_peak_ns=%lld\n",arm,N-first,(unsigned long long)meta_peak,(long long)pts_peak);
    printf("C545D_META_TRUTH_PAIR,arm=%u,ppm=%d,bias_ns=%llu,meta_min_ns=%lld,meta_max_ns=%lld,backward=%u\n",arm,ppm[arm],(unsigned long long)bias_ns(arm,1),(long long)meta_min,(long long)meta_max,backward);
    if(arm<2&&meta_peak>3)ok=FALSE;
  }
  for(guint t=0;t<2;t++)for(guint i=0;i<report_count(arm,t);i++)if(g_atomic_int_get(&l.received[t][i])!=1||g_atomic_int_get(&l.handled[t][i])!=1)ok=FALSE;
  gst_element_set_state(p,GST_STATE_NULL);
  if(rb)g_signal_handlers_disconnect_by_data(rb,&l);
  if(l.rb[1]){g_signal_handlers_disconnect_by_data(l.rb[1],&l);gst_object_unref(l.rb[1]);}
  for(guint t=0;t<2;t++){if(l.jb[t]){g_signal_handlers_disconnect_by_data(l.jb[t],&l);gst_object_unref(l.jb[t]);}if(l.sink[t])gst_object_unref(l.sink[t]);if(r[t])gst_object_unref(r[t]);if(c[t])gst_object_unref(c[t]);}
  if(rb)gst_object_unref(rb);gst_object_unref(p);g_mutex_clear(&l.lock);
  printf("C545D_RTCP_CALIBRATION_ARM,arm=%u,complete=%d,delay_enabled=%u\n",arm,ok,arm!=0);return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);static gint64 offset[ARMS][BLOCKS][2],out[ARMS][N][2];gboolean ok=TRUE;
  for(guint arm=0;arm<ARMS;arm++)if(!run(arm,offset[arm],out[arm]))ok=FALSE;
  if(!ok)return 3;
  gint64 control_peak=0;
  for(guint arm=0;arm<ARMS;arm++){
    gint64 initial=out[arm][0][1]-out[arm][0][0],min=0,max=0,peak=0,final=0,abs_peak=0,post_sr_peak=0,bias_residual_peak=0;guint backward=0;guint64 delay_peak=0;
    for(guint i=0;i<N;i++){
      gint64 absolute=out[arm][i][1]-out[arm][i][0],relative=absolute-initial;
      min=MIN(min,relative);max=MAX(max,relative);peak=MAX(peak,ABS(relative));abs_peak=MAX(abs_peak,ABS(absolute));final=relative;
      delay_peak=MAX(delay_peak,delay_ns(arm,1,i));
      if(i>=report_packet(arm,1,0)){post_sr_peak=MAX(post_sr_peak,ABS(absolute));bias_residual_peak=MAX(bias_residual_peak,ABS(absolute-(gint64)bias_ns(arm,1)));}
      if(i)for(guint t=0;t<2;t++)if(out[arm][i][t]<out[arm][i-1][t])backward++;
      if(i==0||i==30||i==75||i==135||i==N-1||i==149||i==150||i+1==report_packet(arm,1,0)||i==report_packet(arm,1,0)||i==report_packet(arm,1,0)+60)printf("C545D_META_DRIFT_POINT,arm=%u,index=%u,delay_ns=%llu,sender_bias_ns=%llu,relative_ns=%lld,absolute_ns=%lld,block_end_offset_left_ns=%lld,block_end_offset_right_ns=%lld\n",arm,i,(unsigned long long)delay_ns(arm,1,i),(unsigned long long)bias_ns(arm,1),(long long)relative,(long long)absolute,(long long)offset[arm][i/B][0],(long long)offset[arm][i/B][1]);
    }
    if(arm==0)control_peak=MAX(control_peak,abs_peak);
    printf("C545D_META_DRIFT_RESULT,arm=%u,right_sr_phase_packets=%u,ppm=%d,delay_enabled=%u,delay_peak_ns=%llu,sender_bias_ns=%llu,initial_ns=%lld,final_absolute_ns=%lld,final_relative_ns=%lld,min_ns=%lld,max_ns=%lld,peak_abs_relative_ns=%lld,peak_abs_absolute_ns=%lld,post_sr_peak_ns=%lld,bias_residual_peak_ns=%lld,backward=%u\n",arm,phase(arm,1),ppm[arm],arm!=0,(unsigned long long)delay_peak,(unsigned long long)bias_ns(arm,1),(long long)initial,(long long)(initial+final),(long long)final,(long long)min,(long long)max,(long long)peak,(long long)abs_peak,(long long)post_sr_peak,(long long)bias_residual_peak,backward);
  }
  printf("C545D_META_DRIFT_SUMMARY,arms=%u,packets_per_track=%u,max_reports_per_track=%u,control_peak_ns=%lld,ntp_sync=1,wall_epoch=1,synthetic_packet_time=1,actual_rtsp=0,release_HOLD=1\n",ARMS,N,REPORTS,(long long)control_peak);
  /* Wall clock snapshot noise is measured, not assumed to be nanosecond-exact. */
  if(control_peak>5000000)return 4;
  puts("C545D_META_DRIFT_DIAGNOSTIC_PASS,coverage=1,control_calibration=1,production_sync_qualified=0");
  return 0;
}
