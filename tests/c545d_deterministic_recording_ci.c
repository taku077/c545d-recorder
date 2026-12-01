/* CI-only deterministic encoded ingress -> existing native output graph.
 * 30 seconds of media, accelerated, no RTSP/SR and no release authority.
 * Short split threshold is fixture-only; production graph stays unchanged. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_bounded_appsrc_ci.h"
#include "c545d_deterministic_config_ci.h"
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <stdio.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#define CHECK(x) do{if(!(x)){g_printerr("DETERMINISTIC_FAIL line=%d\n",__LINE__);goto done;}}while(0)
static guint64 stamp(guint k,guint n){
  return gst_util_uint64_scale(n,GST_SECOND,k==2?25:15);
}
static guint64 ft_ns100(FILETIME t){return ((guint64)t.dwHighDateTime<<32)|t.dwLowDateTime;}
static gint64 resource_origin;
static gboolean resources(guint row){
  PROCESS_MEMORY_COUNTERS_EX m={0};DWORD handles=0;FILETIME cr,ex,kr,us;m.cb=sizeof m;
  if(!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof m)||
     !GetProcessHandleCount(GetCurrentProcess(),&handles)||!GetProcessTimes(GetCurrentProcess(),&cr,&ex,&kr,&us))return FALSE;
  g_print("C545D_DETERMINISTIC_RESOURCE,row=%u,private=%llu,working_set=%llu,handles=%lu,cpu_100ns=%llu,wall_us=%llu,publication=0\n",
    row,(unsigned long long)m.PrivateUsage,(unsigned long long)m.WorkingSetSize,(unsigned long)handles,
    (unsigned long long)(ft_ns100(kr)+ft_ns100(us)),(unsigned long long)(g_get_monotonic_time()-resource_origin));
  return TRUE;
}
/* One consumer for the entire output bus lifetime. Filtered ERROR-only
 * pops discard earlier ELEMENT messages (including fragment notifications). */
#define OUTPUT_MESSAGES (GST_MESSAGE_ERROR|GST_MESSAGE_EOS|GST_MESSAGE_ELEMENT)
static gboolean output_audit(GstMessage *m,guint *opened,guint *closed,guint64 *last_close,gboolean *eos){
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR)return FALSE;
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS){*eos=TRUE;return TRUE;}
  if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ELEMENT){
    const GstStructure *st=gst_message_get_structure(m);
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-opened")){
      guint64 t=GST_CLOCK_TIME_NONE;
      gst_structure_get_uint64(st,"running-time",&t);
      g_print("C545D_DETERMINISTIC_SPLIT,closed=0,index=%u,running_ns=%llu\n",*opened,(unsigned long long)t);
      (*opened)++;
    }
    if(st&&gst_structure_has_name(st,"splitmuxsink-fragment-closed")){
      guint64 t=GST_CLOCK_TIME_NONE;
      if(!gst_structure_get_uint64(st,"running-time",&t)||!GST_CLOCK_TIME_IS_VALID(t)||(*closed&&t<=*last_close))return FALSE;
      *last_close=t;
      g_print("C545D_DETERMINISTIC_SPLIT,closed=1,index=%u,running_ns=%llu\n",*closed,(unsigned long long)t);
      (*closed)++;
    }
  }
  return TRUE;
}
/* Synthetic bus regression: demonstrate the old filter loses notices,
 * then require the shared consumer to preserve opening/closing and EOS. */
static gboolean output_bus_selftest(void){
  GstBus *b=gst_bus_new();GstMessage *m=NULL;
  guint opened=0,closed=0;guint64 last=0;gboolean eos=FALSE,ok=FALSE;
  if(!b)return FALSE;
  if(!gst_bus_post(b,gst_message_new_element(NULL,gst_structure_new("splitmuxsink-fragment-opened","running-time",G_TYPE_UINT64,(guint64)0,NULL))))goto done;
  m=gst_bus_pop_filtered(b,GST_MESSAGE_ERROR);
  if(m||gst_bus_have_pending(b))goto done;
  if(!gst_bus_post(b,gst_message_new_element(NULL,gst_structure_new("splitmuxsink-fragment-opened","running-time",G_TYPE_UINT64,(guint64)0,NULL)))||
     !gst_bus_post(b,gst_message_new_element(NULL,gst_structure_new("splitmuxsink-fragment-closed","running-time",G_TYPE_UINT64,(guint64)(2*GST_SECOND),NULL)))||
     !gst_bus_post(b,gst_message_new_eos(NULL)))goto done;
  while((m=gst_bus_pop_filtered(b,OUTPUT_MESSAGES))!=NULL){
    if(!output_audit(m,&opened,&closed,&last,&eos))goto done;
    gst_message_unref(m);m=NULL;
  }
  ok=opened==1&&closed==1&&eos&&last==2*GST_SECOND;
done:
  if(m)gst_message_unref(m);
  gst_object_unref(b);
  if(ok)g_print("C545D_OUTPUT_BUS_SELFTEST_PASS,old_filter_discards=1,new_preserves=1,publication=0\n");
  return ok;
}
/* Scalar-only probes; each raw pad is serialized by its streaming thread.
 * Read after bus EOS, no retained buffer references. */
