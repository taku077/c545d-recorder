/* CI only: invoke the actual live worker's SR capture, packet attribution,
 * parser-header latch and rejection diagnostics with controlled RTCP bytes.
 * No network, no encoded picture or claim of source-clock truth. */
#define C545D_CI_NATIVE_RECEIVER_NONE 1
#define main c545d_hour_reject_worker_main
#include "c545d_native_sr_latch_hour_ci.c"
#undef main
#define REQUIRE(x) do{if(!(x)){fprintf(stderr,"C545D_SR_REJECT_FIXTURE_FAIL,line=%d\n",__LINE__);goto done;}}while(0)
static gboolean inject_sr(SrState *s,guint32 tick,guint64 ns){
  GstBuffer *b=gst_rtcp_buffer_new(1500);GstRTCPBuffer r=GST_RTCP_BUFFER_INIT;
  if(!b)return FALSE;
  gboolean ok=gst_rtcp_buffer_map(b,GST_MAP_READWRITE,&r);
  if(ok){
    GstRTCPPacket p;ok=gst_rtcp_buffer_add_packet(&r,GST_RTCP_TYPE_SR,&p);
    if(ok){
      guint64 ntp=gst_util_uint64_scale_ceil(ns,G_GUINT64_CONSTANT(1)<<32,GST_SECOND);
      gst_rtcp_packet_sr_set_sender_info(&p,7,ntp,tick,0,0);
    }
    gst_rtcp_buffer_unmap(&r);
  }
  if(ok){guint64 before=s->total;SrTap tap={0};tap.owner=s;tap.session=0;
    sr_receive(&tap,b);ok=s->total==before+1&&!s->invalid;}
  gst_buffer_unref(b);return ok;
}
static gboolean inject_packet(Attr *a,GstCaps *caps,guint16 seq,guint32 tick,guint64 pts,gboolean marker,guint64 ref,guint64 version){
  GstBuffer *b=gst_rtp_buffer_new_allocate(4,0,0);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b)return FALSE;
  gboolean ok=gst_rtp_buffer_map(b,GST_MAP_WRITE,&r);
  if(ok){gst_rtp_buffer_set_seq(&r,seq);gst_rtp_buffer_set_timestamp(&r,tick);gst_rtp_buffer_set_ssrc(&r,7);
    gst_rtp_buffer_set_marker(&r,marker);gst_rtp_buffer_set_payload_type(&r,96);
    memset(gst_rtp_buffer_get_payload(&r),0,4);gst_rtp_buffer_unmap(&r);
    GST_BUFFER_PTS(b)=pts;ok=gst_buffer_add_reference_timestamp_meta(b,caps,ref,GST_CLOCK_TIME_NONE)!=NULL;}
  if(ok){attr_record(a,b);AttrRow *row=&a->rows[(a->total-1)%ATTR_CAP];ok=row->valid&&row->version==version;}
  gst_buffer_unref(b);return ok;
}
static GstBuffer *fixture_au(GstCaps *caps,guint64 pts,guint64 a,guint64 b){
  const guint8 payload[]={0,0,0,1,0x65,0x80};
  GstBuffer *out=gst_buffer_new_allocate(NULL,sizeof payload,NULL);
  if(!out)return NULL;
  GST_BUFFER_PTS(out)=pts;
  if(gst_buffer_fill(out,0,payload,sizeof payload)!=sizeof payload||
    !gst_buffer_add_reference_timestamp_meta(out,caps,a,GST_CLOCK_TIME_NONE)||
    (a!=b&&!gst_buffer_add_reference_timestamp_meta(out,caps,b,GST_CLOCK_TIME_NONE))){gst_buffer_unref(out);return NULL;}
  return out;
}
static gboolean store_event(GstPad *pad,GstEvent *event){
  if(!event)return FALSE;
  gboolean ok=gst_pad_store_sticky_event(pad,event)==GST_FLOW_OK;gst_event_unref(event);return ok;
}
static gboolean trial(gint64 shift,gboolean accept){
  SrState sr={0};Attr a={0};g_mutex_init(&sr.lock);g_mutex_init(&a.lock);a.sr=&sr;
  GstCaps *domain=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstCaps *video=gst_caps_from_string("video/x-h264,stream-format=(string)byte-stream,alignment=(string)au");
  GstPad *pad=gst_pad_new("fixture",GST_PAD_SRC);GstBuffer *prior=NULL,*conflict=NULL,*copy=NULL;
  gboolean ok=FALSE;
  guint64 anchor=100*GST_SECOND,r1=0,r2=0,r3=0;
  guint64 target=anchor+gst_util_uint64_scale(12000,GST_SECOND,90000);
  guint64 next=shift>0?target+(guint64)shift:target-(guint64)(-shift);
  REQUIRE(domain&&video&&pad&&gst_pad_set_active(pad,TRUE));
  REQUIRE(store_event(pad,gst_event_new_stream_start("fixture"))&&store_event(pad,gst_event_new_caps(video)));
  REQUIRE(inject_sr(&sr,0,anchor)&&sr_project(&sr.rows[0],6000,&r1)&&sr_project(&sr.rows[0],12000,&r2)&&r2==target);
  REQUIRE(inject_packet(&a,domain,100,0,0,TRUE,anchor,1));
  REQUIRE(inject_packet(&a,domain,101,6000,66666667,TRUE,r1,1));
  prior=fixture_au(domain,66666667,r1,r1);REQUIRE(prior);
  REQUIRE(latch_parser(&a,pad,prior,0)==NULL&&a.have_prev);
  REQUIRE(inject_packet(&a,domain,102,12000,133333334,FALSE,r2,1));
  REQUIRE(inject_packet(&a,domain,103,12000,133333334,FALSE,r2,1));
  REQUIRE(inject_sr(&sr,12000,next)&&sr_project(&sr.rows[1],12000,&r3)&&r3==next);
  for(guint i=0;i<3;i++)REQUIRE(inject_packet(&a,domain,(guint16)(104+i),12000,133333334,i==2,r3,2));
  conflict=fixture_au(domain,133333334,r2,r3);REQUIRE(conflict);
  /* Exercise logging after the ordinary first-16-conflict cap. */
  a.attempted=16;
  copy=latch_parser(&a,pad,conflict,0);
  NtpAudit raw,out;REQUIRE(audit_ntp(conflict,&raw)==RT_DOMAIN&&raw.span==(guint64)(shift>0?shift:-shift));
  REQUIRE(a.attempted==17&&a.fixed==(accept?1u:0u)&&a.rejected==(accept?0u:1u));
  if(accept){
    REQUIRE(copy&&copy!=conflict&&audit_ntp(copy,&out)==RT_OK&&out.count==1&&a.have_prev);
    GstReferenceTimestampMeta *meta=gst_buffer_get_reference_timestamp_meta(copy,domain);
    guint8 original[6],repaired[6];
    REQUIRE(meta&&meta->timestamp==r2&&a.prev.ref==r2&&GST_BUFFER_PTS(copy)==GST_BUFFER_PTS(conflict));
    REQUIRE(gst_buffer_get_size(copy)==sizeof repaired&&gst_buffer_get_size(conflict)==sizeof original&&
      gst_buffer_extract(conflict,0,original,sizeof original)==sizeof original&&
      gst_buffer_extract(copy,0,repaired,sizeof repaired)==sizeof repaired&&!memcmp(original,repaired,sizeof original));
  }
  else REQUIRE(!copy&&!a.have_prev);
  printf("C545D_SR_REJECT_FIXTURE_PASS,shift_ns=%lld,accepted=%u,attempted=17,original_unchanged=1,sr_count=2,fixture_only=1\n",
    (long long)shift,accept?1u:0u);
  ok=TRUE;
done:
  gst_clear_buffer(&copy);gst_clear_buffer(&prior);gst_clear_buffer(&conflict);
  if(pad){gst_pad_set_active(pad,FALSE);gst_object_unref(pad);}
  attr_clear(&a);sr_close(&sr,NULL,0);
  if(domain)gst_caps_unref(domain);if(video)gst_caps_unref(video);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);
  gboolean ok=none_origin_selftest()&&trial(225890,TRUE)&&trial(500000,TRUE)&&trial(-500000,TRUE)&&
    trial(500001,FALSE)&&trial(-500001,FALSE)&&trial(948223,FALSE)&&trial(-948223,FALSE)&&
    trial(1389890,FALSE)&&trial(-1389890,FALSE);
  gst_deinit();return ok?0:3;
}
