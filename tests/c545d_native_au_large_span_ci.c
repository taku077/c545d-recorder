/* CI only: finite real H264 -> RTP -> depay/parser/avdec_h264.
 * Compare two decode paths fed exactly the same captured RTP bytes.
 * Injected mapping versions are controlled fixture facts, not live SR proof.
 * Independent content comparison is after decode, not part of admission. */
#define main c545d_native_buffer_fixture_main
#include "c545d_native_au_latch_buffer_ci.c"
#undef main
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#define FRAMES 12u
#define TOTAL (FRAMES*CAP)
typedef struct {GstBuffer *p[TOTAL];guint n;GstCaps *caps;} Stream;
typedef struct {guint64 pts[FRAMES];gchar hash[FRAMES][65];guint n,meta_seen,conflicts;} Decoded;
static void stream_clear(Stream *s){
  for(guint i=0;i<s->n;i++)gst_clear_buffer(&s->p[i]);
  if(s->caps)gst_caps_unref(s->caps);memset(s,0,sizeof(*s));
}
static gboolean capture(Stream *s){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("videotestsrc num-buffers=12 pattern=snow ! video/x-raw,format=I420,width=160,height=120,framerate=15/1 ! x264enc tune=zerolatency speed-preset=medium pass=qual quantizer=24 key-int-max=1 bframes=0 ! video/x-h264,stream-format=byte-stream,alignment=au ! rtph264pay mtu=600 aggregate-mode=none pt=96 seqnum-offset=65530 timestamp-offset=4294961296 ssrc=7 ! appsink name=s sync=false",&err);
  GstElement *sink=NULL;gboolean ok=FALSE;guint markers=0;
  if(err||!p)goto done;
  sink=gst_bin_get_by_name(GST_BIN(p),"s");
  if(!sink||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(;;){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),5*GST_SECOND);
    if(!sample){ok=gst_app_sink_is_eos(GST_APP_SINK(sink))&&markers==FRAMES;break;}
    GstCaps *caps=gst_sample_get_caps(sample);GstBuffer *buf=gst_sample_get_buffer(sample);
    Id id;
    if(!caps||!buf||s->n>=TOTAL||!id_read(buf,&id)||id.ssrc!=7||
       (s->caps&&!gst_caps_is_equal(s->caps,caps))){gst_sample_unref(sample);goto done;}
    if(!s->caps)s->caps=gst_caps_ref(caps);
    s->p[s->n++]=gst_buffer_ref(buf);markers+=id.marker?1u:0u;
    gst_sample_unref(sample);
  }
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(sink)gst_object_unref(sink);if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok;
}
static GstPadProbeReturn audit_depay(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Decoded *d=data;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  if(b){
    gpointer it=NULL;GstMeta *m;guint64 first=GST_CLOCK_TIME_NONE;guint n=0;gboolean bad=FALSE;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
      if(!is_ntp(r))continue;
      if(!GST_CLOCK_TIME_IS_VALID(r->timestamp)||(n&&r->timestamp!=first))bad=TRUE;
      if(!n)first=r->timestamp;n++;
    }
    if(n)d->meta_seen++;if(bad)d->conflicts++;
  }
  return GST_PAD_PROBE_OK;
}
static gboolean frame_hash(GstSample *sample,gchar out[65]){
  GstVideoInfo vi;GstVideoFrame vf;
  GstBuffer *b=gst_sample_get_buffer(sample);GstCaps *caps=gst_sample_get_caps(sample);
  if(!b||!caps||!gst_video_info_from_caps(&vi,caps)||GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||
     GST_VIDEO_INFO_WIDTH(&vi)!=160||GST_VIDEO_INFO_HEIGHT(&vi)!=120||
     !gst_video_frame_map(&vf,&vi,b,GST_MAP_READ))return FALSE;
  GChecksum *sum=g_checksum_new(G_CHECKSUM_SHA256);
  for(guint k=0;k<3;k++){
    const guint8 *row=GST_VIDEO_FRAME_COMP_DATA(&vf,k);
    gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,k);
    for(guint y=0;y<(guint)GST_VIDEO_FRAME_COMP_HEIGHT(&vf,k);y++)
      g_checksum_update(sum,row+(gssize)y*stride,GST_VIDEO_FRAME_COMP_WIDTH(&vf,k));
  }
  memcpy(out,g_checksum_get_string(sum),65);
  g_checksum_free(sum);gst_video_frame_unmap(&vf);return TRUE;
}
static gboolean decode(const Stream *s,Decoded *d){
  GError *err=NULL;
  GstElement *p=gst_parse_launch("appsrc name=a format=time block=false ! rtph264depay name=dep ! video/x-h264,alignment=au ! h264parse ! avdec_h264 ! video/x-raw,format=I420 ! appsink name=s sync=false",&err);
  GstElement *src=NULL,*sink=NULL,*dep=NULL;GstPad *pad=NULL;gulong token=0;GstBus *bus=NULL;gboolean ok=FALSE;
  if(err||!p)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"a");sink=gst_bin_get_by_name(GST_BIN(p),"s");dep=gst_bin_get_by_name(GST_BIN(p),"dep");
  if(!src||!sink||!dep)goto done;
  pad=gst_element_get_static_pad(dep,"src");if(!pad)goto done;
  token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,audit_depay,d,NULL);if(!token)goto done;
  gst_app_src_set_caps(GST_APP_SRC(src),s->caps);
  bus=gst_element_get_bus(p);
  if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=0;i<s->n;i++)
    if(gst_app_src_push_buffer(GST_APP_SRC(src),gst_buffer_ref(s->p[i]))!=GST_FLOW_OK)goto done;
  if(gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  for(;;){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),5*GST_SECOND);
    if(!sample){ok=gst_app_sink_is_eos(GST_APP_SINK(sink))&&d->n==FRAMES;break;}
    GstBuffer *b=gst_sample_get_buffer(sample);
    if(!b||d->n>=FRAMES||!GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(b))||
       !frame_hash(sample,d->hash[d->n])){gst_sample_unref(sample);goto done;}
    d->pts[d->n++]=GST_BUFFER_PTS(b);gst_sample_unref(sample);
  }
  GstMessage *m=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR);
  if(m){gst_message_unref(m);ok=FALSE;}
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(token)gst_pad_remove_probe(pad,token);
  if(pad)gst_object_unref(pad);if(bus)gst_object_unref(bus);
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);if(dep)gst_object_unref(dep);
  if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok;
}
/* Owned encoder PTS grid is independent of the injected reference metadata.
 * 1.4ms is a declared generator error budget, NOT a real camera tolerance.
 * This fixture does not infer that budget from competing references. */
