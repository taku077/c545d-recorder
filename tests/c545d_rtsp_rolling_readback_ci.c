/* CI-only generic independent readback: format, decoded counts,
 * monotonic timestamps and cadence. Not a source-frame identity oracle. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
typedef struct {guint track,rows;guint64 samples,first,last,end,max_step;guint outside;gboolean bad;} Read;
static GstFlowReturn take(GstAppSink *sink,gpointer d){
  Read *r=d;GstSample *s=gst_app_sink_pull_sample(sink);if(!s){r->bad=TRUE;return GST_FLOW_ERROR;}
  GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
  guint64 p=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
  guint64 n=b?gst_buffer_get_size(b):0,span=r->track?gst_util_uint64_scale(n/2,GST_SECOND,48000):66666667u;
  if(!GST_CLOCK_TIME_IS_VALID(p)||!n||!span||(r->track&&n%2)||(r->rows&&p<=r->last)||p>=GST_CLOCK_TIME_NONE-span){
    r->bad=TRUE;gst_sample_unref(s);return GST_FLOW_ERROR;
  }
  if(r->rows){
    guint64 expected=r->track?r->end:r->last+66666667u;
    guint64 diff=p>expected?p-expected:expected-p;
    r->max_step=MAX(r->max_step,diff);r->outside+=diff>1000000u;
  }else r->first=p;
  r->last=p;r->end=p+span;r->rows++;if(r->track)r->samples+=n/2;
  gst_sample_unref(s);return GST_FLOW_OK;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  gst_init(NULL,NULL);GError *err=NULL;Read r[2]={{0},{1}};gboolean ok=FALSE;
  GstElement *p=gst_parse_launch(
    "filesrc name=in ! qtdemux name=d "
    "d.video_0 ! queue ! h264parse ! avdec_h264 ! video/x-raw,format=I420,width=2560,height=720,framerate=15/1 ! appsink name=v sync=false emit-signals=true max-buffers=4 drop=false "
    "d.audio_0 ! queue ! aacparse ! avdec_aac ! audioconvert ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! appsink name=a sync=false emit-signals=true max-buffers=4 drop=false",&err);
  GstElement *in=NULL,*v=NULL,*a=NULL;GstBus *bus=NULL;GstMessage *m=NULL;
  if(!p||err)goto done;
  in=gst_bin_get_by_name(GST_BIN(p),"in");v=gst_bin_get_by_name(GST_BIN(p),"v");a=gst_bin_get_by_name(GST_BIN(p),"a");
  bus=gst_element_get_bus(p);if(!in||!v||!a||!bus)goto done;
  g_object_set(in,"location",argv[1],NULL);
  g_signal_connect(v,"new-sample",G_CALLBACK(take),&r[0]);g_signal_connect(a,"new-sample",G_CALLBACK(take),&r[1]);
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  m=gst_bus_timed_pop_filtered(bus,180*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
  ok=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS&&!r[0].bad&&!r[1].bad&&r[0].rows&&r[1].samples;
done:
  if(p){gst_element_set_state(p,GST_STATE_NULL);if(gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;}
  for(guint k=0;k<2;k++)g_print("C545D_ROLLING_MP4_READBACK,track=%u,rows=%u,samples=%llu,first_ns=%llu,end_ns=%llu,max_step_error_ns=%llu,outside_1ms=%u,publication=0\n",k,r[k].rows,(unsigned long long)r[k].samples,(unsigned long long)r[k].first,(unsigned long long)r[k].end,(unsigned long long)r[k].max_step,r[k].outside);
  g_print("C545D_ROLLING_MP4_READBACK_RESULT,ok=%u,format=1,source_identity=0,physical_sync_proof=0,publication=0\n",ok);
  if(m)gst_message_unref(m);if(bus)gst_object_unref(bus);if(in)gst_object_unref(in);if(v)gst_object_unref(v);if(a)gst_object_unref(a);if(p)gst_object_unref(p);if(err)g_error_free(err);
  return ok?0:1;
}
