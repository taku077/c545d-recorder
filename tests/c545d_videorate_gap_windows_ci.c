/* Hosted-only actual GStreamer 1.28.8 gap replay. No camera, mux or recorder.
 * Compare the exact historical admission PTS against four bounded strategies.
 * Separate graph EOS is an experiment, not authorization to restart a camera. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>
#include <string.h>

#define IDS 106
#define MAX_OUT 330
typedef struct {
  guint count[IDS], total;
  guint64 first,last,max_gap;
  guint order_error;
  gint last_id;
} Result;

static guint64 pts(guint side,guint id){
  guint pivot=side?42:38;
  guint64 base=side?28890028:9768580;
  return base+(guint64)MIN(id,pivot)*66666666+
    ((guint64)(id>pivot?id-pivot:0)*1000000000+(side?(id==43?15:0):14))/15;
}
static gboolean selected(guint side,guint id,gboolean gap){
  return !gap||id<=(side?68:69)||id>=90;
}
static gboolean collect(guint side,gboolean gap,guint64 cap,gboolean drop_only,
    guint lo,guint hi,Result *r){
  GError *error=NULL;
  gchar *description=g_strdup_printf(
    "appsrc name=s format=time block=false caps=\"video/x-raw,format=GRAY8,width=16,height=16,framerate=15/1\" ! "
    "videorate name=vr skip-to-first=true max-duplication-time=%" G_GUINT64_FORMAT " drop-only=%s ! "
    "appsink name=k sync=false async=false",cap,drop_only?"true":"false");
  GstElement *p=gst_parse_launch(description,&error);
  g_free(description);
  GstElement *s=NULL,*k=NULL;
  gboolean ok=FALSE;
  if(!p||error)goto done;
  s=gst_bin_get_by_name(GST_BIN(p),"s");
  k=gst_bin_get_by_name(GST_BIN(p),"k");
  if(!s||!k||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=lo;i<hi;i++)if(selected(side,i,gap)){
    guint8 bytes[256];
    memset(bytes,(int)i,sizeof bytes);
    GstBuffer *b=gst_buffer_new_allocate(NULL,sizeof bytes,NULL);
    if(!b)goto done;
    if(gst_buffer_fill(b,0,bytes,sizeof bytes)!=sizeof bytes){gst_buffer_unref(b);goto done;}
    GST_BUFFER_PTS(b)=pts(side,i);
    GST_BUFFER_DURATION(b)=66666666;
    if(gst_app_src_push_buffer(GST_APP_SRC(s),b)!=GST_FLOW_OK)goto done;
  }
  if(gst_app_src_end_of_stream(GST_APP_SRC(s))!=GST_FLOW_OK)goto done;
  for(;;){
    GstSample *sample=gst_app_sink_try_pull_sample(GST_APP_SINK(k),2*GST_SECOND);
    if(!sample){
      if(!gst_app_sink_is_eos(GST_APP_SINK(k)))goto done;
      break;
    }
    GstBuffer *b=gst_sample_get_buffer(sample);
    guint8 bytes[256];
    guint64 ts=b?GST_BUFFER_PTS(b):GST_CLOCK_TIME_NONE;
    gboolean valid=b&&gst_buffer_get_size(b)==sizeof bytes&&
      gst_buffer_extract(b,0,bytes,sizeof bytes)==sizeof bytes&&
      GST_CLOCK_TIME_IS_VALID(ts)&&r->total<MAX_OUT;
    if(valid){
      guint id=bytes[0];
      valid=id<IDS&&id>=lo&&id<hi&&selected(side,id,gap);
      for(guint j=1;j<sizeof bytes&&valid;j++)valid=bytes[j]==id;
      if(valid){
        if(r->total){
          if(ts<=r->last||r->last_id>(gint)id)r->order_error++;
          else if(ts-r->last>r->max_gap)r->max_gap=ts-r->last;
        }else r->first=ts;
        r->last=ts;r->last_id=(gint)id;r->count[id]++;r->total++;
      }
    }
    gst_sample_unref(sample);
    if(!valid)goto done;
  }
  ok=TRUE;
done:
  if(p){
    if(gst_element_set_state(p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE||
       gst_element_get_state(p,NULL,NULL,2*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)ok=FALSE;
  }
  if(s)gst_object_unref(s);
  if(k)gst_object_unref(k);
  if(p)gst_object_unref(p);
  if(error)g_error_free(error);
  return ok;
}
static gboolean trial(guint side,guint mode,Result *r){
  gboolean gap=mode!=0;
  guint64 cap=mode==2?0:300*GST_MSECOND;
  if(mode==4){
    /* Simulate withholding a not-yet-admitted resumed sample; drain the
     * old epoch before creating another. No timestamp rewrite or gap fill. */
    return collect(side,TRUE,cap,FALSE,0,90,r)&&
           collect(side,TRUE,cap,FALSE,90,IDS,r);
  }
  return collect(side,gap,cap,mode==3,0,IDS,r);
}
int main(int argc,char **argv){
  guint major,minor,micro,nano;
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);
  gst_version(&major,&minor,&micro,&nano);
  GstElementFactory *factory=gst_element_factory_find("videorate");
  GstPlugin *plugin=factory?gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory)):NULL;
  gchar *path=plugin?g_canonicalize_filename(gst_plugin_get_filename(plugin),NULL):NULL;
  gchar *expected=g_canonicalize_filename(argv[1],NULL);
  gboolean core_ok=major==1&&minor==28&&micro==8;
  gboolean version_ok=plugin&&!g_strcmp0(gst_plugin_get_version(plugin),"1.28.8.1");
  gboolean path_ok=path&&!g_ascii_strcasecmp(path,expected);
  gboolean ok=core_ok&&version_ok&&path_ok;
  fprintf(stderr,"C545D_GAP_PLUGIN,core=%u.%u.%u,plugin=%s,core_ok=%u,version_ok=%u,path_match=%u\n",
    major,minor,micro,plugin?gst_plugin_get_version(plugin):"none",
    core_ok?1u:0u,version_ok?1u:0u,path_ok?1u:0u);
  fprintf(stderr,"C545D_GAP_PLUGIN_PATH,actual=%s,expected=%s\n",path?path:"none",expected);
  g_free(path);g_free(expected);
  if(plugin)gst_object_unref(plugin);
  if(factory)gst_object_unref(factory);
  if(!ok){gst_deinit();return 3;}
  for(guint side=0;side<2;side++)for(guint mode=0;mode<5;mode++){
    Result first={0};
    for(guint repeat=0;repeat<10;repeat++){
      Result r={0};
      if(!trial(side,mode,&r)||!r.total||r.order_error){gst_deinit();return 4;}
      if(repeat==0)first=r;
      else if(memcmp(first.count,r.count,sizeof r.count)||first.total!=r.total||
              first.first!=r.first||first.last!=r.last||first.max_gap!=r.max_gap){gst_deinit();return 5;}
    }
    guint missing=0,duplicates=0,missing_id=IDS;
    for(guint i=0;i<IDS;i++)if(selected(side,i,mode!=0)){
      if(!first.count[i]){missing++;missing_id=i;}
      else duplicates+=first.count[i]-1;
    }
    fprintf(stderr,"C545D_GAP_REPLAY,side=%u,mode=%u,repeat=10,output=%u,missing=%u,last_missing_id=%u,duplicates=%u,max_gap_ns=%" G_GUINT64_FORMAT ",publication=0\n",
      side,mode,first.total,missing,missing_id,duplicates,first.max_gap);
    /* Mode 3 is an observed comparison: not a prescribed passing policy.
     * Other controls must reproduce baseline or candidate preservation. */
    if((mode==0&&(missing||duplicates))||
       (mode==1&&(missing!=1||missing_id!=(side?68u:69u)||duplicates))||
       (mode==2&&(missing||duplicates!=(side?21u:20u)))||
       (mode==4&&(missing||duplicates||first.max_gap<=300*GST_MSECOND))){
      gst_deinit();return 6;
    }
  }
  gst_deinit();
  puts("C545D_GAP_WINDOWS_REPLAY_PASS,trials=100,publication=0");
  return 0;
}
