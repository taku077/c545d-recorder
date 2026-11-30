/* Disposable Windows CI: observe actual RTP audio decoding and resampling.
 * Reference metadata is injected at the RTP input, not derived from RTCP.
 * Missing/shifted metadata is evidence, not a successful sync qualification. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
#include <string.h>
#define PACKETS 20u
#define STEP (20*GST_MSECOND)
#define REF0 (100*GST_SECOND)
#define PTS0 (2*GST_SECOND)
typedef struct {
  guint count,missing,duplicate,conflict,invalid,pts_bad,caps_bad,layout_bad;
  guint64 samples,first,last,end,max_gap,max_ref_error;
  guint stage,rate;
} Audit;
static guint64 distance(guint64 a,guint64 b){return a>=b?a-b:b-a;}
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Audit *a=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  if(!b){a->pts_bad++;return GST_PAD_PROBE_OK;}
  guint64 pts=GST_BUFFER_PTS(b),dur=GST_BUFFER_DURATION(b);
  if(!GST_CLOCK_TIME_IS_VALID(pts)||!GST_CLOCK_TIME_IS_VALID(dur)||!dur||
     dur>=GST_CLOCK_TIME_NONE-pts||pts<PTS0||(a->count&&pts<=a->last))a->pts_bad++;
  else{
    if(!a->count)a->first=pts;else a->max_gap=MAX(a->max_gap,distance(pts,a->end));
    a->last=pts;a->end=pts+dur;
  }
  a->count++;
  if(a->stage){
    GstCaps *caps=gst_pad_get_current_caps(pad);
    gint rate=0,channels=0;const gchar *fmt=NULL,*layout=NULL;
    if(caps&&gst_caps_get_size(caps)==1){
      const GstStructure *s=gst_caps_get_structure(caps,0);
      gst_structure_get_int(s,"rate",&rate);gst_structure_get_int(s,"channels",&channels);
      fmt=gst_structure_get_string(s,"format");layout=gst_structure_get_string(s,"layout");
      if(!gst_structure_has_name(s,"audio/x-raw"))a->caps_bad++;
    }
    if(rate!=(gint)a->rate||channels!=1||g_strcmp0(fmt,"S16LE")||g_strcmp0(layout,"interleaved"))a->caps_bad++;
    if(caps)gst_caps_unref(caps);
    gsize size=gst_buffer_get_size(b);if(!size||size%2)a->layout_bad++;
    a->samples+=size/2;
    if(GST_CLOCK_TIME_IS_VALID(dur)&&distance(dur,gst_util_uint64_scale(size/2,GST_SECOND,a->rate))>1)a->layout_bad++;
  }
  gpointer iter=NULL;GstMeta *m;GstReferenceTimestampMeta *first=NULL;guint n=0;
  while((m=gst_buffer_iterate_meta_filtered(b,&iter,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)m;
    if(!r->reference||gst_caps_get_size(r->reference)!=1||
       !gst_structure_has_name(gst_caps_get_structure(r->reference,0),"timestamp/x-ntp"))continue;
    n++;
    if(!GST_CLOCK_TIME_IS_VALID(r->timestamp))a->invalid++;
    else if(GST_CLOCK_TIME_IS_VALID(pts)&&pts>=PTS0&&pts-PTS0<GST_CLOCK_TIME_NONE-REF0)
      a->max_ref_error=MAX(a->max_ref_error,distance(r->timestamp,REF0+pts-PTS0));
    if(first&&(r->timestamp!=first->timestamp||r->duration!=first->duration||!gst_caps_is_equal(r->reference,first->reference)))a->conflict++;
    if(!first)first=r;
  }
  if(!n)a->missing++;if(n>1)a->duplicate++;
  return GST_PAD_PROBE_OK;
}
static GstBuffer *packet(guint i,gboolean mulaw,GstCaps *ref){
  guint8 raw[172]={0};guint32 stamp=160*i;
  raw[0]=0x80;raw[1]=(guint8)(mulaw?0:8);raw[2]=(guint8)(i>>8);raw[3]=(guint8)i;
  raw[4]=(guint8)(stamp>>24);raw[5]=(guint8)(stamp>>16);raw[6]=(guint8)(stamp>>8);raw[7]=(guint8)stamp;
  raw[11]=1;memset(raw+12,mulaw?0xff:0xd5,160);
  GstBuffer *b=gst_buffer_new_allocate(NULL,sizeof raw,NULL);if(!b)return NULL;
  if(gst_buffer_fill(b,0,raw,sizeof raw)!=sizeof raw){gst_buffer_unref(b);return NULL;}
  GST_BUFFER_PTS(b)=PTS0+i*STEP;GST_BUFFER_DURATION(b)=STEP;
  if(!gst_buffer_add_reference_timestamp_meta(b,ref,REF0+i*STEP,STEP)){gst_buffer_unref(b);return NULL;}
  return b;
}
static gboolean run(guint arm){
  gboolean mulaw=arm==2,ok=FALSE;GError *err=NULL;
  GstElement *p=NULL,*src=NULL,*pre=NULL,*sink=NULL;GstPad *pads[3]={0};GstBus *bus=NULL;GstMessage *msg=NULL;
  GstCaps *caps=NULL,*ref=NULL;
  Audit a[3]={{0}};a[1].stage=1;a[1].rate=8000;a[2].stage=2;a[2].rate=48000;
  gchar *desc=g_strdup_printf("appsrc name=src is-live=true format=time block=false max-buffers=32 max-bytes=0 max-time=0 ! %s ! "
    "audioconvert ! audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! identity name=pre ! "
    "audioresample ! audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1 ! fakesink name=sink sync=false async=false",
    arm==0?"rtppcmadepay2 ! alawdec":"decodebin");
  p=gst_parse_launch(desc,&err);g_free(desc);if(!p||err)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"src");pre=gst_bin_get_by_name(GST_BIN(p),"pre");sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  if(!src||!pre||!sink)goto done;
  caps=gst_caps_new_simple("application/x-rtp","media",G_TYPE_STRING,"audio","encoding-name",G_TYPE_STRING,mulaw?"PCMU":"PCMA",
    "clock-rate",G_TYPE_INT,8000,"payload",G_TYPE_INT,mulaw?0:8,NULL);
  ref=gst_caps_new_empty_simple("timestamp/x-ntp");if(!caps||!ref)goto done;
  gst_app_src_set_caps(GST_APP_SRC(src),caps);
  pads[0]=gst_element_get_static_pad(src,"src");pads[1]=gst_element_get_static_pad(pre,"src");pads[2]=gst_element_get_static_pad(sink,"sink");
  for(guint i=0;i<3;i++){if(!pads[i])goto done;gst_pad_add_probe(pads[i],GST_PAD_PROBE_TYPE_BUFFER,observe,&a[i],NULL);}
  bus=gst_element_get_bus(p);
  if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=0;i<PACKETS;i++){
    GstBuffer *b=packet(i,mulaw,ref);
    if(!b||gst_app_src_push_buffer(GST_APP_SRC(src),b)!=GST_FLOW_OK)goto done;
  }
  if(gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  msg=gst_bus_timed_pop_filtered(bus,10*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  if(!msg||GST_MESSAGE_TYPE(msg)!=GST_MESSAGE_EOS)goto done;
  ok=a[0].count==PACKETS&&!a[0].missing&&!a[0].duplicate&&!a[0].invalid&&!a[0].conflict&&!a[0].max_ref_error&&
    a[1].samples==3200&&distance(a[2].samples,19200)<=8&&a[1].count&&a[2].count;
  for(guint i=0;i<3;i++)if(a[i].pts_bad||a[i].caps_bad||a[i].layout_bad||a[i].max_gap>GST_MSECOND)ok=FALSE;
done:
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  for(guint i=0;i<3;i++)printf("C545D_AUDIO_REF_STAGE,arm=%u,stage=%u,buffers=%u,missing=%u,duplicate=%u,conflict=%u,invalid=%u,pts_bad=%u,caps_bad=%u,layout_bad=%u,samples=%llu,first=%llu,end=%llu,max_gap=%llu,max_ref_error=%llu\n",
    arm,i,a[i].count,a[i].missing,a[i].duplicate,a[i].conflict,a[i].invalid,a[i].pts_bad,a[i].caps_bad,a[i].layout_bad,
    (unsigned long long)a[i].samples,(unsigned long long)a[i].first,(unsigned long long)a[i].end,
    (unsigned long long)a[i].max_gap,(unsigned long long)a[i].max_ref_error);
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);if(caps)gst_caps_unref(caps);if(ref)gst_caps_unref(ref);
  for(guint i=0;i<3;i++)if(pads[i])gst_object_unref(pads[i]);
  if(src)gst_object_unref(src);if(pre)gst_object_unref(pre);if(sink)gst_object_unref(sink);if(p)gst_object_unref(p);if(err)g_error_free(err);
  printf("C545D_AUDIO_REF_ARM,arm=%u,media_gate=%u\n",arm,ok?1:0);return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=TRUE;for(guint i=0;i<3;i++)if(!run(i))ok=FALSE;gst_deinit();
  if(!ok)return 3;
  puts("C545D_AUDIO_REF_OBSERVATION_PASS,arms=3,stages=9,media_gate=3,rtcp=0,real_camera=0,sync_qualified=0");
  return 0;
}
