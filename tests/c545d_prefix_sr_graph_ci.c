/* Appended to extracted worker types and lookups by c545d_prefix_sr_graph_ci.py. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_audio_identity_ci.h"
#include "../native/recorder/c545d_epoch_gate.h"
static GstSample *make_row(guint t,guint i,guint64 pts,guint64 ref,GstCaps *caps){
  GstBuffer *b=gst_buffer_new_allocate(NULL,t==2?640:1280*720*3/2,NULL);
  GstMapInfo map;
  g_assert_true(gst_buffer_map(b,&map,GST_MAP_WRITE));
  if(t==2){
    g_assert_true(c545d_audio_id_fill(map.data,map.size,40+i));
    g_assert_cmpint(c545d_audio_id_read(map.data,map.size),==,40+i);
  }else{
    memset(map.data,128,map.size);
    memset(map.data,16,1280*720);
    guint value=t*512+10+i;
    for(guint bit=0;bit<12;bit++){
      if(!bit||(bit<11&&(value&(1u<<(bit-1)))))
        for(guint y=40;y<92;y++)memset(map.data+y*1280+(bit+2)*80-20,235,40);
    }
  }
  gst_buffer_unmap(b,&map);
  GST_BUFFER_PTS(b)=pts;
  GST_BUFFER_DURATION(b)=t==2?40*GST_MSECOND:GST_SECOND/15;
  GstCaps *ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  gst_buffer_add_reference_timestamp_meta(b,ntp,ref,GST_CLOCK_TIME_NONE);
  GstSample *s=gst_sample_new(b,caps,NULL,NULL);
  gst_caps_unref(ntp);gst_buffer_unref(b);
  return s;
}

int main(int argc,char **argv){
  if(argc!=4)return 2;
  g_setenv("C545D_CI_INDEPENDENT_SOURCE","1",TRUE);
  gst_init(NULL,NULL);
  guint cut=atoi(argv[1]),fault=atoi(argv[2]);
  g_assert(cut>=3&&cut<=5&&fault<=3);
  SrState states[2]={0};
  Attr attr[2]={0};
  RejectRtpTrace trace={0},*reject_rtp=&trace;
  trace.sr=states;
  GstSample *held[3],*second_held[3];
  RetainedAudioFifo restart_rows={0};
  ReservationSr postact_proof={0};
  RejectSource reservation_ids[3];
  RtClock old={0},*clock=&old,current={0},*live_clock=&current;
  guint64 last_committed_raw[3]={0},base=4*GST_SECOND,origin=200*GST_MSECOND;
  GstElement *out=build_output();
  g_assert_nonnull(out);
  GstElement *mux=gst_bin_get_by_name(GST_BIN(out),"mux");
  g_object_set(mux,"location",argv[3],NULL);
  gst_object_unref(mux);
  GstBus *bus=gst_element_get_bus(out);
  GstAppSrc *src[3];
  GstSegment segs[3];
  for(guint t=0;t<3;t++){
    char name[]="o0";name[1]+=t;
    src[t]=GST_APP_SRC(gst_bin_get_by_name(GST_BIN(out),name));
    gst_segment_init(&segs[t],GST_FORMAT_TIME);
    GstCaps *caps=t==2?gst_caps_from_string("audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1"):
      gst_app_src_get_caps(src[t]);
    if(t==2)gst_app_src_set_caps(src[t],caps);
    SrState *s=&states[t==1];
    guint rate=t==2?8000:90000;
    reservation_ids[t]=(RejectSource){TRUE,t,17+t,rate};
    old.last_ref[t]=base;
    s->rows[s->total++]=(SrRow){17+t,0,G_GUINT64_CONSTANT(4)<<32,100,t};
    if(t<2)attr[t].sr=s;
    for(guint i=0;i<(t==2?4:3);i++){
      guint tick=i?rate/5+(i-1)*(t==2?320:6000):0;
      guint64 pts=gst_util_uint64_scale(tick,GST_SECOND,rate);
      if(t==2)trace.row[trace.n++]=(RejectRtpRow){pts,base+pts,200,19,tick,rate,TRUE};
      else attr[t].rows[attr[t].total++]=(AttrRow){.pts=pts,.ref=base+pts,.version=1,
        .ssrc=17+t,.tick=tick,.session=t,.valid=TRUE};
      if(!i)continue;
      GstSample *sample=make_row(t,i,pts,base+pts,caps);
      if(i==1)held[t]=sample;
      else if(i==2)second_held[t]=sample;
      else g_assert_true(retained_audio_append(&restart_rows,&sample));
    }
    gst_caps_unref(caps);
  }
  g_assert_true(reservation_rejoin(&postact_proof,attr,reject_rtp,last_committed_raw,
    clock,reservation_ids,held,second_held,&restart_rows));
  g_assert_cmpint(rt_begin(live_clock,2,old.last_ref,last_committed_raw,TRUE),==,RT_OK);
  C545dEpochGate gate={0};
  g_assert_true(c545d_epoch_begin(&gate,2));
  guint64 sent[3]={0},limits[3]={8,8,8},bytes[3]={16000000,16000000,5120};
  guint64 deadline=gst_util_get_timestamp()+240*GST_MSECOND;
  g_assert(gst_element_set_state(out,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  g_assert_true(reservation_sr_snapshot_current(&postact_proof));
  PartialSrWitness prefix_keys={0};
  gboolean natural=TRUE,six_mode=TRUE,postact_checked=TRUE,six_complete=FALSE;
  gboolean four_wire=FALSE,partial_wire_denied=FALSE;
  guint partial_arm_fifo=0;guint64 late_sr_decision_time=0;
  gboolean prefix_denied=FALSE,postact_abort=FALSE,guard_sr_refused=FALSE;
  C545dEpochReason drain_reason=C545D_E_DOMAIN;
  const char *hold_abort=NULL;
  RtClock before={0};
  /* CAPTURE */
  for(guint n=0;n<=cut;n++){
    guint k=(n+2)%3;
    gboolean first_triplet=n>=3;
    if(n==cut){
      SrState *s=&states[fault==1];
      SrRow update=s->rows[fault>=2];update.arrival=300;
      if(fault==3){update.tick+=8000;update.ntp+=G_GUINT64_CONSTANT(1)<<32;}
      else update.ntp+=G_GUINT64_CONSTANT(1)<<26;
      s->rows[s->total++]=update;
      before=current;
    }
    GstSample **owner=sent[k]?&second_held[k]:&held[k];
    GstSample *sample=*owner;
    GstBuffer *buf=gst_sample_get_buffer(sample);RtResult why;GstFlowReturn flow;
    /* CHECK */
    /* ADMIT */
    g_assert_cmpint(ar,==,C545D_RT_PUSHED);
    g_assert_true(c545d_epoch_accept(&gate,2,k));
    sent[k]++;
    printf("accepted %u %u\n",k,(unsigned)(sent[k]+(k==2?40:10)));
    gst_sample_unref(sample);*owner=NULL;
  }
  goto drain;
