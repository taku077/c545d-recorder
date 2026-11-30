/* Actual isolated RTSP/RTCP negotiation and decoded-sample observation.
 * Output graph is constructed but not played: no claim of recording/sync.
 * Fixed sample limits and deadline; no raw camera data or payload logging. */
#include "c545d_native_graph_v2_ci.h"
#include "c545d_reference_normalize_ci.h"
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <stdio.h>
/* Finite CI only: numeric RTP/decoded continuity census, never a production
 * identity assertion. Exact marker PTS join, no nearest-time matching. */
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/video/video.h>
#define TRACE_CAP 16384u
typedef struct {guint64 pts;guint32 stamp,ssrc;guint16 seq;gboolean marker;} Packet;
typedef struct {GMutex lock;Packet rows[TRACE_CAP];guint n,bad,overflow;GstPad *pad;gulong token;} Trace;
typedef struct {guint64 pts,dur;guint id;gboolean valid;} Decoded;
static void trace_record(Trace *t,GstBuffer *b){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  gboolean good=b&&gst_rtp_buffer_map(b,GST_MAP_READ,&r);
  Packet p={0};
  if(good){p.pts=GST_BUFFER_PTS(b);p.stamp=gst_rtp_buffer_get_timestamp(&r);p.ssrc=gst_rtp_buffer_get_ssrc(&r);
    p.seq=gst_rtp_buffer_get_seq(&r);p.marker=gst_rtp_buffer_get_marker(&r);gst_rtp_buffer_unmap(&r);}
  g_mutex_lock(&t->lock);
  if(!good)t->bad++;else if(t->n==TRACE_CAP)t->overflow++;else t->rows[t->n++]=p;
  g_mutex_unlock(&t->lock);
}
static GstPadProbeReturn trace_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Trace *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)trace_record(t,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)trace_record(t,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean attach(Trace *t,GstElement *in,const gchar *name){
  GstElement *e=gst_bin_get_by_name(GST_BIN(in),name);if(!e)return FALSE;
  t->pad=gst_element_get_static_pad(e,"sink");gst_object_unref(e);if(!t->pad)return FALSE;
  t->token=gst_pad_add_probe(t->pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,trace_probe,t,NULL);
  return t->token!=0;
}
static gboolean barcode(GstSample *s,guint k,guint *id){
  GstVideoInfo vi;GstVideoFrame vf={0};GstBuffer *b=gst_sample_get_buffer(s);
  if(!gst_video_info_from_caps(&vi,gst_sample_get_caps(s))||GST_VIDEO_INFO_FORMAT(&vi)!=GST_VIDEO_FORMAT_I420||
     GST_VIDEO_INFO_WIDTH(&vi)!=1280||GST_VIDEO_INFO_HEIGHT(&vi)!=720||!gst_video_frame_map(&vf,&vi,b,GST_MAP_READ))return FALSE;
  const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
  guint v_id=0;gboolean ok=stride>=1280;
  for(guint bit=0;ok&&bit<12;bit++){
    guint x=(bit+2)*1280/16,yy=3*720/32,sum=0;
    for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
    guint v=sum>=25*180?1:sum<=25*70?0:2;
    if(v==2||(bit==0&&v!=1)||(bit==11&&v!=0))ok=FALSE;
    if(bit>0&&bit<11&&v==1)v_id|=1u<<(bit-1);
  }
  gst_video_frame_unmap(&vf);
  if(!ok||v_id<k*512||v_id>=k*512+330)return FALSE;*id=v_id;return TRUE;
}
static guint marker_join(const Trace *t,guint64 pts,guint *index){
  guint n=0;*index=0;
  for(guint i=0;i<t->n;i++)if(t->rows[i].marker&&t->rows[i].pts==pts){*index=i;n++;}
  return n;
}
static void report(const Trace *t,const Decoded *d,guint n,guint k){
  guint gaps=0,good=0,unresolved=0,other=0,unique=0,missing_id=0,nonconsecutive=0;
  guint64 worst=0;
  for(guint i=0;i<n;i++){
    guint x=0,y=0;guint joins=marker_join(t,d[i].pts,&y);
    unique+=joins==1;missing_id+=!d[i].valid;
    if(!i)continue;
    gboolean id_ok=d[i-1].valid&&d[i].valid&&d[i].id==d[i-1].id+1;
    if(!id_ok)nonconsecutive++;
    guint64 delta=d[i].pts>d[i-1].pts?d[i].pts-d[i-1].pts:0;
    guint64 err=rt_distance(delta,d[i-1].dur);
    if(err<=5*GST_MSECOND)continue;
    gaps++;worst=MAX(worst,err);
    if(joins!=1||marker_join(t,d[i-1].pts,&x)!=1||x>=y||t->overflow||t->bad){unresolved++;continue;}
    guint breaks=0,markers=0;gboolean same=TRUE;
    for(guint j=x+1;j<=y;j++){
      if((guint16)(t->rows[j].seq-t->rows[j-1].seq)!=1)breaks++;
      if(t->rows[j].ssrc!=t->rows[x].ssrc)same=FALSE;
      markers+=t->rows[j].marker?1u:0u;
    }
    guint32 ticks=t->rows[y].stamp-t->rows[x].stamp;
    gboolean continuous=id_ok&&same&&!breaks&&markers==1&&ticks==6000;
    if(continuous)good++;else other++;
    printf("C545D_START_GAP_PAIR,track=%u,index=%u,error_ns=%llu,id_contiguous=%u,ticks=%u,seq_breaks=%u,markers=%u,ssrc_same=%u,continuous=%u\n",
      k,i,(unsigned long long)err,id_ok?1u:0u,ticks,breaks,markers,same?1u:0u,continuous?1u:0u);
  }
  printf("C545D_START_GAP_SUMMARY,track=%u,decoded=%u,packets=%u,overflow=%u,bad=%u,unique=%u,id_missing=%u,id_nonconsecutive=%u,gaps=%u,continuous=%u,other=%u,unresolved=%u,worst_ns=%llu\n",
    k,n,t->n,t->overflow,t->bad,unique,missing_id,nonconsecutive,gaps,good,other,unresolved,(unsigned long long)worst);
}

/* Observe parsed Annex-B access units without retaining image payload.
 * Bounded finite census. Exact PTS only; not proof of decoder content identity. */
#define AU_CAP 1024u
typedef struct {guint64 pts;gboolean vcl,bad;} AuRow;
typedef struct {AuRow rows[AU_CAP];guint n,overflow,invalid;GstPad *pad;gulong token;} AuTrace;
static void au_record(AuTrace *a,GstBuffer *b){
  if(a->n==AU_CAP){a->overflow++;return;}
  AuRow row={GST_CLOCK_TIME_NONE,FALSE,TRUE};
  GstMapInfo m;
  if(b&&gst_buffer_map(b,&m,GST_MAP_READ)){
    row.pts=GST_BUFFER_PTS(b);
    row.bad=!GST_CLOCK_TIME_IS_VALID(row.pts)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP);
    /* Only the configured byte-stream/AU parser; inspect NAL headers. */
    for(gsize i=0;i+3<m.size;i++){
      if(m.data[i]==0&&m.data[i+1]==0&&m.data[i+2]==1){
        guint typ=m.data[i+3]&31u;
        if(typ>=1&&typ<=5)row.vcl=TRUE;
      }
    }
    gst_buffer_unmap(b,&m);
  }
  if(row.bad)a->invalid++;
  a->rows[a->n++]=row;
}
static GstPadProbeReturn au_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;AuTrace *a=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)au_record(a,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)au_record(a,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean au_attach(AuTrace *a,GstElement *in,const gchar *name){
  GstElement *e=gst_bin_get_by_name(GST_BIN(in),name);if(!e)return FALSE;
  a->pad=gst_element_get_static_pad(e,"src");gst_object_unref(e);if(!a->pad)return FALSE;
  a->token=gst_pad_add_probe(a->pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,au_probe,a,NULL);
  return a->token!=0;
}
static guint au_join(const AuTrace *a,guint64 pts,guint *idx){
  guint n=0;*idx=0;
  for(guint i=0;i<a->n;i++)if(a->rows[i].vcl&&a->rows[i].pts==pts&&!a->rows[i].bad){n++;*idx=i;}
  return n;
}
static void au_report(const Trace *t,const AuTrace *a,const Decoded *d,guint n,guint k){
  guint unique=0,gaps=0,chain=0,unresolved=0,oracle=0,oracle_disagree=0;
  for(guint i=0;i<n;i++){
    guint y=0,v=0;guint join=marker_join(t,d[i].pts,&y),aj=au_join(a,d[i].pts,&v);
    if(join==1&&aj==1)unique++;
    if(!i)continue;
    guint64 delta=d[i].pts>d[i-1].pts?d[i].pts-d[i-1].pts:0;
    if(rt_distance(delta,d[i-1].dur)<=5*GST_MSECOND)continue;
    gaps++;
    gboolean truth=d[i-1].valid&&d[i].valid&&d[i].id==d[i-1].id+1;
    oracle+=truth?1u:0u;
    guint x=0,u=0;
    gboolean proven=join==1&&aj==1&&marker_join(t,d[i-1].pts,&x)==1&&au_join(a,d[i-1].pts,&u)==1&&
      x<y&&u<v&&!t->bad&&!t->overflow&&!a->overflow;
    guint markers=0,vcls=0;
    if(proven){
      for(guint j=x+1;j<=y;j++){
        if((guint16)(t->rows[j].seq-t->rows[j-1].seq)!=1||
           t->rows[j].ssrc!=t->rows[x].ssrc||t->rows[j].stamp!=t->rows[y].stamp)proven=FALSE;
        markers+=t->rows[j].marker?1u:0u;
      }
      for(guint j=u+1;j<=v;j++){
        if(a->rows[j].bad)proven=FALSE;
        vcls+=a->rows[j].vcl?1u:0u;
      }
      proven=proven&&markers==1&&vcls==1&&(guint32)(t->rows[y].stamp-t->rows[x].stamp)==6000&&d[i].pts>d[i-1].pts;
    }
    if(proven){chain++;if(!truth)oracle_disagree++;}else unresolved++;
  }
  printf("C545D_NATIVE_AU_CHAIN,track=%u,decoded=%u,au_rows=%u,au_invalid=%u,au_overflow=%u,unique=%u,gaps=%u,chain=%u,unresolved=%u,oracle=%u,oracle_disagree=%u\n",
    k,n,a->n,a->invalid,a->overflow,unique,gaps,chain,unresolved,oracle,oracle_disagree);
}

typedef struct {
  guint count,missing,duplicate,conflict,bad,rate,prefix,post,anchored;
  guint64 first,last,ref_first,ref_last;
  GstCaps *caps;
} Audit;
static gboolean accept(Audit *a,GstSample *s,guint k){
  GstBuffer *b=gst_sample_get_buffer(s);GstCaps *caps=gst_sample_get_caps(s);
  const GstSegment *seg=gst_sample_get_segment(s);
  gint w=0,h=0,rate=0,ch=0;
  if(!b||!caps||!gst_caps_is_fixed(caps)||gst_caps_get_size(caps)!=1||!seg||
     seg->format!=GST_FORMAT_TIME||seg->rate!=1.0||seg->applied_rate!=1.0)return FALSE;
  const GstStructure *st=gst_caps_get_structure(caps,0);
  if(k<2){
    if(!gst_structure_has_name(st,"video/x-raw")||
       g_strcmp0(gst_structure_get_string(st,"format"),"I420")||
       !gst_structure_get_int(st,"width",&w)||!gst_structure_get_int(st,"height",&h)||
       w!=1280||h!=720||gst_buffer_get_size(b)<1280*720*3/2)return FALSE;
  }else{
    if(!gst_structure_has_name(st,"audio/x-raw")||
       g_strcmp0(gst_structure_get_string(st,"format"),"S16LE")||
       g_strcmp0(gst_structure_get_string(st,"layout"),"interleaved")||
       !gst_structure_get_int(st,"rate",&rate)||!gst_structure_get_int(st,"channels",&ch)||
       rate!=8000||ch!=1||gst_buffer_get_size(b)!=640)return FALSE;
    a->rate=(guint)rate;
  }
  if(a->caps&&!gst_caps_is_equal(a->caps,caps))return FALSE;
  if(!a->caps)a->caps=gst_caps_ref(caps);
  guint64 pts=gst_segment_to_running_time(seg,GST_FORMAT_TIME,GST_BUFFER_PTS(b));
  if(!GST_CLOCK_TIME_IS_VALID(pts)||!GST_BUFFER_DURATION_IS_VALID(b)||!GST_BUFFER_DURATION(b))return FALSE;
  if(!a->count)a->first=pts;
  if(a->count&&pts<=a->last)a->bad++;
  a->last=pts;a->count++;
  NtpAudit n;RtResult rc=audit_ntp(b,&n);
  if(rc!=RT_OK)a->conflict++;
  if(!n.count){a->missing++;if(a->anchored)a->post++;else a->prefix++;}
  if(rc==RT_OK&&n.count)a->anchored=1;
  if(n.count>1)a->duplicate++;
  if(rc==RT_OK&&n.count){
    gpointer it=NULL;GstMeta *m;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
      GstReferenceTimestampMeta *ref=(GstReferenceTimestampMeta*)m;
      if(is_ntp_meta(ref)){
        if(!GST_CLOCK_TIME_IS_VALID(a->ref_first))a->ref_first=ref->timestamp;
        a->ref_last=ref->timestamp;break;
      }
    }
  }
  return TRUE;
}
static gboolean run(void){
  GstElement *in=build_input(),*out=build_output(),*w=NULL,*t=NULL,*sink[3]={0},*src[3]={0};
  GstBus *bus=NULL;GstMessage *msg=NULL;GstSample *sample=NULL;
  Audit a[3]={{0}};guint stage=1;
  Trace *tr=g_new0(Trace,2);AuTrace *au=g_new0(AuTrace,2);Decoded dec[2][1800]={{0}};guint dn[2]={0};
  for(guint k=0;k<2;k++)g_mutex_init(&tr[k].lock);
  const gchar *names[3]={"v0","v1","a"},*outputs[3]={"o0","o1","o2"};
  gboolean ok=FALSE;guint64 total=0;
  for(guint k=0;k<3;k++)a[k].ref_first=a[k].ref_last=GST_CLOCK_TIME_NONE;
  if(!in||!out)goto done;
  w=gst_bin_get_by_name(GST_BIN(in),"w");t=gst_bin_get_by_name(GST_BIN(in),"t");
  if(!w||!t)goto done;
  g_object_set(w,"location","rtsp://127.0.0.1:554/stream1",NULL);
  g_object_set(t,"location","rtsp://127.0.0.1:554/stream6",NULL);
  for(guint k=0;k<3;k++){
    sink[k]=gst_bin_get_by_name(GST_BIN(in),names[k]);src[k]=gst_bin_get_by_name(GST_BIN(out),outputs[k]);
    if(!sink[k]||!src[k])goto done;
  }
  if(!attach(&tr[0],in,"vd0")||!attach(&tr[1],in,"vd1")||!au_attach(&au[0],in,"vp0")||!au_attach(&au[1],in,"vp1"))goto done;
  bus=gst_element_get_bus(in);if(!bus)goto done;
  stage=2;if(gst_element_set_state(in,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 end=g_get_monotonic_time()+20*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<end&&total<1800){
    msg=gst_bus_pop_filtered(bus,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(msg)goto done;
    for(guint k=0;k<3;k++){
      sample=gst_app_sink_try_pull_sample(GST_APP_SINK(sink[k]),5*GST_MSECOND);
      if(!sample)continue;
      if(!accept(&a[k],sample,k))goto done;
      if(k<2&&dn[k]<1800){Decoded *d=&dec[k][dn[k]++];GstBuffer *b=gst_sample_get_buffer(sample);d->pts=GST_BUFFER_PTS(b);d->dur=GST_BUFFER_DURATION(b);d->valid=barcode(sample,k,&d->id);}
      gst_sample_unref(sample);sample=NULL;total++;
    }
    if(a[0].count>=45&&a[1].count>=45&&a[2].count>=60)break;
  }
  stage=3;
  if(a[0].count<45||a[1].count<45||a[2].count<60)goto done;
  /* Negotiate a fixed audio appsrc caps from actual decoded source, not 48kHz assumption. */
  gst_app_src_set_caps(GST_APP_SRC(src[2]),a[2].caps);
  GstCaps *actual=gst_app_src_get_caps(GST_APP_SRC(src[2]));
  ok=actual&&gst_caps_is_equal(actual,a[2].caps)&&GST_STATE(out)==GST_STATE_NULL;
  if(actual)gst_caps_unref(actual);
done:
  if(sample)gst_sample_unref(sample);
  if(in)gst_element_set_state(in,GST_STATE_NULL);
  if(out)gst_element_set_state(out,GST_STATE_NULL);
  for(guint k=0;k<2;k++){report(&tr[k],dec[k],dn[k],k);au_report(&tr[k],&au[k],dec[k],dn[k],k);if(au[k].token)gst_pad_remove_probe(au[k].pad,au[k].token);if(au[k].pad)gst_object_unref(au[k].pad);if(tr[k].token)gst_pad_remove_probe(tr[k].pad,tr[k].token);if(tr[k].pad)gst_object_unref(tr[k].pad);g_mutex_clear(&tr[k].lock);}g_free(tr);g_free(au);
  for(guint k=0;k<3;k++){
    printf("C545D_NATIVE_RTSP_TRACK,track=%u,count=%u,rate=%u,missing=%u,duplicate=%u,conflict=%u,pts_reverse=%u,ref_seen=%u,stage=%u,prefix=%u,post=%u\n",
      k,a[k].count,a[k].rate,a[k].missing,a[k].duplicate,a[k].conflict,a[k].bad,
      GST_CLOCK_TIME_IS_VALID(a[k].ref_first)?1u:0u,stage,a[k].prefix,a[k].post);
    if(a[k].caps)gst_caps_unref(a[k].caps);
    if(sink[k])gst_object_unref(sink[k]);if(src[k])gst_object_unref(src[k]);
  }
  if(msg)gst_message_unref(msg);if(bus)gst_object_unref(bus);
  if(w)gst_object_unref(w);if(t)gst_object_unref(t);
  if(in)gst_object_unref(in);if(out)gst_object_unref(out);
  return ok;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 2;
  gst_init(NULL,NULL);gboolean ok=run();gst_deinit();if(!ok)return 3;
  puts("C545D_NATIVE_AU_CHAIN_OBSERVATION_PASS,tracks=3,video_trace=2,real_camera=0,sync_qualified=0");
  return 0;
}
