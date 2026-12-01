/* Hosted Windows experiment with the same default GstSystemClock API
 * used by the RTSP sender. No calibration changes, no RTP admission. */
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/rtp/gstrtpbuffer.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef struct {guint64 before,after,utc,ci,ce,cn,cd;} Pair;
typedef struct {gint64 lo,hi;} Interval;
static gboolean capture(GstClock *clock,Pair *p){
  FILETIME f;GstClockTime i,e,n,d;
  p->before=gst_clock_get_time(clock);
  GetSystemTimePreciseAsFileTime(&f);
  p->after=gst_clock_get_time(clock);
  gst_clock_get_calibration(clock,&i,&e,&n,&d);
  p->ci=i;p->ce=e;p->cn=n;p->cd=d;
  guint64 ticks=((guint64)f.dwHighDateTime<<32)|f.dwLowDateTime;
  const guint64 epoch=G_GUINT64_CONSTANT(94354848000000000);
  if(ticks<epoch||ticks-epoch>=(G_GUINT64_CONSTANT(1)<<32)*10000000u)return FALSE;
  p->utc=(ticks-epoch)*100u;
  return GST_CLOCK_TIME_IS_VALID(p->before)&&GST_CLOCK_TIME_IS_VALID(p->after)&&
    p->before<=p->after&&p->after-p->before<=GST_MSECOND&&n==1&&d==1;
}
static gboolean project(const Pair *p,guint64 tick,Interval *v){
  if(tick>p->before||p->after-tick>3*GST_SECOND||p->utc>G_MAXINT64||
    p->before>G_MAXINT64||p->after>G_MAXINT64)return FALSE;
  v->lo=(gint64)p->utc-(gint64)(p->after-tick)-100;
  v->hi=(gint64)p->utc-(gint64)(p->before-tick)+100;
  return v->lo>0&&v->hi>=v->lo;
}
static guint64 dist(gint64 a,gint64 b){return (guint64)(a>=b?a-b:b-a);}
/* Loaded projection experiment: RTP payloads traverse live H264/PCMA
 * pipelines, but no network, RTCP or receiver is used. The 12 selected
 * identities retain scalar evidence only, never GstBuffer references. */