done:
  g_error("unexpected empty-prefix path");
drain:
  g_assert(gst_util_get_timestamp()<deadline);
  g_assert(!postact_abort&&!guard_sr_refused);
  if(prefix_denied)g_assert(memcmp(&before,&current,sizeof current)==0);
  guint released=0;
  for(guint k=0;k<3;k++){
    if(held[k]){gst_sample_unref(held[k]);released++;}
    if(second_held[k]){gst_sample_unref(second_held[k]);released++;}
  }
  g_assert(restart_rows.n==1&&!restart_rows.retired);
  retained_audio_clear(&restart_rows);
  g_assert(restart_rows.discarded==1&&released+sent[0]+sent[1]+sent[2]==6);
  g_assert_true(c545d_epoch_request(&gate,drain_reason));
  for(guint k=0;k<3;k++){
    g_assert_cmpint(gst_app_src_end_of_stream(src[k]),==,GST_FLOW_OK);
    g_assert_true(c545d_epoch_track_eos(&gate,2,k));
  }
  for(;;){
    GstMessage *m=gst_bus_timed_pop(bus,10*GST_SECOND);
    g_assert_nonnull(m);
    if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR){
      GError *err=NULL;gst_message_parse_error(m,&err,NULL);g_error("%s",err->message);
    }
    gboolean eos=GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
    const GstStructure *st=gst_message_get_structure(m);
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-opened"))
      g_assert_true(c545d_epoch_fragment(&gate,2,TRUE));
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-closed"))
      g_assert_true(c545d_epoch_fragment(&gate,2,FALSE));
    gst_message_unref(m);
    if(eos)break;
  }
  g_assert_true(c545d_epoch_output_eos(&gate,2));
  g_assert(gate.closed_fragments==1);
  for(guint k=0;k<3;k++){
    g_assert(!gst_app_src_get_current_level_buffers(src[k])&&
      !gst_app_src_get_current_level_bytes(src[k])&&gate.accepted[k]==sent[k]);
    gst_object_unref(src[k]);
  }
  GstState state;
  g_assert(gst_element_set_state(out,GST_STATE_NULL)!=GST_STATE_CHANGE_FAILURE);
  g_assert(gst_element_get_state(out,&state,NULL,GST_SECOND)==GST_STATE_CHANGE_SUCCESS&&state==GST_STATE_NULL);
  g_assert_true(c545d_epoch_seal(&gate,2,TRUE,TRUE));
  printf("denied %u released %u fifo_discarded %u eos %u null 1\n",
    prefix_denied,released,restart_rows.discarded,gate.eos_mask);
  gst_object_unref(bus);gst_object_unref(out);
  gst_deinit();
  return 0;
}
