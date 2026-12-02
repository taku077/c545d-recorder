/* CI-only compressed AU hold/replay, no RTSP or timestamp repair.
 * Two independently encoded synthetic tracks. Same decoder remains alive
 * across a mid-GOP pause; compare visible decoded planes and PTS with
 * uninterrupted feed of identical AUs. No production memory guarantee. */
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <string.h>
#include "c545d_bounded_appsrc_ci.h"
#include "c545d_reference_retime_model_ci.h"
#include "c545d_incremental_cadence_ci.h"
#define N 400u
#define TRACKS 3u
static guint count(guint k){return k==2?200u:120u;}
static guint prefix(guint k){return k==2?75u:45u;}
#define LIMIT (32u*1024u*1024u)
typedef struct {GstBuffer *b[N];GstCaps *caps;guint n;guint64 charge;} Input;
typedef struct {GMutex lock;RtClock clock;gboolean full;guint64 ref[TRACKS][N];gboolean inferred[TRACKS][N];GstAppSrc *out[TRACKS];FeedCensus queue[TRACKS];gint64 out_deadline;gint cancel;} PrivateRetime;
typedef struct {PrivateRetime *retime;CadenceCursor cadence;guint cadence_start;GMutex lock;GCond cond;guint n,track;gboolean bad,start_edge_verified,input_mark_seen;guint64 pts[N],duration[N],ref_lo[N],ref_hi[N];guint ref_count[N];guint64 mapped[N];guint mapped_count;guint64 last_slot;gchar digest[N][65];} Output;
/* A NULL slot means its owning reference has already been retired.
 * Keep the original row index for the finite independent comparison. */
static void input_clear(Input *x){
  for(guint i=0;i<x->n;i++)if(x->b[i]){
    gst_buffer_unref(x->b[i]);x->b[i]=NULL;
  }
  if(x->caps){gst_caps_unref(x->caps);x->caps=NULL;}
  x->n=0;x->charge=0;
}
static gboolean input_retire(Input *x,guint i,guint *rows,guint64 *bytes){
  if(i>=x->n||!x->b[i])return FALSE;
  guint64 size=gst_buffer_get_size(x->b[i]);
  if(!size||size>G_MAXUINT64-*bytes)return FALSE;
  GstBuffer *b=x->b[i];x->b[i]=NULL;
  *bytes+=size;(*rows)++;
  gst_buffer_unref(b);
  return TRUE;
}
/* Single-threaded, unpooled ownership fixture. A copied GstBuffer may
 * retain the same GstMemory after the original buffer has been freed. */