typedef struct {
  Pair early;
  Interval mapped;
  guint64 media,due,base;
  guint32 ssrc,tick;
  guint16 seq;
  gboolean done;
} LoadedRow;
static gboolean stable_pair(const Pair *a,const Pair *b){
  return a->ci==b->ci&&a->ce==b->ce&&a->cn==b->cn&&a->cd==b->cd;
}
static gboolean loaded(GstClock *clock){
  GError *err=NULL;
  GstElement *p=gst_parse_launch(
    "videotestsrc is-live=true num-buffers=150 pattern=ball ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "x264enc speed-preset=ultrafast tune=zerolatency key-int-max=30 ! h264parse ! rtph264pay pt=96 ! appsink name=s0 sync=true max-buffers=8 drop=false "
    "videotestsrc is-live=true num-buffers=150 pattern=smpte ! video/x-raw,format=I420,width=1280,height=720,framerate=15/1 ! "
    "x264enc speed-preset=ultrafast tune=zerolatency key-int-max=30 ! h264parse ! rtph264pay pt=97 ! appsink name=s1 sync=true max-buffers=8 drop=false "
    "audiotestsrc is-live=true num-buffers=250 samplesperbuffer=320 wave=sine ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! "
    "alawenc ! rtppcmapay pt=8 ! appsink name=s2 sync=true max-buffers=8 drop=false",&err);
  GstElement *sink[3]={0};
  GstBus *bus=NULL;GstMessage *msg=NULL;
  LoadedRow rows[3][4]={0};
  const guint waits[]={1200,1500,1900,2500};
  guint selected[3]={0},seen[3]={0},skipped[3]={0},accepted=0;
  guint packets[3]={0},max_burst[3]={0};
  guint64 max_early_lag[3]={0};
  gboolean ok=FALSE,eos=FALSE;
  if(!p||err)goto done;
  gst_pipeline_use_clock(GST_PIPELINE(p),clock);
  bus=gst_element_get_bus(p);
  for(guint k=0;k<3;k++){
    gchar name[8];g_snprintf(name,sizeof name,"s%u",k);
    sink[k]=gst_bin_get_by_name(GST_BIN(p),name);
    if(!sink[k])goto done;
  }
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 deadline=g_get_monotonic_time()+20*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<deadline){
    while((msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS))!=NULL){
      if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR)goto done;
      eos=TRUE;gst_message_unref(msg);msg=NULL;
    }
    /* The former one-packet-per-poll loop imposed a packet-rate ceiling
     * unrelated to frame rate. Drain a bounded fair burst on each track,
     * and only sleep when no track has work. Keep clock gates unchanged. */
    gboolean progress=FALSE;
    for(guint k=0;k<3;k++){
      guint burst=0;
      for(;burst<64;burst++){
      GstSample *s=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),0);
      if(!s)break;
      progress=TRUE;packets[k]++;
      GstBuffer *b=gst_sample_get_buffer(s);
      GstRTPBuffer rtp=GST_RTP_BUFFER_INIT;
      if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&rtp)){gst_sample_unref(s);goto done;}
      if(k==2||gst_rtp_buffer_get_marker(&rtp)){
        seen[k]++;
        if(selected[k]<4){
          const GstSegment *seg=gst_sample_get_segment(s);
          guint64 run=seg&&seg->format==GST_FORMAT_TIME&&seg->rate==1.0&&seg->applied_rate==1.0&&GST_BUFFER_PTS_IS_VALID(b)?
            gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b)):GST_CLOCK_TIME_NONE;
          guint64 base=gst_element_get_base_time(sink[k]);
          GstClock *actual=gst_element_get_clock(sink[k]);
          gboolean same=actual==clock;
          if(actual)gst_object_unref(actual);
          Pair early={0};Interval mapped={0};
          guint64 media=GST_CLOCK_TIME_NONE;
          if(same&&GST_CLOCK_TIME_IS_VALID(base)&&base&&GST_CLOCK_TIME_IS_VALID(run)&&run<GST_CLOCK_TIME_NONE-base)
            media=base+run;
          gboolean captured=GST_CLOCK_TIME_IS_VALID(media)&&capture(clock,&early);
          if(captured&&early.before>=media)max_early_lag[k]=MAX(max_early_lag[k],early.before-media);
          if(captured&&media<=early.before&&early.after-media<=GST_SECOND&&project(&early,media,&mapped)){
            guint j=selected[k];
            LoadedRow *r=&rows[k][j];
            r->early=early;r->mapped=mapped;r->media=media;r->base=base;
            r->ssrc=gst_rtp_buffer_get_ssrc(&rtp);r->tick=gst_rtp_buffer_get_timestamp(&rtp);r->seq=gst_rtp_buffer_get_seq(&rtp);
            r->due=early.after+(guint64)waits[j]*GST_MSECOND;
            if(j&&r->ssrc==rows[k][j-1].ssrc&&r->tick==rows[k][j-1].tick){
              skipped[k]++;
            }else selected[k]++;
          }else skipped[k]++;
        }
      }
      gst_rtp_buffer_unmap(&rtp);gst_sample_unref(s);
      }
      max_burst[k]=MAX(max_burst[k],burst);
    }
    guint64 now=gst_clock_get_time(clock);
    for(guint k=0;k<3;k++)for(guint j=0;j<selected[k];j++){
      LoadedRow *r=&rows[k][j];
      if(r->done||now<r->due)continue;
      Pair late={0};Interval mapped={0};
      GstClock *actual=gst_element_get_clock(sink[k]);
      gboolean same=actual==clock&&gst_element_get_base_time(sink[k])==r->base;
      if(actual)gst_object_unref(actual);
      gboolean mapped_ok=same&&capture(clock,&late)&&stable_pair(&r->early,&late)&&project(&late,r->media,&mapped);
      guint64 lag=late.before>=r->media?late.before-r->media:0;
      guint64 worst=mapped_ok?MAX(dist(r->mapped.lo,mapped.hi),dist(r->mapped.hi,mapped.lo)):G_MAXUINT64;
      gboolean pass=mapped_ok&&lag>GST_SECOND&&worst<=500000;
      g_print("C545D_LOADED_CLOCK_ROW,track=%u,case=%u,ssrc=%u,tick=%u,seq=%u,media_ns=%llu,lag_ns=%llu,worst_ns=%llu,pass=%u,publication=0\n",
        k,j,r->ssrc,r->tick,(guint)r->seq,(unsigned long long)r->media,(unsigned long long)lag,(unsigned long long)worst,pass?1u:0u);
      r->done=TRUE;accepted+=pass?1u:0u;
    }
    if(eos&&gst_app_sink_is_eos(GST_APP_SINK(sink[0]))&&gst_app_sink_is_eos(GST_APP_SINK(sink[1]))&&gst_app_sink_is_eos(GST_APP_SINK(sink[2]))){
      ok=accepted==12&&seen[0]==150&&seen[1]==150&&seen[2]==250;
      break;
    }
    if(!progress)g_usleep(1000);
  }
