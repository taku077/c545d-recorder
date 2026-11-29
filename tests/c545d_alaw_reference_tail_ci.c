/* Hosted-only all-code PCMA and resampler EOS metadata calibration. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <stdio.h>
#define N 20u
#define SAMPLES 320u
#define STEP (40*GST_MSECOND)
#define ORIGIN (G_GUINT64_CONSTANT(3900000000)*GST_SECOND)
static guint8 code(guint i,guint j){return (guint8)((i*37+j)&255u);}
static guint16 canonical(guint8 x){
  guint a=x^0x55u,seg=(a>>4)&7u,q=a&15u;
  gint t=(gint)(seg?((2u*q+33u)<<(seg+2)):((2u*q+1u)<<3));
  return (guint16)((a&128u)?t:-t);
}
static gboolean has_ref(guint mode,guint i){return mode==0||i>=5;}
static gboolean run(guint resample,guint mode){
  GError *err=NULL;
  GstElement *p=gst_parse_launch(resample?
    "appsrc name=src format=time caps=\"audio/x-alaw,rate=8000,channels=1\" ! alawdec ! audioresample ! audio/x-raw,rate=48000,channels=1,format=S16LE ! appsink name=sink sync=false async=false":
    "appsrc name=src format=time caps=\"audio/x-alaw,rate=8000,channels=1\" ! alawdec ! appsink name=sink sync=false async=false",&err);
  if(!p||err){if(err)g_error_free(err);if(p)gst_object_unref(p);return FALSE;}
  GstElement *src=gst_bin_get_by_name(GST_BIN(p),"src"),*sink=gst_bin_get_by_name(GST_BIN(p),"sink");
  GstCaps *ntp=gst_caps_new_empty_simple("timestamp/x-ntp");
  gboolean ok=src&&sink&&ntp;
  if(ok)ok=gst_element_set_state(p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
  for(guint i=0;i<N&&ok;i++){
    GstBuffer *b=gst_buffer_new_allocate(NULL,SAMPLES,NULL);
    guint8 bytes[SAMPLES];
    if(!b){ok=FALSE;break;}
    for(guint j=0;j<SAMPLES;j++)bytes[j]=code(i,j);
    if(gst_buffer_fill(b,0,bytes,SAMPLES)!=SAMPLES){gst_buffer_unref(b);ok=FALSE;break;}
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=i*STEP;GST_BUFFER_DURATION(b)=STEP;
    if(has_ref(mode,i)&&!gst_buffer_add_reference_timestamp_meta(b,ntp,ORIGIN+i*STEP,STEP)){gst_buffer_unref(b);ok=FALSE;break;}
    if(gst_app_src_push_buffer(GST_APP_SRC(src),b)!=GST_FLOW_OK)ok=FALSE;
  }
  if(ok)ok=gst_app_src_end_of_stream(GST_APP_SRC(src))==GST_FLOW_OK;
  guint rows=0,meta_rows=0,invalid=0,backward=0,inner_missing=0,tail_rows=0,tail_samples=0,last_samples=0,word_mismatch=0,meta_mismatch=0;
  guint64 total=0,prev=GST_CLOCK_TIME_NONE,ref_prev=0,max_gap=0;
  gboolean seen[256]={FALSE},eos=FALSE;
  while(ok&&rows<64){
    GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink),3*GST_SECOND);
    if(!s){eos=gst_app_sink_is_eos(GST_APP_SINK(sink));break;}
    GstBuffer *b=gst_sample_get_buffer(s);
    GstMapInfo m;
    if(!b||!GST_BUFFER_PTS_IS_VALID(b)||!gst_buffer_map(b,&m,GST_MAP_READ)){gst_sample_unref(s);ok=FALSE;break;}
    guint n=(guint)(m.size/2);
    if(!n||m.size%2||n>4096)ok=FALSE;
    if(!resample&&ok){
      if(n!=SAMPLES||rows>=N||GST_BUFFER_PTS(b)!=rows*STEP||GST_BUFFER_DURATION(b)!=STEP)ok=FALSE;
      else for(guint j=0;j<n;j++){
        guint8 x=code(rows,j);seen[x]=TRUE;
        if(GST_READ_UINT16_LE(m.data+2*j)!=canonical(x))word_mismatch++;
      }
    }
    GstClockTime t=GST_BUFFER_PTS(b);
    if(rows&&t<=prev)backward++;
    guint64 nominal=gst_util_uint64_scale(total,GST_SECOND,resample?48000:8000);
    guint64 gap=t>=nominal?t-nominal:nominal-t;max_gap=MAX(max_gap,gap);
    gpointer state=NULL;GstMeta *item;guint count=0;guint64 r=0;
    while((item=gst_buffer_iterate_meta_filtered(b,&state,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *ref=(GstReferenceTimestampMeta*)item;
      if(ref->reference&&gst_caps_get_size(ref->reference)==1&&gst_structure_has_name(gst_caps_get_structure(ref->reference,0),"timestamp/x-ntp")){count++;r=ref->timestamp;}
    }
    gboolean valid=count==1&&GST_CLOCK_TIME_IS_VALID(r);
    if(count&&!valid)invalid++;
    if(valid){
      if(meta_rows&&r<=ref_prev)invalid++;
      inner_missing+=tail_rows;tail_rows=tail_samples=0;meta_rows++;ref_prev=r;
    }else if(meta_rows){tail_rows++;tail_samples+=n;}
    if(!resample&&(valid!=has_ref(mode,rows)||(valid&&r!=ORIGIN+rows*STEP)))meta_mismatch++;
    printf("C545D_ALAW_REF_POINT,resample=%u,mode=%u,index=%u,samples=%u,pts_ns=%llu,meta=%u\n",resample,mode,rows,n,(unsigned long long)t,(unsigned)valid);
    total+=n;prev=t;last_samples=n;rows++;
    gst_buffer_unmap(b,&m);gst_sample_unref(s);
  }
  guint codes=0;for(guint i=0;i<256;i++)if(seen[i])codes++;
  guint64 expected=(guint64)N*SAMPLES*(resample?6:1);
  ok=ok&&eos&&rows>0&&total==expected&&!backward&&!invalid&&max_gap<=1;
  if(!resample)ok=ok&&rows==N&&codes==256&&!word_mismatch&&!meta_mismatch;
  printf("C545D_ALAW_REF_RESULT,resample=%u,mode=%u,complete=%d,eos=%d,rows=%u,samples=%llu,expected=%llu,codes=%u,word_mismatch=%u,meta_mismatch=%u,meta_rows=%u,inner_missing=%u,tail_rows=%u,tail_samples=%u,last_samples=%u,invalid=%u,backward=%u,pts_peak_ns=%llu\n",
    resample,mode,ok,eos,rows,(unsigned long long)total,(unsigned long long)expected,codes,word_mismatch,meta_mismatch,meta_rows,inner_missing,tail_rows,tail_samples,last_samples,invalid,backward,(unsigned long long)max_gap);
  gst_element_set_state(p,GST_STATE_NULL);
  if(ntp)gst_caps_unref(ntp);
  if(src)gst_object_unref(src);
  if(sink)gst_object_unref(sink);
  gst_object_unref(p);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=TRUE;
  for(guint r=0;r<2;r++)for(guint m=0;m<2;m++)if(!run(r,m))ok=FALSE;
  if(!ok)return 3;
  puts("C545D_ALAW_REF_PASS,arms=4,production_qualification_implied=0");return 0;
}