static void retire_gone(gpointer data,GstMiniObject *obj){
  (void)obj;(*(guint *)data)++;
}
static gboolean input_retire_selftest(void){
  Input x={0};GstBuffer *extra=NULL,*shared=NULL;
  guint rows=0,gone0=0,gone1=0,gone2=0,mem_gone=0;
  guint64 bytes=0;gboolean ok=FALSE;
  x.n=3;x.charge=48;
  x.b[0]=gst_buffer_new_allocate(NULL,32,NULL);
  x.b[1]=gst_buffer_new_allocate(NULL,16,NULL);
  x.b[2]=gst_buffer_new();
  if(!x.b[0]||!x.b[1]||!x.b[2])goto done;
  GstMemory *mem=gst_buffer_peek_memory(x.b[0],0);
  if(!mem)goto done;
  gst_mini_object_weak_ref(GST_MINI_OBJECT(x.b[0]),retire_gone,&gone0);
  gst_mini_object_weak_ref(GST_MINI_OBJECT(x.b[1]),retire_gone,&gone1);
  gst_mini_object_weak_ref(GST_MINI_OBJECT(x.b[2]),retire_gone,&gone2);
  gst_mini_object_weak_ref(GST_MINI_OBJECT(mem),retire_gone,&mem_gone);
  extra=gst_buffer_ref(x.b[0]);shared=gst_buffer_copy(x.b[0]);
  if(!shared||gst_buffer_peek_memory(shared,0)!=mem)goto done;
  if(input_retire(&x,3,&rows,&bytes)||rows||bytes)goto done;
  if(!input_retire(&x,0,&rows,&bytes)||x.b[0]||rows!=1||bytes!=32||gone0||mem_gone)goto done;
  if(input_retire(&x,0,&rows,&bytes)||rows!=1||bytes!=32)goto done;
  gst_buffer_unref(extra);extra=NULL;
  if(gone0!=1||mem_gone)goto done;
  gst_buffer_unref(shared);shared=NULL;
  if(mem_gone!=1)goto done;
  bytes=G_MAXUINT64-15;
  if(input_retire(&x,1,&rows,&bytes)||!x.b[1]||gone1||rows!=1||bytes!=G_MAXUINT64-15)goto done;
  bytes=32;
  if(!input_retire(&x,1,&rows,&bytes)||x.b[1]||rows!=2||bytes!=48||gone1!=1)goto done;
  if(input_retire(&x,2,&rows,&bytes)||!x.b[2]||gone2||rows!=2||bytes!=48)goto done;
  input_clear(&x);input_clear(&x);
  if(gone0!=1||gone1!=1||gone2!=1||mem_gone!=1||x.n||x.charge||x.caps||x.b[0]||x.b[1]||x.b[2])goto done;
  ok=TRUE;
  g_print("C545D_RETIRE_LIFETIME_SELFTEST_PASS,accepted=2,rejected=4,buffer_finalized=3,memory_finalized=1,shared_delay=1,cleanup_twice=1,publication=0\n");
done:
  if(extra)gst_buffer_unref(extra);
  if(shared)gst_buffer_unref(shared);
  input_clear(&x);
  return ok;
}
static GstFlowReturn receive(GstAppSink *sink,gpointer data){
  Output *o=data;GstSample *s=gst_app_sink_pull_sample(sink);
  if(!s)return GST_FLOW_ERROR;
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);
  gboolean ok=b&&caps&&GST_BUFFER_PTS_IS_VALID(b)&&GST_BUFFER_DURATION_IS_VALID(b);
  guint barcode=G_MAXUINT,mark_sample=G_MAXUINT;
  GChecksum *hash=g_checksum_new(G_CHECKSUM_SHA256);
  if(ok&&o->track==2){
    GstMapInfo m=GST_MAP_INFO_INIT;
    ok=gst_buffer_map(b,&m,GST_MAP_READ);
    if(ok){
      ok=m.size==640&&GST_BUFFER_DURATION(b)==40*GST_MSECOND;
      if(ok){
        g_checksum_update(hash,m.data,m.size);
        for(guint i=0;i<320;i++){
          gint16 v=(gint16)GST_READ_UINT16_LE(m.data+2*i);
          if(v>5000||v< -5000){mark_sample=i;break;}
        }
      }
      gst_buffer_unmap(b,&m);
    }
  }else if(ok){
    GstVideoInfo vi;GstVideoFrame f={0};
    ok=gst_video_info_from_caps(&vi,caps)&&GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&
      GST_VIDEO_INFO_WIDTH(&vi)==1280&&GST_VIDEO_INFO_HEIGHT(&vi)==720&&gst_video_frame_map(&f,&vi,b,GST_MAP_READ);
    if(ok){
      for(guint k=0;k<3;k++){
        guint width=k?640:1280,height=k?360:720;
        const guint8 *pixels=GST_VIDEO_FRAME_COMP_DATA(&f,k);
        gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&f,k);
        if(stride<(gint)width){ok=FALSE;break;}
        for(guint y=0;y<height;y++)g_checksum_update(hash,pixels+(gsize)y*stride,width);
      }
      /* Decode synthetic fixture's actual pixel identity before encoding.
       * Do not infer identity from row number. */
      const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&f,0);
      gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&f,0);
      if(ok&&stride>=1280){
        guint id=0;gboolean valid=TRUE;
        for(guint bit=0;bit<12;bit++){
          guint x=(bit+2)*1280/16,yy=3*720/32,sum=0;
          for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)
            sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
          guint v=sum>=25*180?1:sum<=25*70?0:2;
          if(v==2||(bit==0&&v!=1)||(bit==11&&v!=0)){valid=FALSE;break;}
          if(bit>0&&bit<11&&v==1)id|=1u<<(bit-1);
        }
        if(valid&&id>=o->track*512&&id<o->track*512+512)barcode=id-o->track*512;
      }
      gst_video_frame_unmap(&f);
    }
  }
  guint refs=0;guint64 lo=GST_CLOCK_TIME_NONE,hi=0;gpointer it=NULL;GstMeta *m;
  if(ok)while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
    if(v->reference&&gst_caps_get_size(v->reference)==1&&gst_structure_has_name(gst_caps_get_structure(v->reference,0),"timestamp/x-ntp")){
      refs++;lo=MIN(lo,v->timestamp);hi=MAX(hi,v->timestamp);
    }
  }
  g_mutex_lock(&o->lock);
  CadenceCursor cadence_next_state=o->cadence;
  gboolean cadence_commit=FALSE;
  if(ok&&o->cadence_start&&o->n>=o->cadence_start-1){
    guint64 d=GST_BUFFER_DURATION(b);
    if(o->n==o->cadence_start-1){
      ok=refs==1&&lo==hi&&cadence_seed(&cadence_next_state,o->cadence_start,lo,d);
    }else{
      ok=cadence_next(&cadence_next_state,o->n,refs,lo,hi,d);
    }
    cadence_commit=ok;
    if(!ok)g_printerr("C545D_DECODE_CADENCE_REJECT,track=%u,row=%u,refs=%u,publication=0\n",o->track,o->n,refs);
  }
  if(ok&&o->retime&&(o->retime->full||o->n>=prefix(o->track))&&o->n<count(o->track)){
    PrivateRetime *rt=o->retime;
    GstBuffer *copy=NULL;
    const GstSegment *seg=gst_sample_get_segment(s);
    guint64 old=GST_BUFFER_PTS(b),expected=GST_CLOCK_TIME_NONE;
    g_mutex_lock(&rt->lock);
    RtResult rc=RT_OK;
    guint64 reference=lo;
    if(rt->full){
      guint k=o->track,i=o->n;
      /* Startup inference is fixed once. Subsequent observed reference
       * is admitted from the actual decoded buffer, not a future table.
       * The finite baseline oracle remains separate and compares all rows. */
      gboolean suffix=o->cadence_start&&i>=o->cadence_start;
      if(suffix){
        if(!cadence_commit||refs!=1||lo!=hi||rt->ref[k][i]||rt->inferred[k][i])rc=RT_DOMAIN;
        reference=lo;
      }else reference=rt->ref[k][i];
      gboolean inferred=!suffix&&rt->inferred[k][i];
      guint64 pts;
      RtClock next=rt->clock;
      if(rc!=RT_OK||(inferred?refs!=0:(refs!=1||lo!=hi||lo!=reference))||
         GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||
         (i&&GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT))||
         (GST_BUFFER_DTS_IS_VALID(b)&&GST_BUFFER_DTS(b)!=old))rc=RT_DOMAIN;
      else rc=rt_map(&next,k,1,seg,old,reference,FALSE,&pts);
      if(rc==RT_OK){
        copy=gst_buffer_copy(b);
        if(!copy)rc=RT_BUFFER;
        else{
          GST_BUFFER_PTS(copy)=pts;
          if(GST_BUFFER_DTS_IS_VALID(copy))GST_BUFFER_DTS(copy)=pts;
          rt->clock=next;
        }
      }
    }else rc=rt_buffer(&rt->clock,o->track,1,seg,b,&copy);
    if(rc==RT_OK&&copy){
      guint64 mapped=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(copy));
      ok=rt_translate(rt->clock.run_anchor,rt->clock.ref_anchor,reference,&expected)&&
        mapped==expected&&GST_BUFFER_PTS(b)==old&&
        GST_BUFFER_DURATION(copy)==GST_BUFFER_DURATION(b)&&GST_BUFFER_FLAGS(copy)==GST_BUFFER_FLAGS(b)&&
        GST_BUFFER_OFFSET(copy)==GST_BUFFER_OFFSET(b)&&GST_BUFFER_OFFSET_END(copy)==GST_BUFFER_OFFSET_END(b)&&
        gst_buffer_get_size(copy)==gst_buffer_get_size(b)&&gst_buffer_n_memory(copy)==gst_buffer_n_memory(b);
      for(guint j=0;ok&&j<gst_buffer_n_memory(b);j++)
        ok=gst_buffer_peek_memory(copy,j)==gst_buffer_peek_memory(b,j);
      if(ok){
        o->mapped[o->n]=mapped;o->mapped_count++;
      }
    }else ok=FALSE;
    g_mutex_unlock(&rt->lock);
    /* Only private full-epoch trial, never the live prefix/suffix path.
     * The destination appsrc has a fresh TIME segment starting at zero.
     * Do not wait for its queue while holding the shared clock mutex. */
    if(ok&&copy&&rt->out[o->track]){
      GST_BUFFER_PTS(copy)=expected;
      GST_BUFFER_DTS(copy)=GST_CLOCK_TIME_NONE;
      /* For the isolated fixed 15fps output, quantize both cameras onto
       * ONE absolute grid, not independent videorate startup phases.
       * Refuse collisions/gaps instead of silently dropping/duplicating.
       * Keep the underlying 500us reference oracle unchanged. */
      if(o->track<2){
        guint64 slot=gst_util_uint64_scale_round(expected,15,GST_SECOND);
        guint64 grid=gst_util_uint64_scale(slot,GST_SECOND,15);
        guint64 next=gst_util_uint64_scale(slot+1,GST_SECOND,15);
        if(barcode==G_MAXUINT||slot>10000||(o->n&&slot!=o->last_slot+1)||
           rt_distance(grid,expected)>33333334u){
          g_printerr("PRIVATE_GRID_REJECT track=%u row=%u id=%u slot=%" G_GUINT64_FORMAT "\n",o->track,o->n,barcode,slot);
          ok=FALSE;
        }else{
          o->last_slot=slot;
          GST_BUFFER_PTS(copy)=grid;GST_BUFFER_DURATION(copy)=next-grid;
          g_print("C545D_PRIVATE_GRID_INPUT,track=%u,row=%u,id=%u,mapped_ns=%" G_GUINT64_FORMAT ",slot=%" G_GUINT64_FORMAT ",grid_ns=%" G_GUINT64_FORMAT "\n",
            o->track,o->n,barcode,expected,slot,grid);
        }
      }
      if(ok&&o->track==2&&!o->input_mark_seen&&mark_sample!=G_MAXUINT){
        o->input_mark_seen=TRUE;
        g_print("C545D_PRIVATE_INPUT_AUDIO_MARK,row=%u,sample=%u,pts_ns=%" G_GUINT64_FORMAT "\n",
          o->n,mark_sample,expected+gst_util_uint64_scale(mark_sample,GST_SECOND,8000));
      }
      FeedResult feed=ok?bounded_feed_census(rt->out[o->track],copy,
        MIN(rt->out_deadline,g_get_monotonic_time()+5*G_TIME_SPAN_SECOND),&rt->cancel,&rt->queue[o->track]):FEED_CONFIG;
      if(feed!=FEED_OK){
        g_printerr("PRIVATE_MP4_FEED_FAIL track=%u row=%u reason=%u\n",o->track,o->n,(guint)feed);
        ok=FALSE;
      }
    }
    if(copy)gst_buffer_unref(copy);
    if(!ok)g_printerr("PRIVATE_RETIME_REJECT track=%u row=%u reason=%u\n",o->track,o->n,(guint)rc);
  }
  if(ok&&o->n<count(o->track)){
    o->ref_count[o->n]=refs;o->ref_lo[o->n]=lo;o->ref_hi[o->n]=hi;
    o->pts[o->n]=GST_BUFFER_PTS(b);o->duration[o->n]=GST_BUFFER_DURATION(b);
    g_strlcpy(o->digest[o->n],g_checksum_get_string(hash),65);
    if(cadence_commit)o->cadence=cadence_next_state;
    o->n++;
  }else{ok=FALSE;o->bad=TRUE;}
  g_cond_broadcast(&o->cond);g_mutex_unlock(&o->lock);
  g_checksum_free(hash);gst_sample_unref(s);return ok?GST_FLOW_OK:GST_FLOW_ERROR;
}
typedef struct {GstElement *p,*src,*sink;GstBus *bus;} Graph;
static void close_graph(Graph *g){
  if(g->p)gst_element_set_state(g->p,GST_STATE_NULL);
  if(g->bus)gst_object_unref(g->bus);
  if(g->src)gst_object_unref(g->src);
  if(g->sink)gst_object_unref(g->sink);
  if(g->p)gst_object_unref(g->p);
}
static gboolean open_graph(Graph *g,Input *x,Output *o){
  const gchar *desc=o->track==2?
    "appsrc name=a format=time is-live=false block=false max-bytes=8388608 ! alawdec ! audio/x-raw,format=S16LE,rate=8000,channels=1 ! appsink name=s sync=false emit-signals=true":
    "appsrc name=a format=time is-live=false block=false max-bytes=8388608 ! h264parse ! avdec_h264 max-threads=2 ! video/x-raw,format=I420 ! appsink name=s sync=false emit-signals=true";
  GError *err=NULL;g->p=gst_parse_launch(desc,&err);
  if(err){g_printerr("GRAPH_PARSE %s\n",err->message);g_error_free(err);return FALSE;}
  if(!g->p)return FALSE;
  g->src=gst_bin_get_by_name(GST_BIN(g->p),"a");g->sink=gst_bin_get_by_name(GST_BIN(g->p),"s");
  if(!g->src||!g->sink)return FALSE;
  g->bus=gst_element_get_bus(g->p);
  gst_app_src_set_caps(GST_APP_SRC(g->src),x->caps);
  g_signal_connect(g->sink,"new-sample",G_CALLBACK(receive),o);
  return gst_element_set_state(g->p,GST_STATE_PLAYING)!=GST_STATE_CHANGE_FAILURE;
}
/* Feed each track in timestamp order; common barrier before 3s suffix.
 * Actual wall pause >=5s, all graphs stay alive. Captured input is already
 * in memory; this tests pause/resume, not live capture or a deadline cap. */
