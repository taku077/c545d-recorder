/* Hosted-only: compare element output with independently initialized
 * GstAudioConverter count model, using the pinned audioresample defaults. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/audio/audio.h>
#include <gst/audio/audio-converter.h>
#include <gst/audio/audio-resampler.h>
#include <stdio.h>
#define MAX_ROWS 128
static guint input_count(guint arm,guint i){
  if(arm==0)return 320;
  if(arm==1)return 160;
  if(arm==2)return (i&1)?480:160;
  return (i%3==0)?81:(i%3==1)?319:511;
}
static gboolean run(guint arm){
  guint blocks=arm==1?40:20;
  GstAudioInfo in,out;
  gst_audio_info_set_format(&in,GST_AUDIO_FORMAT_S16LE,8000,1,NULL);
  gst_audio_info_set_format(&out,GST_AUDIO_FORMAT_S16LE,48000,1,NULL);
  GstStructure *opts=gst_structure_new_empty("resampler-options");
  gst_audio_resampler_options_set_quality(GST_AUDIO_RESAMPLER_METHOD_KAISER,
    GST_AUDIO_RESAMPLER_QUALITY_DEFAULT,8000,48000,opts);
  gst_structure_set(opts,
    GST_AUDIO_CONVERTER_OPT_RESAMPLER_METHOD,GST_TYPE_AUDIO_RESAMPLER_METHOD,GST_AUDIO_RESAMPLER_METHOD_KAISER,
    GST_AUDIO_RESAMPLER_OPT_FILTER_MODE,GST_TYPE_AUDIO_RESAMPLER_FILTER_MODE,GST_AUDIO_RESAMPLER_FILTER_MODE_AUTO,
    GST_AUDIO_RESAMPLER_OPT_FILTER_MODE_THRESHOLD,G_TYPE_UINT,1048576u,
    GST_AUDIO_RESAMPLER_OPT_FILTER_INTERPOLATION,GST_TYPE_AUDIO_RESAMPLER_FILTER_INTERPOLATION,GST_AUDIO_RESAMPLER_FILTER_INTERPOLATION_CUBIC,NULL);
  GstAudioConverter *model=gst_audio_converter_new(GST_AUDIO_CONVERTER_FLAG_VARIABLE_RATE,&in,&out,opts);
  if(!model)return FALSE;
  guint counts[MAX_ROWS]={0},expected_rows=0;
  guint64 total_in=0,total_model=0,total_actual=0;
  gsize latency=gst_audio_converter_get_max_latency(model);
  gboolean ok=latency>0&&latency<=512;
  gint16 input[512],output[4096];
  for(guint j=0;j<G_N_ELEMENTS(input);j++)input[j]=(gint16)(j*31+1);
  for(guint i=0;i<=blocks&&ok;i++){
    gsize n=i==blocks?latency:input_count(arm,i);
    gsize m=gst_audio_converter_get_out_frames(model,n);
    if(!m||m>G_N_ELEMENTS(output)||expected_rows>=MAX_ROWS){ok=FALSE;break;}
    gpointer ip[]={input},op[]={output};
    if(!gst_audio_converter_samples(model,0,i==blocks?NULL:ip,n,op,m)){ok=FALSE;break;}
    counts[expected_rows++]=(guint)m;total_model+=m;
  }
  GError *err=NULL;
  GstElement *pipe=gst_parse_launch("appsrc name=src format=time caps=\"audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1\" ! audioresample ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! appsink name=sink sync=false async=false",&err);
  if(!pipe||err){if(err)g_error_free(err);if(pipe)gst_object_unref(pipe);gst_audio_converter_free(model);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(pipe),"src"),*sink=gst_bin_get_by_name(GST_BIN(pipe),"sink");
  ok=ok&&src&&sink&&gst_element_set_state(pipe,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  for(guint i=0;i<blocks&&ok;i++){
    guint n=input_count(arm,i);
    GstBuffer *b=gst_buffer_new_allocate(NULL,n*2,NULL);
    if(!b){ok=FALSE;break;}
    if(gst_buffer_fill(b,0,input,n*2)!=n*2){gst_buffer_unref(b);ok=FALSE;break;}
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=total_in*125000;
    GST_BUFFER_DURATION(b)=n*125000;
    total_in+=n;
    if(gst_app_src_push_buffer(GST_APP_SRC(src),b)!=GST_FLOW_OK)ok=FALSE;
  }
  if(ok)ok=gst_app_src_end_of_stream(GST_APP_SRC(src))==GST_FLOW_OK;
  guint actual_rows=0,mismatch=0,last=0;gboolean eos=FALSE;guint64 pts_peak=0;
  while(ok&&actual_rows<MAX_ROWS){
    GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),3*GST_SECOND);
    if(!s){eos=gst_app_sink_is_eos(GST_APP_SINK(sink));break;}
    GstBuffer *b=gst_sample_get_buffer(s);
    if(!b||gst_buffer_get_size(b)%2||!GST_BUFFER_PTS_IS_VALID(b)){gst_sample_unref(s);ok=FALSE;break;}
    guint n=(guint)(gst_buffer_get_size(b)/2);
    guint64 expected_pts=gst_util_uint64_scale_int_round(total_actual,GST_SECOND,48000);
    guint64 pts=GST_BUFFER_PTS(b),gap=pts>=expected_pts?pts-expected_pts:expected_pts-pts;
    pts_peak=MAX(pts_peak,gap);
    if(actual_rows>=expected_rows||n!=counts[actual_rows])mismatch++;
    printf("C545D_RESAMPLE_MODEL_POINT,arm=%u,index=%u,actual=%u,model=%u\n",arm,actual_rows,n,actual_rows<expected_rows?counts[actual_rows]:0);
    total_actual+=n;actual_rows++;last=n;gst_sample_unref(s);
  }
  ok=ok&&eos&&actual_rows==expected_rows&&total_actual==total_model&&!mismatch&&!pts_peak;
  printf("C545D_RESAMPLE_MODEL_RESULT,arm=%u,complete=%d,input=%llu,model=%llu,actual=%llu,nominal_delta=%lld,rows=%u,model_rows=%u,latency=%llu,tail=%u,mismatch=%u,pts_peak_ns=%llu,eos=%d\n",
    arm,ok,(unsigned long long)total_in,(unsigned long long)total_model,(unsigned long long)total_actual,(long long)total_actual-(long long)total_in*6,actual_rows,expected_rows,(unsigned long long)latency,last,mismatch,(unsigned long long)pts_peak,eos);
  gst_element_set_state(pipe,GST_STATE_NULL);
  if(src)gst_object_unref(src);if(sink)gst_object_unref(sink);gst_object_unref(pipe);gst_audio_converter_free(model);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=TRUE;
  for(guint i=0;i<4;i++)if(!run(i))ok=FALSE;
  if(!ok)return 3;
  puts("C545D_RESAMPLE_MODEL_PASS,arms=4,production_qualification_implied=0");return 0;
}