#define FIXTURE_ERROR_NS G_GUINT64_CONSTANT(1400000)
#define INJECTED_DELTA_NS G_GUINT64_CONSTANT(1389890)
/* One 90kHz tick rounded upward, plus one ns for integer conversions.
 * This is separate from the injected sender mapping error budget. */
#define RTP_QUANT_NS G_GUINT64_CONSTANT(11113)
#define FIXTURE_ORACLE_NS (FIXTURE_ERROR_NS+RTP_QUANT_NS)
static gboolean truth_ok(guint64 reference,guint64 truth,gboolean qualified){
  return qualified&&GST_CLOCK_TIME_IS_VALID(reference)&&GST_CLOCK_TIME_IS_VALID(truth)&&dist(reference,truth)<=FIXTURE_ORACLE_NS;
}
static gboolean trial(gint direction){
  guint major,minor,micro,nano;gst_version(&major,&minor,&micro,&nano);
  Stream raw={0},base={0},fixed={0};Decoded x={0},y={0};Batch batch={0};
  GstCaps *domain=gst_caps_from_string("timestamp/x-ntp,host=(string)fixture");
  Mapping old={1,7,10,0,10000000000ULL},newer=old;
  newer.version=11;newer.ref=direction>0?old.ref+INJECTED_DELTA_NS:old.ref-INJECTED_DELTA_NS;
  Tail tail={0};guint created=0,freed=0,changed=0,groups=0,group_max=0,old_rejected=0;gboolean ok=FALSE;guint64 max_error=0,max_quant=0;
  CHECK(major==1&&minor==28&&micro==8&&domain);
  CHECK(capture(&raw)&&raw.n>FRAMES&&raw.caps);
  base.caps=gst_caps_ref(raw.caps);fixed.caps=gst_caps_ref(raw.caps);
  Id initial;CHECK(id_read(raw.p[0],&initial));old.tick=initial.tick;newer.tick=initial.tick;
  guint64 origin=GST_BUFFER_PTS(raw.p[0]);CHECK(GST_CLOCK_TIME_IS_VALID(origin));
  CHECK(!truth_ok(old.ref,old.ref,FALSE)&&!truth_ok(old.ref+FIXTURE_ORACLE_NS+1,old.ref,TRUE));
  for(guint pos=0;pos<raw.n;){
    guint start=pos;Id id,first;CHECK(id_read(raw.p[pos],&first));guint64 pts=GST_BUFFER_PTS(raw.p[pos]);
    do{CHECK(id_read(raw.p[pos],&id)&&id.tick==first.tick&&id.ssrc==first.ssrc&&GST_BUFFER_PTS(raw.p[pos])==pts);
       pos++;CHECK(pos-start<=CAP);
    }while(!id.marker&&pos<raw.n);
    CHECK(id.marker&&groups<FRAMES);
    guint count=pos-start;group_max=MAX(group_max,count);
    if(groups==1)CHECK(count>=2);
    CHECK(GST_CLOCK_TIME_IS_VALID(pts)&&pts>=origin&&pts-origin<10*GST_SECOND);
    guint64 truth=old.ref+(pts-origin),unshifted;
    CHECK(project(&old,first.tick,&unshifted));
    guint64 quant=dist(unshifted,truth);max_quant=MAX(max_quant,quant);
    fprintf(stderr,"C545D_AU_LARGE_QUANT,direction=%d,au=%u,pts_delta_ns=%llu,rtp_delta=%u,quant_ns=%llu\n",direction,groups,(unsigned long long)(pts-origin),(guint32)(first.tick-initial.tick),(unsigned long long)quant);
    CHECK(quant<=RTP_QUANT_NS);
    Mapping maps[CAP];guint64 refs[CAP];
    for(guint i=0;i<count;i++){
      maps[i]=(groups>1||(groups==1&&i>=count/2))?newer:old;
      CHECK(project(&maps[i],first.tick,&refs[i]));
      guint64 expected=maps[i].version==old.version?unshifted:(direction>0?unshifted+INJECTED_DELTA_NS:unshifted-INJECTED_DELTA_NS);
      if(!truth_ok(refs[i],truth,TRUE)||refs[i]!=expected){
        fprintf(stderr,"C545D_AU_LARGE_ORACLE_FAIL,direction=%d,au=%u,packet=%u,raw_error_ns=%llu,quant_ns=%llu,projection_exact=%u\n",direction,groups,i,(unsigned long long)dist(refs[i],truth),(unsigned long long)quant,refs[i]==expected?1u:0u);
        goto done;
      }
      GstBuffer *b=gst_buffer_copy(raw.p[start+i]);CHECK(b);
      base.p[base.n++]=b;
      CHECK(!one_ntp(b)&&gst_buffer_add_reference_timestamp_meta(b,domain,refs[i],GST_CLOCK_TIME_NONE));
    }
    if(groups==0){
      for(guint i=0;i<count;i++)fixed.p[fixed.n++]=gst_buffer_ref(base.p[start+i]);
      tail.mapping=old;tail.seq=id.seq;tail.tick=id.tick;tail.pts=pts;tail.ref=refs[0];
    }else{
      if(groups==1||groups==2){
        guint before=created,after=freed;
        CHECK(!transact(&base.p[start],maps,count,&tail,domain,500000,TRUE,TRUE,CAP,&created,&freed,&batch));
        CHECK(!batch.n&&created==before&&freed==after);old_rejected++;
      }
      CHECK(transact(&base.p[start],maps,count,&tail,domain,FIXTURE_ERROR_NS,TRUE,TRUE,CAP,&created,&freed,&batch));
      CHECK(batch.n==count);tail=batch.tail;
      for(guint i=0;i<count;i++){
        GstReferenceTimestampMeta *a=one_ntp(base.p[start+i]),*b=one_ntp(batch.out[i]);
        CHECK(a&&b&&a->timestamp==refs[i]&&b->timestamp==refs[0]);
        CHECK(truth_ok(b->timestamp,truth,TRUE));max_error=MAX(max_error,dist(b->timestamp,truth));
        changed+=a->timestamp!=b->timestamp?1u:0u;
        fixed.p[fixed.n++]=batch.out[i];batch.out[i]=NULL;
      }
      clear(&batch);
    }
    groups++;
  }
  CHECK(groups==FRAMES&&changed>0&&base.n==raw.n&&fixed.n==raw.n);
  CHECK(decode(&base,&x)&&decode(&fixed,&y));
  CHECK(x.n==FRAMES&&y.n==FRAMES&&x.meta_seen==FRAMES&&y.meta_seen==FRAMES&&x.conflicts==1&&y.conflicts==0&&old_rejected==2);
  for(guint i=0;i<FRAMES;i++){
    CHECK(x.pts[i]==y.pts[i]&&!strcmp(x.hash[i],y.hash[i]));
    if(i)CHECK(x.pts[i]>x.pts[i-1]&&dist(x.pts[i]-x.pts[i-1],66666667)<=1000);
  }
  stream_clear(&fixed);CHECK(created==freed);
  printf("C545D_AU_LARGE_SPAN_PASS,direction=%d,span_ns=1389890,old_rejected=%u,frames=%u,packets=%u,changed=%u,base_conflicts=%u,fixed_conflicts=%u,copies=%u,freed=%u,max_truth_error_ns=%llu,max_quant_ns=%llu,pixels_equal=1,pts_equal=1,fixture_only=1\n",direction,old_rejected,x.n,base.n,changed,x.conflicts,y.conflicts,created,freed,(unsigned long long)max_error,(unsigned long long)max_quant);
  ok=TRUE;
done:
  clear(&batch);stream_clear(&fixed);stream_clear(&base);stream_clear(&raw);
  if(domain)gst_caps_unref(domain);return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);gboolean ok=trial(1)&&trial(-1);gst_deinit();return ok?0:3;
}