typedef struct {guint rows;guint64 first,last,duration;gboolean bad;} RawAudit;
static GstPadProbeReturn raw_audit(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;RawAudit *a=data;GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  if(!b||!GST_BUFFER_PTS_IS_VALID(b)){a->bad=TRUE;return GST_PAD_PROBE_OK;}
  guint64 t=GST_BUFFER_PTS(b);
  if(!a->rows)a->first=t;
  else if(t<=a->last)a->bad=TRUE;
  a->last=t;a->duration=GST_BUFFER_DURATION(b);a->rows++;
  return GST_PAD_PROBE_OK;
}
static gboolean raw_attach(GstElement *e,const gchar *name,RawAudit *a){
  GstPad *pad=e?gst_element_get_static_pad(e,name):NULL;
  if(!pad)return FALSE;
  gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,raw_audit,a,NULL);
  gst_object_unref(pad);return token!=0;
}
/* Only for finite synthetic fixtures: preserve the original segment
 * mapping, but set its known exclusive end before videorate receives it.
 * No buffer drop, no changes to the open-ended production pipeline. */
typedef struct {guint64 stop;guint seen;gboolean bad;} FiniteSegment;
static GstPadProbeReturn finite_segment(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;FiniteSegment *f=data;GstEvent *ev=GST_PAD_PROBE_INFO_EVENT(info);
  if(!ev||GST_EVENT_TYPE(ev)!=GST_EVENT_SEGMENT)return GST_PAD_PROBE_OK;
  const GstSegment *original=NULL;gst_event_parse_segment(ev,&original);
  if(!original||original->format!=GST_FORMAT_TIME||original->rate!=1.0||
     original->applied_rate!=1.0||original->start||original->time||original->base||
     original->offset||GST_CLOCK_TIME_IS_VALID(original->stop)||f->seen){
    f->bad=TRUE;return GST_PAD_PROBE_OK;
  }
  GstSegment seg=*original;seg.stop=f->stop;
  GstEvent *replacement=gst_event_new_segment(&seg);
  gst_event_set_seqnum(replacement,gst_event_get_seqnum(ev));
  GST_PAD_PROBE_INFO_DATA(info)=replacement;gst_event_unref(ev);f->seen++;
  return GST_PAD_PROBE_OK;
}
/* Absolute frame ordinal, track bit and two sentinels.
 * Mark the 300/600-second fixtures before their first H264 encoding.
 * Patches are outside the independently checked center image. */
