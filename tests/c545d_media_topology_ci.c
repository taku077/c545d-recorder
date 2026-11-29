/* Hosted CI only: structural media validation independent of CLI text.
 * Does not replace full decode, A/V sync or visual source-placement tests.
 * Local runner-owned synthetic MP4 only; no URI, metadata or payload printed. */
#include <gst/gst.h>
#include <gst/pbutils/pbutils.h>
#include <stdio.h>
static gboolean caps_name(GstDiscovererStreamInfo *info,const gchar *name,gboolean aac){
  GstCaps *caps=gst_discoverer_stream_info_get_caps(info);
  gboolean ok=FALSE;
  if(caps&&gst_caps_is_fixed(caps)&&gst_caps_get_size(caps)==1){
    const GstStructure *s=gst_caps_get_structure(caps,0);
    gint version=0;
    ok=gst_structure_has_name(s,name)&&(!aac||
       (gst_structure_get_int(s,"mpegversion",&version)&&version==4));
  }
  if(caps)gst_caps_unref(caps);
  return ok;
}
int main(int argc,char **argv){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
     argc!=2||!g_str_has_prefix(argv[1],"file:///"))return 2;
  gst_init(NULL,NULL);
  GError *error=NULL;
  GstDiscoverer *d=gst_discoverer_new(30*GST_SECOND,&error);
  if(!d){g_clear_error(&error);return 3;}
  GstDiscovererInfo *info=gst_discoverer_discover_uri(d,argv[1],&error);
  if(!info||error||gst_discoverer_info_get_result(info)!=GST_DISCOVERER_OK){
    if(info)gst_discoverer_info_unref(info);
    g_clear_error(&error);g_object_unref(d);return 3;
  }
  GList *videos=gst_discoverer_info_get_video_streams(info);
  GList *audios=gst_discoverer_info_get_audio_streams(info);
  GList *all=gst_discoverer_info_get_stream_list(info);
  guint nv=g_list_length(videos),na=g_list_length(audios),other=0;
  for(GList *p=all;p;p=p->next)
    if(!GST_IS_DISCOVERER_VIDEO_INFO(p->data)&&!GST_IS_DISCOVERER_AUDIO_INFO(p->data)&&
       !GST_IS_DISCOVERER_CONTAINER_INFO(p->data))other++;
  gboolean ok=nv==1&&na==1&&other==0;
  if(ok){
    GstDiscovererVideoInfo *v=videos->data;
    GstDiscovererAudioInfo *a=audios->data;
    guint n=gst_discoverer_video_info_get_framerate_num(v);
    guint den=gst_discoverer_video_info_get_framerate_denom(v);
    ok=!gst_discoverer_video_info_is_image(v)&&
       caps_name(GST_DISCOVERER_STREAM_INFO(v),"video/x-h264",FALSE)&&
       gst_discoverer_video_info_get_width(v)==2560&&
       gst_discoverer_video_info_get_height(v)==720&&den>0&&
       (guint64)n==15*(guint64)den&&
       caps_name(GST_DISCOVERER_STREAM_INFO(a),"audio/mpeg",TRUE)&&
       gst_discoverer_audio_info_get_sample_rate(a)==48000&&
       gst_discoverer_audio_info_get_channels(a)==1;
  }
  GstClockTime duration=gst_discoverer_info_get_duration(info);
  ok=ok&&GST_CLOCK_TIME_IS_VALID(duration)&&duration>0&&gst_discoverer_info_get_seekable(info);
  printf("C545D_MEDIA_TOPOLOGY,video=%u,audio=%u,other=%u,qualified=%u\n",nv,na,other,(unsigned)ok);
  if(ok)printf("C545D_MEDIA_TOPOLOGY_PASS,width=2560,height=720,fps=15,aac_mono=1,rate=48000,duration_ns=%llu,seekable=1\n",(unsigned long long)duration);
  gst_discoverer_stream_info_list_free(videos);
  gst_discoverer_stream_info_list_free(audios);
  gst_discoverer_stream_info_list_free(all);
  gst_discoverer_info_unref(info);g_object_unref(d);
  fflush(stdout);return ok?0:4;
}