static gboolean decode_all(Input x[TRACKS],Output o[TRACKS],gboolean pause){
  Graph g[TRACKS]={0};guint cursor[TRACKS]={0};gboolean ok=FALSE;
  for(guint k=0;k<TRACKS;k++)if(!open_graph(&g[k],&x[k],&o[k]))goto done;
  guint phases=pause?2:1;
  for(guint phase=0;phase<phases;phase++){
    while(TRUE){
      guint k=TRACKS;guint64 earliest=GST_CLOCK_TIME_NONE;
      for(guint j=0;j<TRACKS;j++){
        guint end=pause&&phase==0?prefix(j):count(j);
        if(cursor[j]<end&&GST_BUFFER_PTS(x[j].b[cursor[j]])<earliest){
          k=j;earliest=GST_BUFFER_PTS(x[j].b[cursor[j]]);
        }
      }
      if(k==TRACKS)break;
      if(bounded_feed(GST_APP_SRC(g[k].src),x[k].b[cursor[k]++],g_get_monotonic_time()+2*G_TIME_SPAN_SECOND,NULL)!=FEED_OK)goto done;
    }
    if(pause&&phase==0){
      gint64 deadline=g_get_monotonic_time()+10*G_TIME_SPAN_SECOND;
      for(guint k=0;k<TRACKS;k++){
        guint need=prefix(k)-(k==2?0:8);
        g_mutex_lock(&o[k].lock);
        while(!o[k].bad&&o[k].n<need&&g_cond_wait_until(&o[k].cond,&o[k].lock,deadline)){}
        gboolean ready=!o[k].bad&&o[k].n>=need;
        g_mutex_unlock(&o[k].lock);
        if(!ready){g_printerr("PREFIX_TIMEOUT track=%u\n",k);goto done;}
      }
      gint64 start=g_get_monotonic_time();
      g_usleep(5*G_USEC_PER_SEC);
      gint64 elapsed=g_get_monotonic_time()-start;
      if(elapsed<5*G_USEC_PER_SEC)goto done;
      g_print("C545D_AV_HOLD_PAUSE,elapsed_us=%" G_GINT64_FORMAT ",tracks=3\n",elapsed);
    }
  }
  for(guint k=0;k<TRACKS;k++)if(gst_app_src_end_of_stream(GST_APP_SRC(g[k].src))!=GST_FLOW_OK)goto done;
  for(guint k=0;k<TRACKS;k++){
    GstMessage *m=gst_bus_timed_pop_filtered(g[k].bus,30*GST_SECOND,GST_MESSAGE_EOS|GST_MESSAGE_ERROR);
    gboolean good=m&&GST_MESSAGE_TYPE(m)==GST_MESSAGE_EOS;
    if(m)gst_message_unref(m);
    if(!good||o[k].bad||o[k].n!=count(k)){g_printerr("DECODE_FAIL track=%u rows=%u\n",k,o[k].n);goto done;}
  }
  ok=TRUE;
done:
  for(guint k=0;k<TRACKS;k++)close_graph(&g[k]);
  return ok;
}