done:
  if(msg){if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR){GError *e=NULL;gchar *debug=NULL;gst_message_parse_error(msg,&e,&debug);g_printerr("LOADED_CLOCK_BUS %s\n",e?e->message:"unknown");if(e)g_error_free(e);g_free(debug);}gst_message_unref(msg);}
  if(p&&gst_element_set_state(p,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)ok=FALSE;
  for(guint k=0;k<3;k++){
    g_print("C545D_LOADED_CLOCK_CENSUS,track=%u,seen=%u,selected=%u,skipped=%u,publication=0\n",k,seen[k],selected[k],skipped[k]);
    g_print("C545D_LOADED_CLOCK_DRAIN,track=%u,packets=%u,max_burst=%u,max_early_lag_ns=%llu,publication=0\n",
      k,packets[k],max_burst[k],(unsigned long long)max_early_lag[k]);
    if(sink[k])gst_object_unref(sink[k]);
  }
  if(bus)gst_object_unref(bus);if(p)gst_object_unref(p);if(err)g_error_free(err);
  g_print("C545D_LOADED_CLOCK_DONE,accepted=%u,expected=12,eos=%u,pass=%u,network=0,publication=0\n",accepted,eos?1u:0u,ok?1u:0u);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted")||
     g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);
  GstClock *clock=gst_system_clock_obtain();
  GstClockType type=GST_CLOCK_TYPE_REALTIME;
  g_object_get(clock,"clock-type",&type,NULL);
  GstClock *master=gst_clock_get_master(clock);
  gboolean qualified=type==GST_CLOCK_TYPE_MONOTONIC&&!master;
  if(master)gst_object_unref(master);
  const guint waits[]={1200,1500,1900,2500};
  guint accepted=0;
  for(guint j=0;qualified&&j<2;j++)for(guint k=0;k<4;k++){
    Pair a={0},b={0};Interval x={0},y={0};
    gboolean early=capture(clock,&a);
    g_usleep((gulong)waits[k]*1000);
    gboolean late=capture(clock,&b);
    guint64 lag=b.before>=a.before?b.before-a.before:0;
    gboolean stable=a.ci==b.ci&&a.ce==b.ce&&a.cn==b.cn&&a.cd==b.cd;
    gboolean mapped=early&&late&&stable&&project(&a,a.before,&x)&&project(&b,a.before,&y);
    guint64 worst=mapped?MAX(dist(x.lo,y.hi),dist(x.hi,y.lo)):G_MAXUINT64;
    gboolean ok=mapped&&lag>GST_SECOND&&worst<=500000;
    g_print("C545D_GST_CLOCK_PROJECTION,round=%u,case=%u,lag_ns=%llu,early_bracket_ns=%llu,late_bracket_ns=%llu,calibration_stable=%u,worst_ns=%llu,pass=%u,publication=0\n",
      j,k,(unsigned long long)lag,(unsigned long long)(a.after>=a.before?a.after-a.before:G_MAXUINT64),
      (unsigned long long)(b.after>=b.before?b.after-b.before:G_MAXUINT64),stable?1u:0u,(unsigned long long)worst,ok?1u:0u);
    accepted+=ok?1u:0u;
  }
  gboolean load_ok=accepted==8&&loaded(clock);
  gst_object_unref(clock);gst_deinit();
  g_print("C545D_GST_CLOCK_PROJECTION_DONE,accepted=%u,expected=8,bound_ns=500000,rtsp=0,publication=0\n",accepted);
  return accepted==8&&load_ok?0:1;
}
