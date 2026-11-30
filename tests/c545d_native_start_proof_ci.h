#ifndef C545D_NATIVE_START_PROOF_CI_H
#define C545D_NATIVE_START_PROOF_CI_H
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

/* Only finite synthetic source, whose barcode and exact 15fps source
 * cadence are independently known. Never enable this for physical cameras. */
static gboolean pair_locked(const Trace *t,const Decoded *a,const Decoded *b){
  guint x=0,y=0,markers=0;
  if(!a->valid||!b->valid||b->id!=a->id+1||b->pts<=a->pts||
     !GST_CLOCK_TIME_IS_VALID(a->pts)||!GST_CLOCK_TIME_IS_VALID(b->pts)||
     !GST_CLOCK_TIME_IS_VALID(a->dur)||rt_distance(a->dur,gst_util_uint64_scale(6000,GST_SECOND,90000))>1||
     t->bad||t->overflow||marker_join(t,a->pts,&x)!=1||marker_join(t,b->pts,&y)!=1||x>=y)return FALSE;
  for(guint j=x+1;j<=y;j++){
    if((guint16)(t->rows[j].seq-t->rows[j-1].seq)!=1||
       t->rows[j].ssrc!=t->rows[x].ssrc)return FALSE;
    if(t->rows[j].marker)markers++;
    if(t->rows[j].stamp!=t->rows[y].stamp)return FALSE;
  }
  return markers==1&&(guint32)(t->rows[y].stamp-t->rows[x].stamp)==6000;
}
static gboolean prove_pair(Trace *t,const Decoded *a,const Decoded *b){
  g_mutex_lock(&t->lock);gboolean ok=pair_locked(t,a,b);g_mutex_unlock(&t->lock);return ok;
}
static gboolean proof_selftest(void){
  Trace *t=g_new0(Trace,1);g_mutex_init(&t->lock);
  Decoded a={GST_SECOND,66666667,7,TRUE},b={GST_SECOND+150*GST_MSECOND,66666666,8,TRUE};
  t->n=3;
  t->rows[0]=(Packet){a.pts,0xfffffff0u,3,65535,TRUE};
  t->rows[1]=(Packet){b.pts,(guint32)(0xfffffff0u+6000u),3,0,FALSE};
  t->rows[2]=(Packet){b.pts,(guint32)(0xfffffff0u+6000u),3,1,TRUE};
  gboolean ok=prove_pair(t,&a,&b);
  t->rows[1].seq=1;ok=ok&&!prove_pair(t,&a,&b);t->rows[1].seq=0;
  t->rows[1].ssrc=4;ok=ok&&!prove_pair(t,&a,&b);t->rows[1].ssrc=3;
  t->rows[1].stamp++;ok=ok&&!prove_pair(t,&a,&b);t->rows[1].stamp--;
  t->rows[2].stamp++;ok=ok&&!prove_pair(t,&a,&b);t->rows[2].stamp--;
  t->rows[1].marker=TRUE;ok=ok&&!prove_pair(t,&a,&b);t->rows[1].marker=FALSE;
  b.id++;ok=ok&&!prove_pair(t,&a,&b);b.id--;
  t->overflow=1;ok=ok&&!prove_pair(t,&a,&b);t->overflow=0;
  t->bad=1;ok=ok&&!prove_pair(t,&a,&b);t->bad=0;
  a.dur++;a.dur++;ok=ok&&!prove_pair(t,&a,&b);a.dur-=2;
  ok=ok&&prove_pair(t,&a,&b);
  g_mutex_clear(&t->lock);g_free(t);return ok;
}
#endif
