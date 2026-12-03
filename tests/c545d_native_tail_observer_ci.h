/* CI only, numeric tail observation for the existing strict recovery graph.
 * No retained buffers, timestamp correction, payload log or EOS intervention.
 * Each pad has its own serialized streaming callback. Dump only after NULL.
 */
#ifndef C545D_NATIVE_TAIL_OBSERVER_CI_H
#define C545D_NATIVE_TAIL_OBSERVER_CI_H
#include <stdio.h>
#include <gst/video/video.h>
#define TAIL_ROWS 8u
#define TAIL_TAPS 5u
#define TAIL_ID_LIMIT 330u
typedef struct {
  guint64 pts,duration;
  gint id[2];
  guint reason[2]; /* 0 valid, 1 ambiguous, 2 sentinel, 3 range, 4 map/caps */
} TailRow;
typedef struct {
  GstPad *pad;gulong token;
  guint stage,track;
  guint64 n;
  gint emitted; /* Short fixture count, atomic while graph is running. */
  TailRow rows[TAIL_ROWS];
  /* Optional bounded full ID census for short fault fixtures only. */
  gboolean full_ids;
  guint id_count[2][TAIL_ID_LIMIT],invalid[2],overflow;
} TailTap;
static void tail_read(GstPad *pad,GstBuffer *b,TailTap *t){
  g_atomic_int_inc(&t->emitted);
  TailRow row={0};row.id[0]=row.id[1]=-1;
  row.reason[0]=row.reason[1]=4;
  row.pts=GST_BUFFER_PTS(b);row.duration=GST_BUFFER_DURATION(b);
  GstCaps *caps=gst_pad_get_current_caps(pad);
  GstVideoInfo vi;GstVideoFrame vf={0};
  guint width=t->track==2?2560:1280;
  gboolean mapped=caps&&gst_video_info_from_caps(&vi,caps)&&
    GST_VIDEO_INFO_FORMAT(&vi)==GST_VIDEO_FORMAT_I420&&
    GST_VIDEO_INFO_WIDTH(&vi)==(gint)width&&GST_VIDEO_INFO_HEIGHT(&vi)==720&&
    gst_video_frame_map(&vf,&vi,b,GST_MAP_READ);
  if(caps)gst_caps_unref(caps);
  if(mapped){
    const guint8 *y=GST_VIDEO_FRAME_COMP_DATA(&vf,0);
    gint stride=GST_VIDEO_FRAME_COMP_STRIDE(&vf,0);
    if(stride>=(gint)width)for(guint k=0;k<2;k++){
      if(t->track!=2&&t->track!=k)continue;
      guint id=0,reason=0;
      for(guint bit=0;bit<12;bit++){
        guint x=(t->track==2?k*1280:0)+(bit+2)*1280/16,yy=3*720/32,sum=0;
        for(gint dy=-2;dy<=2;dy++)for(gint dx=-2;dx<=2;dx++)
          sum+=y[((gint)yy+dy)*stride+(gint)x+dx];
        guint v=sum>=25*180?1:sum<=25*70?0:2;
        if(v==2){reason=1;break;}
        if((bit==0&&v!=1)||(bit==11&&v!=0)){reason=2;break;}
        if(bit>0&&bit<11&&v==1)id|=1u<<(bit-1);
      }
      if(!reason&&(id<k*512||id>=k*512+330))reason=3;
      row.reason[k]=reason;
      if(!reason)row.id[k]=(gint)(id-k*512);
    }
    gst_video_frame_unmap(&vf);
  }
  if(t->full_ids){
    if(t->n>=TAIL_ID_LIMIT)t->overflow++;
    else for(guint k=0;k<2;k++){
      if(t->track!=2&&t->track!=k)continue;
      if(row.id[k]>=0&&row.id[k]<(gint)TAIL_ID_LIMIT)t->id_count[k][row.id[k]]++;
      else t->invalid[k]++;
    }
  }
  t->rows[t->n%TAIL_ROWS]=row;t->n++;
}
static GstPadProbeReturn tail_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  TailTap *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER){
    GstBuffer *b=GST_PAD_PROBE_INFO_BUFFER(info);if(b)tail_read(pad,b,t);
  }else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)tail_read(pad,gst_buffer_list_get(l,i),t);
  }
  return GST_PAD_PROBE_OK;
}
static gboolean tail_attach(TailTap *t,GstElement *out,const gchar *name,const gchar *pad,
    guint stage,guint track){
  GstElement *e=gst_bin_get_by_name(GST_BIN(out),name);if(!e)return FALSE;
  t->stage=stage;t->track=track;t->pad=gst_element_get_static_pad(e,pad);gst_object_unref(e);
  if(!t->pad)return FALSE;
  t->token=gst_pad_add_probe(t->pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,tail_probe,t,NULL);
  return t->token!=0;
}
static void tail_finish(TailTap *t,gboolean quiesced){
  if(t->token)gst_pad_remove_probe(t->pad,t->token);
  if(quiesced&&t->token){
    if(t->full_ids)for(guint k=0;k<2;k++){
      if(t->track!=2&&t->track!=k)continue;
      guint unique=0,repeats=0;
      for(guint i=0;i<TAIL_ID_LIMIT;i++)if(t->id_count[k][i]){
        unique++;repeats+=t->id_count[k][i]-1;
      }
      fprintf(stderr,"C545D_STAGE_ID_CENSUS,stage=%u,track=%u,side=%u,total=%llu,unique=%u,repeats=%u,invalid=%u,overflow=%u\n",
        t->stage,t->track,k,(unsigned long long)t->n,unique,repeats,t->invalid[k],t->overflow);
      fprintf(stderr,"C545D_STAGE_ID_COUNTS,stage=%u,track=%u,side=%u,counts=",t->stage,t->track,k);
      for(guint i=0;i<TAIL_ID_LIMIT;i++)if(t->id_count[k][i])fprintf(stderr,"%u:%u;",i,t->id_count[k][i]);
      fputc('\n',stderr);
    }
    guint64 first=t->n>TAIL_ROWS?t->n-TAIL_ROWS:0;
    fprintf(stderr,"C545D_NATIVE_TAIL_CENSUS,stage=%u,track=%u,total=%llu,retained=%u\n",t->stage,t->track,(unsigned long long)t->n,(guint)(t->n-first));
    for(guint64 i=first;i<t->n;i++){
      const TailRow *r=&t->rows[i%TAIL_ROWS];
      fprintf(stderr,"C545D_NATIVE_TAIL_ROW,stage=%u,track=%u,row=%llu,pts_ns=%llu,duration_ns=%llu,left=%d,right=%d,left_reason=%u,right_reason=%u\n",
        t->stage,t->track,(unsigned long long)i,(unsigned long long)r->pts,(unsigned long long)r->duration,r->id[0],r->id[1],r->reason[0],r->reason[1]);
    }
  }
  if(t->pad)gst_object_unref(t->pad);
}
#endif
