/* Bounded numeric-only RTP observation for the hosted loopback scenario. */
#ifndef C545D_RTP_PATH_CI_H
#define C545D_RTP_PATH_CI_H
#include <gst/rtp/gstrtpbuffer.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

enum { RTP_PATH_CAP = 16384, RTP_PATH_PADS = 32 };
typedef struct {
  guint32 ssrc,tick; guint16 seq; guint8 stage,marker,pt;
  guint flags,payload_len; guint64 pts; gint64 at;
} RtpPathRow;
typedef struct { GstPad *pad; gulong token; guint stage; } RtpPathTap;
typedef struct {
  GMutex lock;
  RtpPathRow rows[RTP_PATH_CAP];
  RtpPathTap taps[RTP_PATH_PADS];
  guint count, overflow, invalid, attached;
  guint failed, stages[4];
} RtpPath;

static void rtp_path_record(RtpPath *p,GstBuffer *buf,guint stage){
  GstRTPBuffer rtp=GST_RTP_BUFFER_INIT;
  gboolean valid=gst_rtp_buffer_map(buf,GST_MAP_READ,&rtp);
  RtpPathRow row={0};
  if(valid){
    row=(RtpPathRow){gst_rtp_buffer_get_ssrc(&rtp),gst_rtp_buffer_get_timestamp(&rtp),
      gst_rtp_buffer_get_seq(&rtp),(guint8)stage,
      (guint8)gst_rtp_buffer_get_marker(&rtp),gst_rtp_buffer_get_payload_type(&rtp),
      GST_BUFFER_FLAGS(buf),gst_rtp_buffer_get_payload_len(&rtp),
      GST_BUFFER_PTS(buf),g_get_monotonic_time()};
    gst_rtp_buffer_unmap(&rtp);
  }
  g_mutex_lock(&p->lock);
  if(!valid)p->invalid++;
  else if(p->count==RTP_PATH_CAP)p->overflow++;
  else p->rows[p->count++]=row;
  g_mutex_unlock(&p->lock);
}

/* One recorder per process in this fixture, retained for callback lifetime. */
static RtpPath rtp_path;
static GstPadProbeReturn rtp_path_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;
  guint stage=GPOINTER_TO_UINT(data);
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)
    rtp_path_record(&rtp_path,GST_PAD_PROBE_INFO_BUFFER(info),stage);
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *list=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    for(guint i=0;i<gst_buffer_list_length(list);i++)
      rtp_path_record(&rtp_path,gst_buffer_list_get(list,i),stage);
  }
  return GST_PAD_PROBE_OK;
}

static void rtp_path_attach(GstElement *element,const gchar *name,guint stage){
  GstPad *pad=gst_element_get_static_pad(element,name);
  g_mutex_lock(&rtp_path.lock);
  if(!pad||rtp_path.attached==RTP_PATH_PADS){
    rtp_path.failed++;
    if(pad)gst_object_unref(pad);
  }else{
    gulong token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
      rtp_path_probe,GUINT_TO_POINTER(stage),NULL);
    if(token){
      rtp_path.taps[rtp_path.attached++]=(RtpPathTap){pad,token,stage};
      rtp_path.stages[stage]++;
    }else{rtp_path.failed++;gst_object_unref(pad);}
  }
  g_mutex_unlock(&rtp_path.lock);
}

static gboolean rtp_path_write(const gchar *env){
  const gchar *path=g_getenv(env);
  if(!path)return FALSE;
  RtpPathRow *snapshot=g_new(RtpPathRow,RTP_PATH_CAP);
  guint count,overflow,invalid,failed,stages[4];
  g_mutex_lock(&rtp_path.lock);
  count=rtp_path.count;overflow=rtp_path.overflow;invalid=rtp_path.invalid;failed=rtp_path.failed;
  memcpy(stages,rtp_path.stages,sizeof stages);
  memcpy(snapshot,rtp_path.rows,count*sizeof *snapshot);
  g_mutex_unlock(&rtp_path.lock);
  FILE *file=g_fopen(path,"wb");
  if(!file){g_free(snapshot);return FALSE;}
  fprintf(file,"meta,%u,%u,%u,%u,%u,%u,%u\n",overflow,invalid,failed,stages[0],stages[1],stages[2],stages[3]);
  for(guint i=0;i<count;i++){
    RtpPathRow *r=&snapshot[i];
    fprintf(file,"%u,%u,%u,%u\n",(guint)r->stage,r->ssrc,r->tick,(guint)r->seq);
  }
  gboolean ok=!ferror(file);
  if(fclose(file)!=0)ok=FALSE;
  /* Preserve the existing four-column identity CSV; separate bounded
   * header/flag/timing evidence only, no payload bytes. */
  gchar *detail=g_strconcat(path,".detail.tsv",NULL);
  FILE *df=g_fopen(detail,"wb");
  g_free(detail);
  if(!df)ok=FALSE;
  else{
    fprintf(df,"meta\t%u\t%u\t%u\t%u\n",count,overflow,invalid,failed);
    for(guint i=0;i<count;i++){
      const RtpPathRow *r=&snapshot[i];
      fprintf(df,"%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%llu\t%lld\n",
        (guint)r->stage,r->ssrc,r->tick,(guint)r->seq,(guint)r->marker,
        (guint)r->pt,r->flags,r->payload_len,(unsigned long long)r->pts,(long long)r->at);
    }
    if(ferror(df))ok=FALSE;
    if(fclose(df)!=0)ok=FALSE;
  }
  g_free(snapshot);
  return ok;
}
#endif
