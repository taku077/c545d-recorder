/* Hosted CI only: read-only tracing of synthetic raw video markers.
 * No pipeline mutation, no buffer contents, URLs or credentials logged. */
#include <gst/gst.h>
#include <gst/video/video.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <stdio.h>
#include <string.h>
#define PACKAGE "c545dsynctrace"
typedef struct { GstTracer parent; gint rows; gint audio_rows; gint rtp_rows; } SyncTrace;
typedef struct { GstTracerClass parent_class; } SyncTraceClass;
G_DEFINE_TYPE(SyncTrace,sync_trace,GST_TYPE_TRACER)

static gboolean safe_name(const gchar *s){
  if(!s||!*s||strlen(s)>64)return FALSE;
  for(;*s;s++)if(!g_ascii_isalnum(*s)&&*s!='_'&&*s!='-')return FALSE;
  return TRUE;
}
static gboolean factory_is(GstElement *e,const gchar *name){
  GstElementFactory *f=e?gst_element_get_factory(e):NULL;
  return f&&g_strcmp0(GST_OBJECT_NAME(f),name)==0;
}
static guint bright(const GstVideoFrame *f,guint half,guint part){
  guint w=GST_VIDEO_FRAME_COMP_WIDTH(f,0),h=GST_VIDEO_FRAME_COMP_HEIGHT(f,0);
  const guint8 *base=GST_VIDEO_FRAME_COMP_DATA(f,0);
  gint stride=GST_VIDEO_FRAME_COMP_STRIDE(f,0);
  if(w<16||h<4||!base||stride<=0)return 2;
  guint start=half?part*w/2:0,span=half?w/2:w;
  for(guint y=1;y<=3;y++)for(guint x=1;x<=3;x++)
    if(base[(h*y/4)*stride+start+span*x/4]<180)return 0;
  return 1;
}
/* Read-only PCM marker census. Only timing, counts and threshold crossings.
 * Keep separate from video limit so audio cannot silently displace video rows. */
static void observe_audio(SyncTrace *self,GstPad *pad,GstBuffer *buf,
                          GstElement *src,GstElement *dst){
  const gchar *stage=NULL;
  if(factory_is(src,"alawdec"))stage="pcma_out";
  else if(factory_is(dst,"audioresample"))stage="resample_in";
  else if(factory_is(src,"audioresample"))stage="resample_out";
  else if(factory_is(dst,"avenc_aac"))stage="aac_in";
  if(!stage)return;
  GstCaps *caps=gst_pad_get_current_caps(pad);
  GstEvent *ev=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
  const GstSegment *seg=NULL;GstClockTime t=GST_CLOCK_TIME_NONE;
  if(ev)gst_event_parse_segment(ev,&seg);
  if(seg&&seg->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(buf))
    t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
  if(caps&&gst_caps_get_size(caps)==1&&GST_CLOCK_TIME_IS_VALID(t)&&t<=30*GST_SECOND){
    const GstStructure *st=gst_caps_get_structure(caps,0);
    gint rate=0,channels=0;const gchar *fmt=gst_structure_get_string(st,"format");
    guint unit=g_strcmp0(fmt,"S16LE")==0?2:g_strcmp0(fmt,"F32LE")==0?4:0;
    GstMapInfo m;
    if(unit&&gst_structure_has_name(st,"audio/x-raw")&&
       gst_structure_get_int(st,"rate",&rate)&&(rate==8000||rate==48000)&&
       gst_structure_get_int(st,"channels",&channels)&&channels==1&&gst_buffer_map(buf,&m,GST_MAP_READ)){
      if(m.size%unit==0&&m.size>0&&m.size/unit<=48000){
        guint n=(guint)(m.size/unit),first=n,last=n,above=0;
        for(guint i=0;i<n;i++){
          gboolean on=FALSE;
          if(unit==2){gint16 v=(gint16)GST_READ_UINT16_LE(m.data+2*i);on=v>5000||v< -5000;}
          else{guint32 bits=GST_READ_UINT32_LE(m.data+4*i);gfloat v;memcpy(&v,&bits,4);on=v>5000.0f/32768.0f||v< -5000.0f/32768.0f;}
          if(on){if(!above)first=i;last=i;above++;}
        }
        if(g_atomic_int_add(&self->audio_rows,1)<8000)
          g_print("C545D_AUDIO_TRACE,stage=%s,running_ns=%llu,pts_ns=%llu,rate=%d,samples=%u,above=%u,first=%u,last=%u\n",
            stage,(unsigned long long)t,(unsigned long long)GST_BUFFER_PTS(buf),rate,n,above,first,last);
      }
      gst_buffer_unmap(buf,&m);
    }
  }
  if(ev)gst_event_unref(ev);
  if(caps)gst_caps_unref(caps);
}
static GstClockTime stage_running(GstPad *pad,GstBuffer *buf){
  GstEvent *e=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
  const GstSegment *seg=NULL;GstClockTime t=GST_CLOCK_TIME_NONE;
  if(e)gst_event_parse_segment(e,&seg);
  if(seg&&seg->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(buf))
    t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
  if(e)gst_event_unref(e);
  return t;
}
/* One read-only signal connection per jitterbuffer, installed at its first
 * input chain. No retained element refs or private payloads. */