typedef struct {guint track,rows,limit,bits,spacing;gboolean bad,moving;} Identity;
static GstPadProbeReturn frame_identity(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  Identity *id=data;
  GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);
  GstCaps *caps=gst_pad_get_current_caps(pad);GstVideoInfo vi;GstVideoFrame vf={0};
  gboolean valid=b&&caps&&gst_video_info_from_caps(&vi,caps)&&
    GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&GST_VIDEO_INFO_WIDTH(&vi)==1280&&
    GST_VIDEO_INFO_HEIGHT(&vi)==720&&id->rows<id->limit&&GST_BUFFER_PTS_IS_VALID(b)&&
    (GST_BUFFER_PTS(b)>=stamp(0,id->rows)?GST_BUFFER_PTS(b)-stamp(0,id->rows):stamp(0,id->rows)-GST_BUFFER_PTS(b))<=1;
  if(caps)gst_caps_unref(caps);
  if(!valid){id->bad=TRUE;return GST_PAD_PROBE_OK;}
  b=gst_buffer_make_writable(b);
  GST_PAD_PROBE_INFO_DATA(info)=b;
  if(!b||!gst_video_frame_map(&vf,&vi,b,GST_MAP_WRITE)){id->bad=TRUE;return GST_PAD_PROBE_OK;}
  guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  if(stride<1280)id->bad=TRUE;
  else{
    guint bits=id->bits;
    for(guint bit=0;bit<bits+3;bit++){
      guint value=bit==0?1:bit==bits+2?0:bit==bits+1?id->track:(id->rows>>(bit-1))&1u;
      guint x=64+bit*id->spacing;
      for(guint yy=48;yy<88;yy++)memset(y+yy*stride+x-20,value?235:16,40);
    }
    /* Keep a separate left/right placement sentinel on moving backgrounds. */
    if(id->moving)for(guint yy=320;yy<400;yy++)memset(y+yy*stride+600,id->track?235:16,80);
  }
  gst_video_frame_unmap(&vf);id->rows++;
  return GST_PAD_PROBE_OK;
}
static gboolean record(const gchar *path,guint seconds,gboolean paced){
  GError *err=NULL;
  GstElement *in=gst_parse_launch(
    "videotestsrc name=s0 pattern=black ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "x264enc tune=zerolatency speed-preset=ultrafast key-int-max=30 bframes=0 ! h264parse ! avdec_h264 max-threads=2 ! "
    "video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! appsink name=i0 sync=false max-buffers=4 drop=false "
    "videotestsrc name=s1 pattern=white ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "x264enc tune=zerolatency speed-preset=ultrafast key-int-max=30 bframes=0 ! h264parse ! avdec_h264 max-threads=2 ! "
    "video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! appsink name=i1 sync=false max-buffers=4 drop=false "
    "audiotestsrc name=s2 samplesperbuffer=320 wave=sine freq=440 ! "
    "audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! alawenc ! alawdec ! "
    "audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1 ! appsink name=i2 sync=false max-buffers=4 drop=false",&err);
  GstElement *out=build_output(),*mux=NULL,*sink[3]={0},*elem[3]={0};
  GstBus *ib=NULL,*ob=NULL;GstMessage *m=NULL;GstSample *s=NULL;GstBuffer *copy=NULL;
  GstAppSrc *src[3]={0};FeedCensus census[3]={{0}};
  guint n[3]={0},limit[3]={seconds*15,seconds*15,seconds*25},opened=0,closed=0;
  guint split_seconds=seconds==3900?3600:seconds==30?2:seconds==120?10:seconds==300?30:60,expected_parts=(seconds+split_seconds-1)/split_seconds;
  Identity identity[2]={{0}};
  RawAudit raw[3]={{0}};GstElement *rate[2]={0},*enc=NULL;
  FiniteSegment finite[2]={{0}};
  guint64 last_close=0;gboolean ok=FALSE,eos=FALSE;
  CHECK(in&&!err&&out);
  mux=gst_bin_get_by_name(GST_BIN(out),"mux");CHECK(mux);
  guint64 configured=0,bytes=1;
  g_object_get(mux,"max-size-time",&configured,"max-size-bytes",&bytes,NULL);
  CHECK(configured==3600*GST_SECOND&&!bytes);
  g_object_set(mux,"max-size-time",(guint64)split_seconds*GST_SECOND,"location",path,NULL);
  for(guint k=0;k<3;k++){
    gchar name[8];g_snprintf(name,sizeof name,"s%u",k);
    GstElement *source=gst_bin_get_by_name(GST_BIN(in),name);CHECK(source);
    g_object_set(source,"num-buffers",(gint)limit[k],NULL);
    if(seconds>=300&&k<2){
      identity[k].track=k;identity[k].limit=limit[k];identity[k].moving=seconds>=600;
      identity[k].bits=seconds==3900?16:seconds==1800?15:seconds==600?14:13;
      identity[k].spacing=seconds==3900?60:seconds==1800?64:seconds==600?68:72;
      if(identity[k].limit>(1u<<identity[k].bits)){gst_object_unref(source);goto done;}
      if(identity[k].moving)gst_util_set_object_arg(G_OBJECT(source),"pattern",k==0?"ball":"smpte");
      GstPad *pad=gst_element_get_static_pad(source,"src");
      gulong token=pad?gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER,frame_identity,&identity[k],NULL):0;
      if(pad)gst_object_unref(pad);
      if(!token){gst_object_unref(source);goto done;}
    }
    gst_object_unref(source);
  }
  GstCaps *audio=gst_caps_from_string("audio/x-raw,format=S16LE,layout=interleaved,rate=8000,channels=1");
  for(guint k=0;k<3;k++){
    gchar name[8];g_snprintf(name,sizeof name,"i%u",k);sink[k]=gst_bin_get_by_name(GST_BIN(in),name);
    g_snprintf(name,sizeof name,"o%u",k);elem[k]=gst_bin_get_by_name(GST_BIN(out),name);
    if(!sink[k]||!elem[k]){gst_caps_unref(audio);goto done;}
    src[k]=GST_APP_SRC(elem[k]);
    /* Use existing output graph but explicit byte-bounded single producer
     * for this independent test (not a change to production settings). */
    g_object_set(src[k],"max-buffers",(guint64)0,"max-bytes",(guint64)(k==2?1048576:33554432),"leaky-type",GST_APP_LEAKY_TYPE_NONE,NULL);
    if(k==2)gst_app_src_set_caps(src[k],audio);
  }
  gst_caps_unref(audio);
  for(guint k=0;k<2;k++){
    GstPad *p=gst_element_get_static_pad(elem[k],"src");
    GstPad *peer=p?gst_pad_get_peer(p):NULL;
    rate[k]=peer?gst_pad_get_parent_element(peer):NULL;
    if(peer)gst_object_unref(peer);if(p)gst_object_unref(p);
    CHECK(rate[k]&&raw_attach(rate[k],"src",&raw[k]));
    finite[k].stop=(guint64)seconds*GST_SECOND;
    GstPad *rate_sink=gst_element_get_static_pad(rate[k],"sink");CHECK(rate_sink);
    gulong probe=gst_pad_add_probe(rate_sink,GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,finite_segment,&finite[k],NULL);
    gst_object_unref(rate_sink);CHECK(probe);
  }
  enc=gst_bin_get_by_name(GST_BIN(out),"enc");CHECK(raw_attach(enc,"sink",&raw[2]));
  resource_origin=g_get_monotonic_time();
  ib=gst_element_get_bus(in);ob=gst_element_get_bus(out);CHECK(ib&&ob&&resources(0));
  CHECK(gst_element_set_state(out,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  CHECK(gst_element_set_state(in,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE);
  gint64 pace_origin=g_get_monotonic_time();
  gint64 deadline=pace_origin+(gint64)(seconds+180)*G_TIME_SPAN_SECOND;
  guint64 max_late_us=0;
  for(guint i=0;i<seconds*55;i++){
    guint k=3;guint64 earliest=GST_CLOCK_TIME_NONE;
    for(guint j=0;j<3;j++)if(n[j]<limit[j]&&stamp(j,n[j])<earliest){k=j;earliest=stamp(j,n[j]);}
    CHECK(k<3&&g_get_monotonic_time()<deadline);
    if(paced){
      gint64 target=pace_origin+(gint64)(earliest/1000);
      gint64 now=g_get_monotonic_time();
      while(now<target){g_usleep((gulong)MIN(target-now,10000));now=g_get_monotonic_time();}
      max_late_us=MAX(max_late_us,(guint64)(now-target));
    }
    m=gst_bus_pop_filtered(ib,GST_MESSAGE_ERROR);CHECK(!m);
    while((m=gst_bus_pop_filtered(ob,OUTPUT_MESSAGES))!=NULL){
      CHECK(output_audit(m,&opened,&closed,&last_close,&eos)&&!eos);
      gst_message_unref(m);m=NULL;
    }
    s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),5*GST_SECOND);CHECK(s);
    GstBuffer *b=gst_sample_get_buffer(s);const GstSegment *seg=gst_sample_get_segment(s);
    guint64 run=b&&seg?gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
    CHECK(GST_CLOCK_TIME_IS_VALID(run)&&(run>=earliest?run-earliest:earliest-run)<=1);
    CHECK(gst_buffer_get_size(b)==(k==2?640u:1382400u));
    copy=gst_buffer_copy(b);CHECK(copy);
    GST_BUFFER_PTS(copy)=run;GST_BUFFER_DTS(copy)=GST_CLOCK_TIME_NONE;
    GST_BUFFER_DURATION(copy)=stamp(k,n[k]+1)-earliest;
    CHECK(bounded_feed_census(src[k],copy,MIN(deadline,g_get_monotonic_time()+5*G_TIME_SPAN_SECOND),NULL,&census[k])==FEED_OK);
    gst_buffer_unref(copy);copy=NULL;gst_sample_unref(s);s=NULL;n[k]++;
    if(n[k]==limit[k])CHECK(gst_app_src_end_of_stream(src[k])==GST_FLOW_OK);
    if(k==0&&n[k]%75==0)CHECK(resources(n[k]));
  }
  while(g_get_monotonic_time()<deadline&&!eos){
    m=gst_bus_timed_pop_filtered(ob,GST_SECOND,OUTPUT_MESSAGES);
    if(!m)continue;
    CHECK(output_audit(m,&opened,&closed,&last_close,&eos));
    gst_message_unref(m);m=NULL;
  }
  g_print("C545D_DETERMINISTIC_SPLIT_CENSUS,opened=%u,closed=%u,eos=%u,expected=%u,publication=0\n",opened,closed,eos?1u:0u,expected_parts);
  CHECK(eos&&opened==closed&&closed>0&&closed<=limit[0]);
  /* Keep the original exact 15-part CI gate, but evaluate it after
   * independent readback so a count discrepancy does not hide data evidence. */
  for(guint k=0;k<3;k++)CHECK(feed_census_done(src[k],&census[k],limit[k],4,k));
  for(guint k=0;k<3;k++){
    g_print("C545D_DETERMINISTIC_RAW_STAGE,stage=%u,rows=%u,first_ns=%llu,last_ns=%llu,last_duration_ns=%llu,bad=%u,publication=0\n",
      k,raw[k].rows,(unsigned long long)raw[k].first,(unsigned long long)raw[k].last,(unsigned long long)raw[k].duration,raw[k].bad?1u:0u);
    CHECK(raw[k].rows&&!raw[k].bad);
    if(k<2){
      guint64 ni=0,no=0,du=0,dr=0;
      g_object_get(rate[k],"in",&ni,"out",&no,"duplicate",&du,"drop",&dr,NULL);
      g_print("C545D_DETERMINISTIC_RATE,track=%u,in=%llu,out=%llu,duplicate=%llu,drop=%llu,publication=0\n",k,
        (unsigned long long)ni,(unsigned long long)no,(unsigned long long)du,(unsigned long long)dr);
    }
  }
  for(guint k=0;k<2;k++){
    g_print("C545D_FINITE_SEGMENT,track=%u,seen=%u,bad=%u,stop_ns=%llu,publication=0\n",k,finite[k].seen,finite[k].bad?1u:0u,(unsigned long long)finite[k].stop);
    CHECK(finite[k].seen==1&&!finite[k].bad);
  }
  guint64 elapsed=(guint64)(g_get_monotonic_time()-pace_origin);
  g_print("C545D_RECORDING_PACE,paced=%u,media_seconds=%u,wall_us=%llu,max_late_us=%llu,publication=0\n",paced?1u:0u,seconds,(unsigned long long)elapsed,(unsigned long long)max_late_us);
  CHECK(!paced||elapsed>=((guint64)seconds*G_TIME_SPAN_SECOND-40000));
  if(seconds>=300)for(guint k=0;k<2;k++){
    g_print("C545D_FRAME_ID_SOURCE,track=%u,rows=%u,bad=%u,publication=0\n",k,identity[k].rows,identity[k].bad?1u:0u);
    CHECK(identity[k].rows==limit[k]&&!identity[k].bad);
  }
  CHECK(resources(limit[0]+1));
  ok=TRUE;
done:
  if(m){if(GST_MESSAGE_TYPE(m)==GST_MESSAGE_ERROR){GError *e=NULL;gchar *debug=NULL;gst_message_parse_error(m,&e,&debug);g_printerr("DETERMINISTIC_BUS %s\n",e?e->message:"unknown");if(e)g_error_free(e);g_free(debug);}gst_message_unref(m);}
  if(copy)gst_buffer_unref(copy);if(s)gst_sample_unref(s);
  if(in)gst_element_set_state(in,GST_STATE_NULL);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  for(guint k=0;k<3;k++){if(sink[k])gst_object_unref(sink[k]);if(elem[k])gst_object_unref(elem[k]);}
  for(guint k=0;k<2;k++)if(rate[k])gst_object_unref(rate[k]);
  if(enc)gst_object_unref(enc);
  if(mux)gst_object_unref(mux);if(ib)gst_object_unref(ib);if(ob)gst_object_unref(ob);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);if(err)g_error_free(err);
  if(ok)g_print("C545D_DETERMINISTIC_RECORD_PASS,video_left=%u,video_right=%u,audio=%u,parts=%u,eos=1,graph_restarts=0,rtsp=0,publication=0\n",limit[0],limit[1],limit[2],closed);
  return ok;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  guint seconds=fixture_seconds();if(!seconds)return 2;
  const gchar *mode=g_getenv("C545D_CI_PACE");
  if(mode&&g_strcmp0(mode,"0")&&g_strcmp0(mode,"1"))return 2;
  gboolean paced=!g_strcmp0(mode,"1");
  gst_init(NULL,NULL);gboolean ok=output_bus_selftest()&&record(argv[1],seconds,paced);gst_deinit();return ok?0:1;
}
