/* CI-only RTP FU-A metadata census, synthetic NAL, not a decoder test. */
#include <gst/gst.h>
#include <gst/check/gstharness.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <stdio.h>
#include <string.h>
#define REF0 G_GUINT64_CONSTANT(4000000000000000000)
#define DELTA G_GUINT64_CONSTANT(1055334)
#define NPKT 3
static const guint8 bytes[]={0x65,0x88,0x84,0x21,0x11,0x22,0x33,0x44,0x55,0x66};
static void gone(gpointer data,GstMiniObject *obj){
  (void)obj;g_atomic_int_inc((gint*)data);
}
static GstBuffer *packet(guint i,guint16 seq,guint32 tick,GstClockTime pts,
                         GstClockTime ref,GstCaps *caps,gint *released){
  GstBuffer *b=gst_rtp_buffer_new_allocate(5,0,0);
  if(!b)return NULL;
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!gst_rtp_buffer_map(b,GST_MAP_WRITE,&r)){gst_buffer_unref(b);return NULL;}
  gst_rtp_buffer_set_payload_type(&r,96);gst_rtp_buffer_set_ssrc(&r,42);
  gst_rtp_buffer_set_seq(&r,seq);gst_rtp_buffer_set_timestamp(&r,tick);
  gst_rtp_buffer_set_marker(&r,i==2);
  guint8 *v=gst_rtp_buffer_get_payload(&r);
  v[0]=0x7c;v[1]=(guint8)(5|(i==0?0x80:0)|(i==2?0x40:0));
  memcpy(v+2,bytes+1+i*3,3);gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=pts;GST_BUFFER_DTS(b)=pts;GST_BUFFER_DURATION(b)=GST_CLOCK_TIME_NONE;
  if(GST_CLOCK_TIME_IS_VALID(ref)&&!gst_buffer_add_reference_timestamp_meta(b,caps,ref,GST_CLOCK_TIME_NONE)){
    gst_buffer_unref(b);return NULL;
  }
  gst_mini_object_weak_ref(GST_MINI_OBJECT(b),gone,released);return b;
}
static gboolean run(guint mode,const gchar *path){
  GstHarness *h=gst_harness_new("rtph264depay");if(!h)return FALSE;
  /* Static lifetime even if a broken plugin releases a packet after teardown. */
  static gint released_by_mode[4];gint *released=&released_by_mode[mode];guint created=0;gboolean ok=FALSE;guint count=0,mask=0,unexpected=0;
  GstCaps *caps=gst_caps_from_string("timestamp/x-ntp");
  GstBuffer *out=NULL;
  GstElementFactory *factory=gst_element_get_factory(h->element);
  GstPlugin *plugin=factory?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory)):NULL;
  const gchar *actual=plugin?gst_plugin_get_filename(plugin):NULL;
  gchar *a=actual?g_canonicalize_filename(actual,NULL):NULL,*b=g_canonicalize_filename(path,NULL);
  gboolean identity=plugin&&gst_plugin_is_loaded(plugin)&&a&&!g_ascii_strcasecmp(a,b);
  if(plugin)gst_object_unref(plugin);g_free(a);g_free(b);
  if(!identity||!caps)goto done;
  gst_harness_set_caps_str(h,"application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96",
      "video/x-h264,alignment=au,stream-format=byte-stream");
  for(guint i=0;i<NPKT;i++){
    GstClockTime ref=GST_CLOCK_TIME_NONE;
    if(mode==1)ref=REF0;
    if(mode==2)ref=i==0?REF0:REF0+DELTA;
    if(mode==3&&i==0)ref=REF0;
    GstBuffer *in=packet(i,(guint16)(100+i),90000,GST_SECOND,ref,caps,released);
    if(!in)goto done;created++;
    if(gst_harness_push(h,in)!=GST_FLOW_OK)goto done;
    if(gst_harness_buffers_in_queue(h)!=(i==2?1u:0u))goto done;
  }
  out=gst_harness_pull(h);
  if(!out||GST_BUFFER_PTS(out)!=GST_SECOND||!GST_BUFFER_FLAG_IS_SET(out,GST_BUFFER_FLAG_MARKER)||
     gst_buffer_get_size(out)!=sizeof(bytes)+4)goto done;
  {guint8 v[sizeof(bytes)+4];const guint8 prefix[]={0,0,0,1};
   if(gst_buffer_extract(out,0,v,sizeof(v))!=sizeof(v)||memcmp(v,prefix,4)||memcmp(v+4,bytes,sizeof(bytes)))goto done;}
  {gpointer it=NULL;GstMeta *m;
   while((m=gst_buffer_iterate_meta_filtered(out,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
     GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;count++;
     if(!gst_caps_is_equal(r->reference,caps)||r->duration!=GST_CLOCK_TIME_NONE)unexpected++;
     else if(r->timestamp==REF0)mask|=1;
     else if(r->timestamp==REF0+DELTA)mask|=2;
     else unexpected++;
   }}
  /* Observational: missing, repeated or conflicting refs are distinct outcomes.
   * Never silently select one. Only unexpected metadata or payload fails here. */
  ok=!unexpected&&(mode!=0||count==0)&&
      (mode==2||!(mask&2))&&gst_harness_push_event(h,gst_event_new_eos())&&gst_harness_buffers_in_queue(h)==0;
done:
  if(out)gst_buffer_unref(out);
  gst_harness_teardown(h);if(caps)gst_caps_unref(caps);
  gint n=g_atomic_int_get(released);
  ok=ok&&created==NPKT&&n==(gint)created;
  fprintf(stderr,"C545D_RTP_META_FU,mode=%u,identity=%u,refs=%u,mask=%u,unexpected=%u,created=%u,released=%d,pass=%u,publication=0\n",mode,identity?1:0,count,mask,unexpected,created,n,ok?1:0);
  return ok;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
      g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
      g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);guint major,minor,micro,nano;gst_version(&major,&minor,&micro,&nano);
  gboolean ok=major==1&&minor==28&&micro==9;
  for(guint mode=0;mode<4;mode++)if(!run(mode,argv[1]))ok=FALSE;
  gst_deinit();return ok?0:3;
}
