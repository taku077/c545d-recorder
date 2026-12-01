/* CI-only three-track buffer ownership transaction, not live admission.
 * One serialized caller; no pipeline or timestamp mutation. Accounting
 * charges GstMemory backing maxsize conservatively, not process RSS.
 * A qualified batch may only be inspected then cleared in this fixture. */
#include <gst/gst.h>
#include <string.h>
#define TRACKS 3u
#define ROWS 512u
#define LIMIT (32u*1024u*1024u)
#define DEADLINE (5*GST_SECOND)
#define GATE 500000u
typedef enum { EMPTY,HOLD,QUALIFIED,STOP } State;
typedef struct {GstBuffer *b;guint64 ref,charge;} Row;
typedef struct {Row row[TRACKS][ROWS];guint n[TRACKS];guint64 bytes,start,last;State state;} Hold;
typedef struct {guint64 lo,hi;} Evidence;
static void clear(Hold *h,State state){
  for(guint k=0;k<TRACKS;k++)for(guint i=0;i<h->n[k];i++){
    gst_buffer_unref(h->row[k][i].b);
    h->row[k][i]=(Row){0};
  }
  memset(h->n,0,sizeof h->n);h->bytes=0;h->state=state;
}
static gboolean stop(Hold *h){clear(h,STOP);return FALSE;}
static gboolean time_ok(Hold *h,guint64 now){
  return GST_CLOCK_TIME_IS_VALID(now)&&now>=h->last&&now>=h->start&&now-h->start<DEADLINE;
}
static void begin(Hold *h,guint64 now){
  memset(h,0,sizeof *h);h->start=h->last=now;h->state=HOLD;
}
static gboolean add(Hold *h,guint k,GstBuffer *b,guint64 ref,guint64 now){
  if(h->state!=HOLD||!time_ok(h,now)||k>=TRACKS||!b||
    !GST_CLOCK_TIME_IS_VALID(ref)||!ref||!GST_BUFFER_PTS_IS_VALID(b)||
    !GST_BUFFER_DURATION_IS_VALID(b)||!GST_BUFFER_DURATION(b)||
    GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_GAP)||
    GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_CORRUPTED)||
    GST_BUFFER_FLAG_IS_SET(b,GST_BUFFER_FLAG_DISCONT)||
    h->n[k]>=(k<2?75u:ROWS))return stop(h);
  if(h->n[k]){
    Row *prev=&h->row[k][h->n[k]-1];
    if(ref<=prev->ref||GST_BUFFER_PTS(b)<=GST_BUFFER_PTS(prev->b))return stop(h);
  }
  gsize off=0,max=0,used=gst_buffer_get_sizes(b,&off,&max);
  /* Charge each visible memory allocation's maxsize separately; slices
   * may share a backing allocation, so charge may overcount. */
  guint64 charge=0;
  for(guint i=0;i<gst_buffer_n_memory(b);i++){
    GstMemory *m=gst_buffer_peek_memory(b,i);
    gsize backing=0;gst_memory_get_sizes(m,NULL,&backing);
    if(backing>LIMIT-charge)return stop(h);
    charge+=backing;
  }
  if(!used||charge<used||charge>LIMIT-h->bytes)return stop(h);
  h->row[k][h->n[k]++]=(Row){gst_buffer_ref(b),ref,charge};
  h->bytes+=charge;h->last=now;return TRUE;
}
static guint64 distance(guint64 a,guint64 b){return a>b?a-b:b-a;}
static gboolean qualify(Hold *h,const Evidence e[TRACKS][ROWS],const guint n[TRACKS],guint64 now){
  if(h->state!=HOLD||!time_ok(h,now)||!e||!n)return stop(h);
  /* Validate entire batch before changing state. No partial publication. */
  for(guint k=0;k<TRACKS;k++){
    if(!n[k]||n[k]!=h->n[k])return stop(h);
    for(guint i=0;i<n[k];i++){
      guint64 ref=h->row[k][i].ref,lo=e[k][i].lo,hi=e[k][i].hi;
      if(!lo||lo>hi||!GST_CLOCK_TIME_IS_VALID(hi)||
         distance(ref,lo)>GATE||distance(ref,hi)>GATE)return stop(h);
    }
  }
  h->last=now;h->state=QUALIFIED;return TRUE;
}
static guint64 created,finalized;
static void dead(gpointer unused,GstMiniObject *obj){(void)unused;(void)obj;finalized++;}
static GstBuffer *make(gsize size,guint64 pts){
  GstBuffer *b=gst_buffer_new_allocate(NULL,size,NULL);
  if(!b)return NULL;
  created++;gst_mini_object_weak_ref(GST_MINI_OBJECT_CAST(b),dead,NULL);
  GST_BUFFER_PTS(b)=pts;GST_BUFFER_DURATION(b)=GST_MSECOND;
  return b;
}
static gboolean put(Hold *h,guint k,gsize size,guint64 pts,guint64 now){
  GstBuffer *b=make(size,pts);if(!b)return stop(h);
  gboolean ok=add(h,k,b,G_GUINT64_CONSTANT(10000000000)+pts,now);
  gst_buffer_unref(b);return ok;
}
#define CHECK(x) do{if(!(x)){g_printerr("FAIL line=%d\n",__LINE__);goto fail;}}while(0)
int main(int argc,char **argv){
  gst_init(&argc,&argv);
  Hold *h=g_new0(Hold,1);
  Evidence (*e)[ROWS]=g_malloc0(sizeof(Evidence)*TRACKS*ROWS);
  guint n[TRACKS]={1,1,1};
  /* Repeated success/rejection cycles, with real miniobject finalization. */
  for(guint cycle=0;cycle<1024;cycle++){
    begin(h,0);
    for(guint k=0;k<TRACKS;k++){
      CHECK(put(h,k,1024,0,0));
      e[k][0]=(Evidence){G_GUINT64_CONSTANT(10000000000)-GATE,G_GUINT64_CONSTANT(10000000000)+GATE};
    }
    if(cycle%2){
      e[2][0].hi++;
      CHECK(!qualify(h,e,n,1)&&h->state==STOP);
    }else{
      CHECK(qualify(h,e,n,1)&&h->state==QUALIFIED);
      CHECK(h->n[0]==1&&h->n[1]==1&&h->n[2]==1);
      clear(h,STOP);
    }
    CHECK(!h->bytes&&created==finalized);
  }
  begin(h,0);CHECK(put(h,0,1024,0,0));
  CHECK(!put(h,1,1024,0,DEADLINE)&&h->state==STOP&&created==finalized);
  begin(h,0);CHECK(put(h,0,1024,0,0));
  CHECK(!qualify(h,e,n,1)&&h->state==STOP&&created==finalized);
  begin(h,0);
  for(guint i=0;i<75;i++)CHECK(put(h,0,1024,i,0));
  CHECK(!put(h,0,1024,75,0)&&h->state==STOP&&created==finalized);
  begin(h,0);CHECK(put(h,0,1024,0,1));
  CHECK(!put(h,1,1024,0,0)&&h->state==STOP&&created==finalized);
  /* Actual 1280x720 I420 sizes, two streams. No pipeline or decoding. */
  begin(h,0);guint raw=0;guint64 peak=0;
  for(guint i=0;i<100;i++){
    if(!put(h,i%2,1280*720*3/2,i/2,i))break;
    raw++;peak=h->bytes;
  }
  CHECK(h->state==STOP&&raw>0&&raw<150&&peak<=LIMIT&&created==finalized);
  g_print("C545D_QUARANTINE_BUFFER_PASS,cycles=1024,created=%" G_GUINT64_FORMAT ",finalized=%" G_GUINT64_FORMAT ",raw_rows=%u,peak_charge=%" G_GUINT64_FORMAT ",limit=%u,live_admission=0\n",created,finalized,raw,peak,LIMIT);
  g_free(e);g_free(h);gst_deinit();return 0;
fail:
  clear(h,STOP);g_free(e);g_free(h);gst_deinit();return 1;
}