static gint sr_rows=0;
/* Bounded numeric snapshots; no additional console writes during streaming.
 * The original diagnostic hooks are unchanged. Flush once after pipeline shutdown. */
typedef struct {
  guint kind,ssrc,seq,rtp;
  guint64 clock;
  gint64 us;
} ClockRow;
#define CLOCK_CAP 2048
static ClockRow clock_rows[CLOCK_CAP];
static guint clock_count,clock_dropped;
static gboolean clock_closed;
static GMutex clock_lock;
/* Fixed-size census, no per-packet extra output and no retained buffer refs. */
typedef struct {
  guint stage,rows,meta,missing_after,invalid,backward,equal,depay_variant;
  gchar name[65];
  guint64 last,first;
  gint64 delta_min,delta_max;
  guint delta_count;
} RefGroup;
static RefGroup refs[24];
static guint ref_count,ref_overflow;
/* Independent identity observations. Fixed storage, no buffer references.
 * Raw wall timestamps never printed: all valid references share one origin. */
typedef struct {
  guint stage,id,ssrc,seq,rtp,ntp_count,valid;
  guint64 pts,reference,signature;
} RefIdentity;
static RefIdentity identity_rows[8192];
static guint identity_count,identity_dropped;
static void identity_save(guint stage,guint id,guint ssrc,guint seq,guint rtp,GstBuffer *buf,guint64 signature){
  gpointer state=NULL;
  GstMeta *meta;
  guint n=0,valid=0;
  guint64 ref=0;
  while((meta=gst_buffer_iterate_meta_filtered(buf,&state,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *m=(GstReferenceTimestampMeta*)meta;
    if(m->reference&&gst_caps_get_size(m->reference)==1&&
       gst_structure_has_name(gst_caps_get_structure(m->reference,0),"timestamp/x-ntp")){
      n++;ref=m->timestamp;valid=GST_CLOCK_TIME_IS_VALID(ref)?1:0;
    }
  }
  g_mutex_lock(&clock_lock);
  if(!clock_closed&&identity_count<G_N_ELEMENTS(identity_rows)){
    RefIdentity *r=&identity_rows[identity_count++];
    r->stage=stage;r->id=id;r->ssrc=ssrc;r->seq=seq;r->rtp=rtp;r->ntp_count=n;
    r->valid=(n==1&&valid)?1:0;r->reference=r->valid?ref:0;r->pts=GST_BUFFER_PTS(buf);r->signature=signature;
  }else identity_dropped++;
  g_mutex_unlock(&clock_lock);
}
static void identity_flush(void){
  guint64 origin=0;
  for(guint i=0;i<identity_count;i++)if(identity_rows[i].valid){origin=identity_rows[i].reference;break;}
  guint video=0,audio=0;
  for(guint i=0;i<identity_count;i++){
    const RefIdentity *r=&identity_rows[i];
    if(r->stage>=2){
      audio++;
      g_print("C545D_AREF_ROW,stage=%u,samples=%u,ssrc=%u,seq=%u,rtp=%u,pts=%llu,ntp_count=%u,valid=%u,relative_ns=%lld,signature=%llu\n",r->stage,r->id,r->ssrc,r->seq,r->rtp,(unsigned long long)r->pts,r->ntp_count,r->valid,(long long)(r->valid?((gint64)r->reference-(gint64)origin):0),(unsigned long long)r->signature);
      continue;
    }
    video++;
    g_print("C545D_REF_ID_ROW,stage=%u,id=%u,ssrc=%u,seq=%u,rtp=%u,pts=%llu,ntp_count=%u,valid=%u,relative_ns=%lld\n",
      r->stage,r->id,r->ssrc,r->seq,r->rtp,(unsigned long long)r->pts,r->ntp_count,r->valid,
      (long long)(r->valid?((gint64)r->reference-(gint64)origin):0));
  }
  g_print("C545D_REF_ID_FLUSH,rows=%u,dropped=%u\n",video,identity_dropped);
  g_print("C545D_AREF_FLUSH,rows=%u,dropped=%u\n",audio,identity_dropped);
}
/* Synthetic CI content fingerprint: normalize A-law to signed PCM sample words.
 * Not a cryptographic identity; require unique PTS, exact RTP key and count too.
 * No audio payload or hash is published to Actions output. */
static guint16 ci_alaw_word(guint8 code){
  guint a=code^0x55u,seg=(a>>4)&7u,q=a&15u;
  gint t=(gint)(seg?((2u*q+33u)<<(seg+2)):((2u*q+1u)<<3));
  return (guint16)((a&128u)?t:-t);
}
static guint64 ci_audio_sig(const guint8 *data,guint samples,gboolean alaw){
  guint64 hash=G_GUINT64_CONSTANT(14695981039346656037);
  for(guint i=0;i<samples;i++){
    guint16 v=alaw?ci_alaw_word(data[i]):GST_READ_UINT16_LE(data+2*i);
    hash=(hash^(guint64)v)*G_GUINT64_CONSTANT(1099511628211);
  }
  return hash;
}
static void audio_media_identity(guint stage,GstPad *pad,GstBuffer *buf){
  GstMapInfo m;
  guint unit=0;
  if(stage==3)unit=1;
  else{
    GstCaps *caps=gst_pad_get_current_caps(pad);
    if(caps&&gst_caps_get_size(caps)==1){
      const GstStructure *st=gst_caps_get_structure(caps,0);
      const gchar *fmt=gst_structure_get_string(st,"format");
      gint rate=0,ch=0;
      if(gst_structure_get_int(st,"rate",&rate)&&gst_structure_get_int(st,"channels",&ch)&&ch==1&&rate==(stage==4?8000:48000)){
        if(!g_strcmp0(fmt,"S16LE"))unit=2;
        else if(stage==5&&!g_strcmp0(fmt,"F32LE"))unit=4;
      }
    }
    if(caps)gst_caps_unref(caps);
  }
  guint n=0;guint64 sig=0;
  if(unit&&gst_buffer_map(buf,&m,GST_MAP_READ)){
    if(m.size>0&&m.size%unit==0&&m.size/unit<=48000){
      n=(guint)(m.size/unit);
      if(stage!=5)sig=ci_audio_sig(m.data,n,stage==3);
    }
    gst_buffer_unmap(buf,&m);
  }
  identity_save(stage,n,0,0,0,buf,sig);
}
static void ref_observe(guint stage,GstElement *e,GstBuffer *b){
  const gchar *name=GST_OBJECT_NAME(e);
  if(!safe_name(name))return;
  GstReferenceTimestampMeta *m=gst_buffer_get_reference_timestamp_meta(b,NULL);
  gboolean valid=m&&m->reference&&gst_caps_get_size(m->reference)==1&&
    gst_structure_has_name(gst_caps_get_structure(m->reference,0),"timestamp/x-ntp")&&GST_CLOCK_TIME_IS_VALID(m->timestamp);
  g_mutex_lock(&clock_lock);
  guint j;
  for(j=0;j<ref_count;j++)if(refs[j].stage==stage&&!strcmp(refs[j].name,name))break;
  if(clock_closed||j>=G_N_ELEMENTS(refs)){ref_overflow++;g_mutex_unlock(&clock_lock);return;}
  RefGroup *r=&refs[j];
  if(j==ref_count){ref_count++;r->stage=stage;g_strlcpy(r->name,name,sizeof(r->name));
    if(stage==3)r->depay_variant=factory_is(e,"rtppcmadepay2")?2:1;
  }
  r->rows++;
  if(valid){
    guint64 t=m->timestamp;
    if(r->meta){r->backward+=t<r->last;r->equal+=t==r->last;}
    else r->first=t;
    r->last=t;r->meta++;
    /* Compare changes in reference vs running PTS without publishing wall clock. */
    if(GST_BUFFER_PTS_IS_VALID(b)){
      gint64 d=(gint64)t-(gint64)GST_BUFFER_PTS(b);
      if(!r->delta_count)r->delta_min=r->delta_max=d;
      else{r->delta_min=MIN(r->delta_min,d);r->delta_max=MAX(r->delta_max,d);}
      r->delta_count++;
    }
  }else{if(m)r->invalid++;if(r->meta)r->missing_after++;}
  g_mutex_unlock(&clock_lock);
}
static void ref_flush(void){
  for(guint i=0;i<ref_count;i++){
    const RefGroup *r=&refs[i];
    g_print("C545D_REF_REAL_GROUP,stage=%u,group=%u,rows=%u,meta=%u,missing_after=%u,invalid=%u,backward=%u,equal=%u,span_ns=%lld,delta_count=%u,delta_range_ns=%llu\n",
      r->stage,i,r->rows,r->meta,r->missing_after,r->invalid,r->backward,r->equal,
      (long long)((gint64)r->last-(gint64)r->first),r->delta_count,(unsigned long long)(r->delta_max-r->delta_min));
    if(r->stage==3)g_print("C545D_REF_REAL_AUDIO_DEPAY,group=%u,variant=%u\n",i,r->depay_variant);
  }
  g_print("C545D_REF_REAL_FLUSH,groups=%u,overflow=%u\n",ref_count,ref_overflow);
}
static void clock_save(guint kind,guint id,guint seq,guint rtp,guint64 clock,gint64 us){
  g_mutex_lock(&clock_lock);
  if(!clock_closed&&clock_count<CLOCK_CAP){
    ClockRow *r=&clock_rows[clock_count++];
    r->kind=kind;r->ssrc=id;r->seq=seq;r->rtp=rtp;r->clock=clock;r->us=us;
  }else clock_dropped++;
  g_mutex_unlock(&clock_lock);
}
static void clock_flush(GObject *self,GstClockTime ts,GstElement *e,GstStateChange change,GstStateChangeReturn result){
  (void)self;(void)ts;
  if(!GST_IS_PIPELINE(e)||change!=GST_STATE_CHANGE_READY_TO_NULL||result==GST_STATE_CHANGE_FAILURE)return;
  g_mutex_lock(&clock_lock);
  if(!clock_closed&&clock_count){
    clock_closed=TRUE;
    for(guint i=0;i<clock_count;i++){
      const ClockRow *r=&clock_rows[i];
      if(r->kind<2)g_print("C545D_SR_CLOCK_REPORT,kind=%u,ssrc=%u,rtp=%u,clock=%llu,us=%lld\n",r->kind,r->ssrc,r->rtp,(unsigned long long)r->clock,(long long)r->us);
      else g_print("C545D_SR_CLOCK_PACKET,stage=%s,ssrc=%u,seq=%u,rtp=%u,us=%lld\n",r->kind==2?"jitter_in":"jitter_out",r->ssrc,r->seq,r->rtp,(long long)r->us);
    }
    g_print("C545D_SR_CLOCK_FLUSH,rows=%u,dropped=%u,shutdown=1\n",clock_count,clock_dropped);
    ref_flush();
    identity_flush();
    fflush(stdout);
  }
  g_mutex_unlock(&clock_lock);
}
static void sr_sync(GstElement *e,GstStructure *v,gpointer unused){
  (void)unused;
  if(!safe_name(GST_OBJECT_NAME(e))||g_atomic_int_add(&sr_rows,1)>=512)return;
  guint id=0,rate=0;guint64 sr=0,ntp=0,base=0,t=0;gint64 offset=0;
  gboolean common=gst_structure_get_uint(v,"ssrc",&id)&&gst_structure_get_uint(v,"clock-rate",&rate)&&
    gst_structure_get_uint64(v,"base-rtptime",&base)&&gst_structure_get_uint64(v,"base-time",&t);
  gboolean sr_fields=gst_structure_has_field(v,"sr-ext-rtptime")||gst_structure_has_field(v,"sr-ntpnstime");
  gboolean valid=common&&gst_structure_get_uint64(v,"sr-ext-rtptime",&sr)&&gst_structure_get_uint64(v,"sr-ntpnstime",&ntp);
  if(!sr_fields){
    guint64 clock_base=0,npt=0,ir=0,in=0;
    guint kind=0;
    if(common&&gst_structure_get_uint64(v,"inband-ext-rtptime",&ir)&&gst_structure_get_uint64(v,"inband-ntpnstime",&in))kind=2;
    else if(common&&!gst_structure_has_field(v,"inband-ext-rtptime")&&!gst_structure_has_field(v,"inband-ntpnstime")&&
      gst_structure_get_uint64(v,"clock-base",&clock_base)&&gst_structure_get_uint64(v,"npt-start",&npt))kind=1;
    g_print("C545D_RTSP_NON_SR,group=%s,kind=%u,ssrc=%u,base_ns=%llu\n",
      GST_OBJECT_NAME(e),kind,id,(unsigned long long)t);
    return;
  }
  gint64 observed=g_get_monotonic_time();
  g_object_get(e,"ts-offset",&offset,NULL);
  if(valid)clock_save(1,id,0,(guint32)sr,ntp,observed);
  g_print("C545D_RTSP_SR_SYNC,group=%s,valid=%d,ssrc=%u,rate=%u,sr=%llu,ntp=%llu,base=%llu,base_ns=%llu,offset=%lld\n",
    GST_OBJECT_NAME(e),valid,id,rate,(unsigned long long)sr,(unsigned long long)ntp,(unsigned long long)base,(unsigned long long)t,(long long)offset);
}
static void sr_input(GstElement *e,GstPad *pad,GstBuffer *b){
  GQuark q=g_quark_from_static_string("c545d-ci-sr-observer");
  if(!g_object_get_qdata(G_OBJECT(e),q)&&g_object_replace_qdata(G_OBJECT(e),q,NULL,GINT_TO_POINTER(1),NULL,NULL))
    g_signal_connect_after(e,"handle-sync",G_CALLBACK(sr_sync),NULL);
  if(g_strcmp0(GST_PAD_NAME(pad),"sink_rtcp"))return;
  GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;GstRTCPPacket p;
  if(!gst_rtcp_buffer_map(b,GST_MAP_READ,&r))return;
  if(gst_rtcp_buffer_get_first_packet(&r,&p))do{
    if(gst_rtcp_packet_get_type(&p)==GST_RTCP_TYPE_SR&&safe_name(GST_OBJECT_NAME(e))&&g_atomic_int_add(&sr_rows,1)<512){
      guint32 id=0,rtp=0;guint64 ntp=0;
      gst_rtcp_packet_sr_get_sender_info(&p,&id,&ntp,&rtp,NULL,NULL);
      clock_save(0,id,0,rtp,ntp,g_get_monotonic_time());
      g_print("C545D_RTSP_SR_WIRE,group=%s,ssrc=%u,rtp=%u,ntp=%llu\n",GST_OBJECT_NAME(e),id,rtp,(unsigned long long)ntp);
    }
  }while(gst_rtcp_packet_move_to_next(&p));
  gst_rtcp_buffer_unmap(&r);
}
static void packet_stage(SyncTrace *self,GstPad *pad,GstBuffer *buf,gboolean input){
  GstElement *e=gst_pad_get_parent_element(pad);
  if(!e)return;
  const gchar *stage=NULL;
  if(factory_is(e,"rtpjitterbuffer")){
    if(input)sr_input(e,pad,buf);
    if(input&&g_strcmp0(GST_PAD_NAME(pad),"sink")){gst_object_unref(e);return;}
    stage=input?"jitter_in":"jitter_out";
  }
  else if(input&&factory_is(e,"rtph264depay"))stage="depay_in";
  if(stage&&safe_name(GST_OBJECT_NAME(e))){
    GstRTPBuffer r=GST_RTP_BUFFER_INIT;
    if(gst_rtp_buffer_map(buf,GST_MAP_READ,&r)){
      guint pt=gst_rtp_buffer_get_payload_type(&r);
      if(!input&&factory_is(e,"rtpjitterbuffer")){
        if(pt==96&&gst_rtp_buffer_get_marker(&r)){
          ref_observe(0,e,buf);
          identity_save(0,0,gst_rtp_buffer_get_ssrc(&r),gst_rtp_buffer_get_seq(&r),gst_rtp_buffer_get_timestamp(&r),buf,0);
        }
        if(pt==8){
          ref_observe(1,e,buf);
          guint n=gst_rtp_buffer_get_payload_len(&r);
          const guint8 *data=(const guint8*)gst_rtp_buffer_get_payload(&r);
          guint64 sig=(data&&n>0&&n<=48000)?ci_audio_sig(data,n,TRUE):0;
          identity_save(2,n,gst_rtp_buffer_get_ssrc(&r),gst_rtp_buffer_get_seq(&r),gst_rtp_buffer_get_timestamp(&r),buf,sig);
        }
      }
      if(gst_rtp_buffer_get_payload_type(&r)==96&&gst_rtp_buffer_get_marker(&r)&&g_atomic_int_add(&self->rtp_rows,1)<12000) {
        if(factory_is(e,"rtpjitterbuffer"))
          clock_save(input?2:3,gst_rtp_buffer_get_ssrc(&r),gst_rtp_buffer_get_seq(&r),gst_rtp_buffer_get_timestamp(&r),0,g_get_monotonic_time());
        g_print("C545D_RTP_PACKET,stage=%s,group=%s,ssrc=%u,seq=%u,rtp=%u,pts=%llu,dts=%llu,running=%llu\n",
          stage,GST_OBJECT_NAME(e),gst_rtp_buffer_get_ssrc(&r),gst_rtp_buffer_get_seq(&r),gst_rtp_buffer_get_timestamp(&r),
          (unsigned long long)GST_BUFFER_PTS(buf),(unsigned long long)GST_BUFFER_DTS(buf),(unsigned long long)stage_running(pad,buf));
        if(g_str_equal(stage,"jitter_out")){
          gint mode=-1;gint64 offset=0;
          g_object_get(e,"mode",&mode,"ts-offset",&offset,NULL);
          g_print("C545D_JITTER_STATE,ssrc=%u,seq=%u,rtp=%u,mode=%d,offset=%lld\n",
            gst_rtp_buffer_get_ssrc(&r),gst_rtp_buffer_get_seq(&r),gst_rtp_buffer_get_timestamp(&r),mode,(long long)offset);
        }
      }
      gst_rtp_buffer_unmap(&r);
    }
  }
  if(!input){
    if(factory_is(e,"rtph264depay"))ref_observe(2,e,buf);
    else if(factory_is(e,"rtppcmadepay")||factory_is(e,"rtppcmadepay2")){ref_observe(3,e,buf);audio_media_identity(3,pad,buf);}
    else if(factory_is(e,"avdec_h264"))ref_observe(4,e,buf);
    else if(factory_is(e,"alawdec")){ref_observe(5,e,buf);audio_media_identity(4,pad,buf);}
    else if(factory_is(e,"audioresample")){ref_observe(6,e,buf);audio_media_identity(5,pad,buf);}
  }
  const gchar *media=NULL;
  if(factory_is(e,"rtph264depay")&&!input)media="depay_out";
  if(factory_is(e,"avdec_h264"))media=input?"decoder_in":"decoder_out";
  if(media&&safe_name(GST_OBJECT_NAME(e))&&g_atomic_int_add(&self->rtp_rows,1)<12000)
    g_print("C545D_RTP_MEDIA,stage=%s,group=%s,pts=%llu,running=%llu,duration=%llu\n",
      media,GST_OBJECT_NAME(e),(unsigned long long)GST_BUFFER_PTS(buf),(unsigned long long)stage_running(pad,buf),(unsigned long long)GST_BUFFER_DURATION(buf));
  gst_object_unref(e);
}
static void chain_stage(SyncTrace *self,guint64 ts,GstPad *pad,GstBuffer *buf){
  (void)ts;packet_stage(self,pad,buf,TRUE);
}
static void chain_list_stage(SyncTrace *self,guint64 ts,GstPad *pad,GstBufferList *list){
  (void)ts;for(guint i=0;i<gst_buffer_list_length(list);i++)packet_stage(self,pad,gst_buffer_list_get(list,i),TRUE);
}
static void push_list_stage(SyncTrace *self,guint64 ts,GstPad *pad,GstBufferList *list){
  (void)ts;for(guint i=0;i<gst_buffer_list_length(list);i++)packet_stage(self,pad,gst_buffer_list_get(list,i),FALSE);
}
static void observe(SyncTrace *self,guint64 clock_ts,GstPad *pad,GstBuffer *buf){
  (void)clock_ts;
  packet_stage(self,pad,buf,FALSE);
  if(g_atomic_int_get(&self->rows)>=8000&&g_atomic_int_get(&self->audio_rows)>=8000)return;
  GstPad *peer=gst_pad_get_peer(pad);
  GstElement *src=gst_pad_get_parent_element(pad);
  GstElement *dst=peer?gst_pad_get_parent_element(peer):NULL;
  observe_audio(self,pad,buf,src,dst);
  const gchar *stage=NULL,*name=NULL,*port=NULL;
  gboolean mixed=FALSE;
  if(factory_is(src,"videorate")){
    stage="rate_out";name=GST_OBJECT_NAME(src);port=GST_OBJECT_NAME(pad);
  }else if(factory_is(dst,"videorate")){
    stage="rate_in";name=GST_OBJECT_NAME(dst);port=GST_OBJECT_NAME(peer);
  }else if(factory_is(dst,"compositor")){
    stage="mix_in";name=GST_OBJECT_NAME(dst);port=GST_OBJECT_NAME(peer);
  }else if(factory_is(src,"compositor")){
    stage="mix_out";name=GST_OBJECT_NAME(src);port=GST_OBJECT_NAME(pad);mixed=TRUE;
  }
  if(stage&&safe_name(name)&&safe_name(port)){
    GstCaps *caps=gst_pad_get_current_caps(pad);
    GstEvent *ev=gst_pad_get_sticky_event(pad,GST_EVENT_SEGMENT,0);
    GstVideoInfo vi;GstVideoFrame vf;
    GstClockTime t=GST_CLOCK_TIME_NONE;
    const GstSegment *seg=NULL;
    if(ev)gst_event_parse_segment(ev,&seg);
    if(seg&&seg->format==GST_FORMAT_TIME&&GST_BUFFER_PTS_IS_VALID(buf))
      t=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(buf));
    if(caps&&GST_CLOCK_TIME_IS_VALID(t)&&t<=30*GST_SECOND&&
       gst_video_info_from_caps(&vi,caps)&&
       (GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420||
        GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_NV12||
        GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_YV12)&&
       gst_video_frame_map(&vf,&vi,buf,GST_MAP_READ)){
      guint l=bright(&vf,mixed,0),r=mixed?bright(&vf,TRUE,1):2;
      if(g_str_equal(stage,"rate_in")){
        guint w=GST_VIDEO_FRAME_COMP_WIDTH(&vf,0),height=GST_VIDEO_FRAME_COMP_HEIGHT(&vf,0);
        const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
        if(w>=640&&height>=360&&stride>0){
          guint id=0,valid=1;
          for(guint b=0;b<12;b++){
            guint x=(b+2)*w/16,yy=3*height/32;
            guint sum=0;
            for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[(yy+dy)*stride+x+dx];
            guint bit=sum>=25*180?1:sum<=25*70?0:2;
            if(bit==2||(b==0&&bit!=1)||(b==11&&bit!=0))valid=0;
            if(b>0&&b<11&&bit==1)id|=1u<<(b-1);
          }
          if(valid)identity_save(1,id,0,0,0,buf,0);
          g_print("C545D_FRAME_RECEIVER,group=%s,id=%u,valid=%u,bright=%u,running_ns=%llu,pts_ns=%llu\n",
             name,id,valid,l,(unsigned long long)t,(unsigned long long)GST_BUFFER_PTS(buf));
        }
      }
      gst_video_frame_unmap(&vf);
      if(g_atomic_int_add(&self->rows,1)<8000){
        g_print("C545D_SYNC_TRACE,stage=%s,element=%s,pad=%s,pts_ns=%" G_GUINT64_FORMAT
                ",running_ns=%" G_GUINT64_FORMAT ",left=%u,right=%u\n",
                stage,name,port,GST_BUFFER_PTS(buf),t,l,r);
      }
    }
    if(ev)gst_event_unref(ev);
    if(caps)gst_caps_unref(caps);
  }
  if(src)gst_object_unref(src);
  if(dst)gst_object_unref(dst);
  if(peer)gst_object_unref(peer);
}
static void sync_trace_class_init(SyncTraceClass *klass){(void)klass;}
static void sync_trace_init(SyncTrace *self){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return;
  gst_tracing_register_hook(GST_TRACER(self),"element-change-state-post",G_CALLBACK(clock_flush));
  gst_tracing_register_hook(GST_TRACER(self),"pad-push-pre",G_CALLBACK(observe));
  gst_tracing_register_hook(GST_TRACER(self),"pad-push-list-pre",G_CALLBACK(push_list_stage));
  gst_tracing_register_hook(GST_TRACER(self),"pad-chain-pre",G_CALLBACK(chain_stage));
  gst_tracing_register_hook(GST_TRACER(self),"pad-chain-list-pre",G_CALLBACK(chain_list_stage));
}
static gboolean plugin_init(GstPlugin *p){
  return gst_tracer_register(p,"c545dsynctrace",sync_trace_get_type());
}
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR,GST_VERSION_MINOR,c545dsynctrace,
  "CI-only synthetic video timing trace",plugin_init,"1.0","LGPL",PACKAGE,"https://gstreamer.freedesktop.org/")
