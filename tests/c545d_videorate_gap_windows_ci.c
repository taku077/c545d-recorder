/* Hosted-only actual GStreamer 1.28.8 gap replay. No camera, mux or recorder.
 * Compare the exact historical admission PTS against eight finite modes.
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
  guint out_id[MAX_OUT], out_epoch[MAX_OUT];
  guint64 out_pts[MAX_OUT];
  guint out_eos[MAX_OUT], probe_id[MAX_OUT], probe_epoch[MAX_OUT];
  guint64 probe_pts[MAX_OUT];
  guint probe_total, eos_events, probe_invalid;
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
/* Observe the serialized downstream EOS at videorate's sink, before it
 * processes the event. Its src buffer probe records whether that event has
 * arrived. No buffer modification, retained reference or EOS injection. */
typedef struct { Result *r; guint epoch; gboolean eos_seen; guint64 origin; } Probe;
static GstPadProbeReturn observe_eos(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad; Probe *p=data;
  GstEvent *e=GST_PAD_PROBE_INFO_EVENT(info);
  if(e&&GST_EVENT_TYPE(e)==GST_EVENT_EOS){p->eos_seen=TRUE;p->r->eos_events++;}
  return GST_PAD_PROBE_OK;
}
static GstPadProbeReturn observe_buffer(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad; Probe *p=data; Result *r=p->r;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info); guint8 id=0;
  if(!b||r->probe_total>=MAX_OUT||!GST_BUFFER_PTS_IS_VALID(b)||
     GST_BUFFER_PTS(b)>=GST_CLOCK_TIME_NONE-p->origin||
     gst_buffer_extract(b,0,&id,1)!=1){r->probe_invalid++;return GST_PAD_PROBE_OK;}
  guint n=r->probe_total++;
  r->probe_id[n]=id;r->probe_epoch[n]=p->epoch;
  r->probe_pts[n]=GST_BUFFER_PTS(b)+p->origin;r->out_eos[n]=p->eos_seen?1u:0u;
  return GST_PAD_PROBE_OK;
}
static gboolean collect(guint side,gboolean gap,guint64 cap,gboolean drop_only,
    guint lo,guint hi,gboolean rebase,guint64 closing_cap,Result *r){
  guint64 origin=rebase?pts(side,lo):0;
  GError *error=NULL;
  gchar *description=g_strdup_printf(
    "appsrc name=s format=time block=false caps=\"video/x-raw,format=GRAY8,width=16,height=16,framerate=15/1\" ! "
    "videorate name=vr skip-to-first=true max-duplication-time=%" G_GUINT64_FORMAT
    " max-closing-segment-duplication-duration=%" G_GUINT64_FORMAT " drop-only=%s ! "
    "appsink name=k sync=false async=false",cap,closing_cap,drop_only?"true":"false");
  GstElement *p=gst_parse_launch(description,&error);
  g_free(description);
  GstElement *s=NULL,*k=NULL,*vr=NULL;
  GstPad *vr_sink=NULL,*vr_src=NULL;
  gulong sink_probe=0,src_probe=0;
  Probe probe={r,lo?1u:0u,FALSE,origin};
  gboolean ok=FALSE;
  if(!p||error)goto done;
  s=gst_bin_get_by_name(GST_BIN(p),"s");
  k=gst_bin_get_by_name(GST_BIN(p),"k");
  vr=gst_bin_get_by_name(GST_BIN(p),"vr");
  if(!s||!k||!vr)goto done;
  vr_sink=gst_element_get_static_pad(vr,"sink");vr_src=gst_element_get_static_pad(vr,"src");
  if(!vr_sink||!vr_src)goto done;
  sink_probe=gst_pad_add_probe(vr_sink,GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,observe_eos,&probe,NULL);
  src_probe=gst_pad_add_probe(vr_src,GST_PAD_PROBE_TYPE_BUFFER,observe_buffer,&probe,NULL);
  if(!sink_probe||!src_probe||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  for(guint i=lo;i<hi;i++)if(selected(side,i,gap)){
    guint8 bytes[256];
    memset(bytes,(int)i,sizeof bytes);
    GstBuffer *b=gst_buffer_new_allocate(NULL,sizeof bytes,NULL);
    if(!b)goto done;
    if(gst_buffer_fill(b,0,bytes,sizeof bytes)!=sizeof bytes){gst_buffer_unref(b);goto done;}
    GST_BUFFER_PTS(b)=pts(side,i)-origin;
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
      GST_CLOCK_TIME_IS_VALID(ts)&&ts<GST_CLOCK_TIME_NONE-origin&&r->total<MAX_OUT;
    if(valid)ts+=origin; /* report in original absolute coordinate only */
    if(valid){
      guint id=bytes[0];
      valid=id<IDS&&id>=lo&&id<hi&&selected(side,id,gap);
      for(guint j=1;j<sizeof bytes&&valid;j++)valid=bytes[j]==id;
      if(valid){
        if(r->total){
          if(ts<=r->last||r->last_id>(gint)id)r->order_error++;
          else if(ts-r->last>r->max_gap)r->max_gap=ts-r->last;
        }else r->first=ts;
        r->out_id[r->total]=id;r->out_pts[r->total]=ts;r->out_epoch[r->total]=lo?1u:0u;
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
  if(sink_probe)gst_pad_remove_probe(vr_sink,sink_probe);
  if(src_probe)gst_pad_remove_probe(vr_src,src_probe);
  if(vr_sink)gst_object_unref(vr_sink);
  if(vr_src)gst_object_unref(vr_src);
  if(vr)gst_object_unref(vr);
  if(s)gst_object_unref(s);
  if(k)gst_object_unref(k);
  if(p)gst_object_unref(p);
  if(error)g_error_free(error);
  return ok;
}
static gboolean trial(guint side,guint mode,Result *r){
  gboolean gap=mode!=0;
  guint64 cap=mode==2?0:300*GST_MSECOND;
  if(mode>=4){
    /* Independent epochs. Modes5/7 rebase each to its first PTS (restore
     * absolute coordinate only for readback); modes6/7 restrict closing
     * duration. These are experiments, not changes to actual recorder. */
    gboolean rebase=mode==5||mode==7;
    guint64 close_cap=mode==6||mode==7?1:GST_SECOND;
    return collect(side,TRUE,cap,FALSE,0,90,rebase,close_cap,r)&&
           collect(side,TRUE,cap,FALSE,90,IDS,rebase,close_cap,r);
  }
  return collect(side,gap,cap,mode==3,0,IDS,FALSE,GST_SECOND,r);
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
  guint candidate_mask[2]={0};gboolean baseline_ok=TRUE;
  for(guint side=0;side<2;side++)for(guint mode=0;mode<8;mode++){
    Result first={0};
    for(guint repeat=0;repeat<10;repeat++){
      Result r={0};
      if(!trial(side,mode,&r)||!r.total||r.order_error){gst_deinit();return 4;}
      if(r.probe_invalid||r.probe_total!=r.total||r.eos_events!=(mode>=4?2u:1u)||
         memcmp(r.probe_id,r.out_id,sizeof r.out_id)||
         memcmp(r.probe_pts,r.out_pts,sizeof r.out_pts)||
         memcmp(r.probe_epoch,r.out_epoch,sizeof r.out_epoch)){
        fprintf(stderr,"C545D_GAP_PROBE_INVALID,side=%u,mode=%u,repeat=%u,probe=%u,output=%u,eos=%u,invalid=%u\n",side,mode,repeat,r.probe_total,r.total,r.eos_events,r.probe_invalid);
        gst_deinit();return 8;
      }
      if(repeat==0)first=r;
      else if(memcmp(first.count,r.count,sizeof r.count)||first.total!=r.total||
              first.first!=r.first||first.last!=r.last||first.max_gap!=r.max_gap||
              memcmp(first.out_id,r.out_id,sizeof r.out_id)||
              memcmp(first.out_pts,r.out_pts,sizeof r.out_pts)||
              memcmp(first.out_epoch,r.out_epoch,sizeof r.out_epoch)||
              memcmp(first.out_eos,r.out_eos,sizeof r.out_eos)){gst_deinit();return 5;}
    }
    guint missing=0,duplicates=0,missing_id=IDS;
    for(guint i=0;i<IDS;i++)if(selected(side,i,mode!=0)){
      if(!first.count[i]){missing++;missing_id=i;}
      else duplicates+=first.count[i]-1;
    }
    fprintf(stderr,"C545D_GAP_REPLAY,side=%u,mode=%u,repeat=10,output=%u,missing=%u,last_missing_id=%u,duplicates=%u,max_gap_ns=%" G_GUINT64_FORMAT ",publication=0\n",
      side,mode,first.total,missing,missing_id,duplicates,first.max_gap);
    guint after_eos=0;
    for(guint j=0;j<first.total;j++)after_eos+=first.out_eos[j];
    fprintf(stderr,"C545D_GAP_EOS_PROBE,side=%u,mode=%u,events=%u,pre=%u,post=%u,matched=1,publication=0\n",side,mode,first.eos_events,first.total-after_eos,after_eos);
    /* Record every occurrence of repeated IDs and their actual output PTS
     * and epoch. A duplicate need not have occurred during EOS. */
    if(mode>=4){
      for(guint j=0;j<first.total;j++)if(first.count[first.out_id[j]]>1)
        fprintf(stderr,"C545D_GAP_DUP_DETAIL,side=%u,mode=%u,epoch=%u,row=%u,id=%u,pts_ns=%" G_GUINT64_FORMAT ",after_sink_eos=%u,publication=0\n",
          side,mode,first.out_epoch[j],j,first.out_id[j],first.out_pts[j],first.out_eos[j]);
      for(guint id=0;id<IDS;id++)if(selected(side,id,TRUE)&&!first.count[id])
        fprintf(stderr,"C545D_GAP_MISSING_DETAIL,side=%u,mode=%u,id=%u,publication=0\n",side,mode,id);
      if(!missing&&!duplicates&&first.max_gap>300*GST_MSECOND)candidate_mask[side]|=1u<<mode;
    }
    if((mode==0&&(missing||duplicates))||
       (mode==1&&(missing!=1||missing_id!=(side?68u:69u)||duplicates))||
       (mode==2&&(missing||duplicates!=(side?21u:20u))))baseline_ok=FALSE;
  }
  guint common=candidate_mask[0]&candidate_mask[1];
  fprintf(stderr,"C545D_GAP_COMPARISON_COMPLETE,trials=160,baseline_ok=%u,left_mask=%u,right_mask=%u,common_mask=%u,publication=0\n",
    baseline_ok?1u:0u,candidate_mask[0],candidate_mask[1],common);
  gst_deinit();
  if(!baseline_ok)return 7;
  if(!common)return 6; /* finite negative result; keep ordinary regressions */
  puts("C545D_GAP_WINDOWS_REPLAY_PASS,trials=160,publication=0");
  return 0;
}
