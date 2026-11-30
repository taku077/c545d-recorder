/* Finite CI candidate only: runtime evidence from exact RTP and parsed AU
 * joins, never synthetic barcode in the decision. Fixed 15fps progressive
 * fixture; no general B-frame or concealment qualification. All rows bounded.
 * Lock order RTP -> AU, producers acquire only their own trace lock. */
#ifndef C545D_NATIVE_AU_PROOF_CI_H
#define C545D_NATIVE_AU_PROOF_CI_H
#include "c545d_native_start_proof_ci.h"
#define AU_CAP 1024u
typedef struct {guint64 pts;gboolean vcl,bad;} AuRow;
typedef struct {GMutex lock;AuRow rows[AU_CAP];guint n,overflow,invalid;GstPad *pad;gulong token;} AuTrace;
static void au_record(AuTrace *a,GstBuffer *b){
  g_mutex_lock(&a->lock);
  if(a->n==AU_CAP){a->overflow++;g_mutex_unlock(&a->lock);return;}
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
  a->rows[a->n++]=row;g_mutex_unlock(&a->lock);
}
static GstPadProbeReturn au_probe(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  AuTrace *a=data;
  GstCaps *caps=gst_pad_get_current_caps(pad);
  gboolean fixed=FALSE;
  if(caps&&gst_caps_is_fixed(caps)&&gst_caps_get_size(caps)==1){
    const GstStructure *s=gst_caps_get_structure(caps,0);
    fixed=gst_structure_has_name(s,"video/x-h264")&&!g_strcmp0(gst_structure_get_string(s,"alignment"),"au")&&!g_strcmp0(gst_structure_get_string(s,"stream-format"),"byte-stream");
  }
  if(caps)gst_caps_unref(caps);
  if(!fixed){g_mutex_lock(&a->lock);a->invalid++;g_mutex_unlock(&a->lock);return GST_PAD_PROBE_OK;}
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

static gboolean au_pair_locked(const Trace *t,const AuTrace *a,guint64 p,guint64 q,guint64 duration){
  guint x=0,y=0,u=0,v=0,markers=0,vcls=0;
  if(!GST_CLOCK_TIME_IS_VALID(p)||!GST_CLOCK_TIME_IS_VALID(q)||q<=p||
     !GST_CLOCK_TIME_IS_VALID(duration)||rt_distance(duration,gst_util_uint64_scale(6000,GST_SECOND,90000))>1||
     t->bad||t->overflow||a->invalid||a->overflow||
     marker_join(t,p,&x)!=1||marker_join(t,q,&y)!=1||x>=y||
     au_join(a,p,&u)!=1||au_join(a,q,&v)!=1||u>=v)return FALSE;
  for(guint j=x+1;j<=y;j++){
    if((guint16)(t->rows[j].seq-t->rows[j-1].seq)!=1||
       t->rows[j].ssrc!=t->rows[x].ssrc||t->rows[j].stamp!=t->rows[y].stamp)return FALSE;
    markers+=t->rows[j].marker?1u:0u;
  }
  for(guint j=u+1;j<=v;j++){
    if(a->rows[j].bad)return FALSE;
    vcls+=a->rows[j].vcl?1u:0u;
  }
  return markers==1&&vcls==1&&(guint32)(t->rows[y].stamp-t->rows[x].stamp)==6000;
}
static gboolean au_prove(Trace *t,AuTrace *a,guint64 p,guint64 q,guint64 duration){
  g_mutex_lock(&t->lock);g_mutex_lock(&a->lock);
  gboolean ok=au_pair_locked(t,a,p,q,duration);
  g_mutex_unlock(&a->lock);g_mutex_unlock(&t->lock);return ok;
}
static gboolean au_proof_selftest(void){
  Trace *t=g_new0(Trace,1);AuTrace *a=g_new0(AuTrace,1);
  g_mutex_init(&t->lock);g_mutex_init(&a->lock);
  guint64 p=GST_SECOND,q=GST_SECOND+150*GST_MSECOND,d=66666667;
  t->n=3;t->rows[0]=(Packet){p,0xfffffff0u,3,65535,TRUE};
  t->rows[1]=(Packet){q,(guint32)(0xfffffff0u+6000u),3,0,FALSE};
  t->rows[2]=(Packet){q,(guint32)(0xfffffff0u+6000u),3,1,TRUE};
  a->n=2;a->rows[0]=(AuRow){p,TRUE,FALSE};a->rows[1]=(AuRow){q,TRUE,FALSE};
  gboolean ok=au_prove(t,a,p,q,d);
  t->rows[1].seq=1;ok=ok&&!au_prove(t,a,p,q,d);t->rows[1].seq=0;
  t->rows[1].ssrc=4;ok=ok&&!au_prove(t,a,p,q,d);t->rows[1].ssrc=3;
  t->rows[1].stamp++;ok=ok&&!au_prove(t,a,p,q,d);t->rows[1].stamp--;
  t->rows[1].marker=TRUE;ok=ok&&!au_prove(t,a,p,q,d);t->rows[1].marker=FALSE;
  a->rows[1].vcl=FALSE;ok=ok&&!au_prove(t,a,p,q,d);a->rows[1].vcl=TRUE;
  a->rows[1].bad=TRUE;ok=ok&&!au_prove(t,a,p,q,d);a->rows[1].bad=FALSE;
  a->n=3;a->rows[2]=a->rows[1];ok=ok&&!au_prove(t,a,p,q,d);a->n=2;
  a->overflow=1;ok=ok&&!au_prove(t,a,p,q,d);a->overflow=0;
  a->invalid=1;ok=ok&&!au_prove(t,a,p,q,d);a->invalid=0;
  t->overflow=1;ok=ok&&!au_prove(t,a,p,q,d);t->overflow=0;
  ok=ok&&!au_prove(t,a,p,q,d+3)&&au_prove(t,a,p,q,d);
  g_mutex_clear(&a->lock);g_mutex_clear(&t->lock);g_free(a);g_free(t);return ok;
}
#endif
