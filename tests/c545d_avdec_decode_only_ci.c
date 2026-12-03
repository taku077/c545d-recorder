/* CI-only finite H264 DECODE_ONLY regression; no camera or recorder change. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>
#include <stdio.h>
#include <string.h>

#define N 12
#define HIDDEN 4
#define STEP (GST_SECOND/15)
typedef struct { GstBuffer *buf[N]; GstCaps *caps; } Fixture;
typedef struct { guint seen, mask, flags, invalid; } Input;
typedef struct { guint mask, count; gchar *sha[N]; } Output;

static gboolean clean_eos(GstElement *p){
  GstBus *bus=gst_element_get_bus(p);
  GstMessage *m=gst_bus_timed_pop_filtered(bus,5*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  gboolean ok=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
  if(m){if(!ok){GError *e=NULL;gchar *d=NULL;gst_message_parse_error(m,&e,&d);
      fprintf(stderr,"DECODE_ONLY_BUS_ERROR,%s\n",e?e->message:"unknown");g_clear_error(&e);g_free(d);}
    gst_message_unref(m);}
  gst_object_unref(bus);return ok;
}
static gboolean encode(Fixture *f){
  GError *e=NULL;
  GstElement *p=gst_parse_launch("videotestsrc num-buffers=12 pattern=ball ! video/x-raw,format=I420,width=96,height=64,framerate=15/1 ! x264enc tune=zerolatency bframes=0 key-int-max=30 ! h264parse ! video/x-h264,stream-format=byte-stream,alignment=au ! appsink name=out sync=false wait-on-eos=false",&e);
  gboolean ok=FALSE;GstElement *sink=NULL;
  if(e||!p)goto done;
  sink=gst_bin_get_by_name(GST_BIN(p),"out");if(!sink)goto done;
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  GstClockTime start=GST_CLOCK_TIME_NONE;
  for(guint i=0;i<N;i++){
    GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),5*GST_SECOND);
    if(!s)goto done;
    GstBuffer *b=gst_sample_get_buffer(s);GstCaps *c=gst_sample_get_caps(s);
    if(!b||!c||!GST_BUFFER_PTS_IS_VALID(b)||!GST_BUFFER_DTS_IS_VALID(b)||
       GST_BUFFER_PTS(b)!=GST_BUFFER_DTS(b)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DECODE_ONLY)){
      gst_sample_unref(s);goto done;
    }
    if(i==0){start=GST_BUFFER_PTS(b);f->caps=gst_caps_copy(c);}
    GstClockTime target=gst_util_uint64_scale(i,GST_SECOND,15),delta=GST_BUFFER_PTS(b)-start;
    if(GST_BUFFER_PTS(b)<start||(delta>target?delta-target:target-delta)>1||
       !gst_caps_is_equal(c,f->caps)||(i==HIDDEN&&!GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DELTA_UNIT))){
      gst_sample_unref(s);goto done;
    }
    f->buf[i]=gst_buffer_copy(b);gst_sample_unref(s);
    if(!f->buf[i])goto done;
    GST_BUFFER_PTS(f->buf[i])=target;GST_BUFFER_DTS(f->buf[i])=target;
    GST_BUFFER_DURATION(f->buf[i])=gst_util_uint64_scale(i+1,GST_SECOND,15)-target;
  }
  {GstSample *extra=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),5*GST_SECOND);
   if(extra){gst_sample_unref(extra);goto done;}}
  ok=gst_app_sink_is_eos(GST_APP_SINK(sink))&&clean_eos(p);
done:
  if(e){fprintf(stderr,"DECODE_ONLY_PARSE,%s\n",e->message);g_error_free(e);}
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(sink)gst_object_unref(sink);if(p)gst_object_unref(p);
  return ok;
}
static gint index_of(GstClockTime pts){
  for(guint i=0;i<N;i++)if(pts==gst_util_uint64_scale(i,GST_SECOND,15))return (gint)i;
  return -1;
}
static GstPadProbeReturn observe(GstPad *pad,GstPadProbeInfo *info,gpointer user){
  Input *in=user;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);(void)pad;
  if(!b){in->invalid++;return GST_PAD_PROBE_OK;}
  gint id=index_of(GST_BUFFER_PTS(b));
  if(id<0||(guint)id!=in->seen)in->invalid++;
  else{in->mask|=1u<<id;if(GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DECODE_ONLY))in->flags|=1u<<id;}
  in->seen++;return GST_PAD_PROBE_OK;
}
static gchar *luma_hash(GstSample *s){
  GstVideoInfo vi;GstVideoFrame vf;
  if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))||
     GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||
     GST_VIDEO_INFO_WIDTH(&vi)!=96||GST_VIDEO_INFO_HEIGHT(&vi)!=64||
     !gst_video_frame_map(&vf,&vi,gst_sample_get_buffer(s),GST_MAP_READ))return NULL;
  GChecksum *sum=g_checksum_new(G_CHECKSUM_SHA256);
  const guint8 *base=GST_VIDEO_FRAME_PLANE_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_PLANE_STRIDE(&vf,0);
  if(stride<96){gst_video_frame_unmap(&vf);g_checksum_free(sum);return NULL;}
  for(guint y=0;y<64;y++)g_checksum_update(sum,base+y*stride,96);
  gchar *h=g_strdup(g_checksum_get_string(sum));g_checksum_free(sum);gst_video_frame_unmap(&vf);return h;
}
static gboolean decode(const Fixture *f,gboolean hidden,Output *out){
  GError *e=NULL;GstElement *p=gst_parse_launch("appsrc name=in format=time is-live=false block=false ! avdec_h264 name=dec ! video/x-raw,format=I420 ! appsink name=out sync=false wait-on-eos=false",&e);
  GstElement *src=NULL,*sink=NULL,*dec=NULL;GstPad *pad=NULL;gulong probe=0;Input in={0};gboolean ok=FALSE;
  if(e||!p)goto done;
  src=gst_bin_get_by_name(GST_BIN(p),"in");sink=gst_bin_get_by_name(GST_BIN(p),"out");dec=gst_bin_get_by_name(GST_BIN(p),"dec");
  if(!src||!sink||!dec)goto done;
  pad=gst_element_get_static_pad(dec,"sink");if(!pad)goto done;
  probe=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,observe,&in,NULL);if(!probe)goto done;
  gst_app_src_set_caps(GST_APP_SRC(src),f->caps);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=0;i<N;i++){
    GstBuffer *b=gst_buffer_copy(f->buf[i]);if(!b)goto done;
    if(hidden&&i==HIDDEN)GST_BUFFER_FLAG_SET(b,GST_BUFFER_FLAG_DECODE_ONLY);
    if(gst_app_src_push_buffer(GST_APP_SRC(src),b)!=GST_FLOW_OK)goto done;
  }
  if(gst_app_src_end_of_stream(GST_APP_SRC(src))!=GST_FLOW_OK)goto done;
  for(guint i=0;i<=N;i++){
    GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),5*GST_SECOND);
    if(!s)break;
    GstBuffer *b=gst_sample_get_buffer(s);gint id=b?index_of(GST_BUFFER_PTS(b)):-1;
    if(id<0||out->sha[id]){gst_sample_unref(s);goto done;}
    out->sha[id]=luma_hash(s);gst_sample_unref(s);if(!out->sha[id])goto done;
    out->mask|=1u<<id;out->count++;
  }
  ok=gst_app_sink_is_eos(GST_APP_SINK(sink))&&clean_eos(p);
done:
  if(e){fprintf(stderr,"DECODE_ONLY_PARSE,%s\n",e->message);g_error_free(e);}
  if(p)gst_element_set_state(p,GST_STATE_NULL);
  if(pad&&probe)gst_pad_remove_probe(pad,probe);
  if(pad)gst_object_unref(pad);
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);if(dec)gst_object_unref(dec);if(p)gst_object_unref(p);
  fprintf(stderr,"C545D_DECODE_ONLY_CENSUS,hidden=%u,input=%u,input_mask=%u,flags=%u,invalid=%u,output=%u,output_mask=%u,publication=0\n",
      hidden?1:0,in.seen,in.mask,in.flags,in.invalid,out->count,out->mask);
  return ok&&in.seen==N&&in.mask==(1u<<N)-1&&!in.invalid&&in.flags==(hidden?(1u<<HIDDEN):0u);
}
static gboolean plugin_path(const gchar *factory_name,const gchar *wanted){
  GstElementFactory *f=gst_element_factory_find(factory_name);
  GstPlugin *p=f?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(f)):NULL;
  const gchar *path=p?gst_plugin_get_filename(p):NULL;
  gchar *a=path?g_canonicalize_filename(path,NULL):NULL,*b=g_canonicalize_filename(wanted,NULL);
  gboolean ok=a&&!g_ascii_strcasecmp(a,b);
  fprintf(stderr,"C545D_DECODE_ONLY_PLUGIN,factory=%s,path_match=%u\n",factory_name,ok?1:0);
  g_free(a);g_free(b);if(p)gst_object_unref(p);if(f)gst_object_unref(f);return ok;
}
int main(int argc,char **argv){
  if(argc!=4||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||(strcmp(argv[1],"8")&&strcmp(argv[1],"9")))return 2;
  gst_init(NULL,NULL);guint major,minor,micro,nano;gst_version(&major,&minor,&micro,&nano);
  Fixture f={0};Output a={0},b={0};gboolean same=FALSE;
  gboolean ok=major==1&&minor==28&&micro==(guint)(argv[1][0]-'0')&&
    plugin_path("avdec_h264",argv[2])&&plugin_path("x264enc",argv[3])&&encode(&f)&&decode(&f,FALSE,&a)&&decode(&f,TRUE,&b);
  const guint full=(1u<<N)-1,expected=full&~(1u<<HIDDEN);
  if(ok){same=TRUE;for(guint i=0;i<N;i++)if(i!=HIDDEN&&(!a.sha[i]||!b.sha[i]||strcmp(a.sha[i],b.sha[i])))same=FALSE;}
  gboolean clean=b.mask==expected&&b.count==N-1,old=b.mask==full&&b.count==N;
  ok=ok&&same&&a.mask==full&&a.count==N&&(clean||(micro==8&&old));
  fprintf(stderr,"C545D_DECODE_ONLY_RESULT,version=1.28.%u,baseline=%u,flagged=%u,hidden_suppressed=%u,peer_luma_match=%u,pass=%u,publication=0\n",
    micro,a.count,b.count,clean?1:0,same?1:0,ok?1:0);
  for(guint i=0;i<N;i++){if(f.buf[i])gst_buffer_unref(f.buf[i]);g_free(a.sha[i]);g_free(b.sha[i]);}
  if(f.caps)gst_caps_unref(f.caps);gst_deinit();return ok?0:3;
}
