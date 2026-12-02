/* CI-only, single-owner compressed AU ring. No synchronization policy.
 * A caller must supply an irrevocable admission decision; failed pushes
 * leave the head, counters, and ownership unchanged. Payload cap is not RSS.
 * The downstream callback must take its own reference on success. */
#ifndef C545D_ROLLING_RING_CI_H
#define C545D_ROLLING_RING_CI_H
#include "c545d_bounded_appsrc_ci.h"
#define SLOTS 32u
#define CAP (8u*1024u*1024u)
typedef struct {
  GstBuffer *slot[SLOTS];guint head,n,peak,received,retired;
  guint64 bytes,peak_bytes,in_bytes,out_bytes;
} RollingRing;
typedef FeedResult (*RollingPush)(GstBuffer *,gpointer);
static gboolean rolling_add(RollingRing *r,GstBuffer *b){
  if(!b||r->n>=SLOTS||r->received==G_MAXUINT)return FALSE;
  guint64 n=gst_buffer_get_size(b);
  if(!n||r->bytes>CAP||n>CAP-r->bytes||n>G_MAXUINT64-r->in_bytes)return FALSE;
  guint pos=(r->head+r->n)%SLOTS;
  if(r->slot[pos])return FALSE;
  r->slot[pos]=gst_buffer_ref(b);r->n++;r->bytes+=n;r->received++;r->in_bytes+=n;
  r->peak=MAX(r->peak,r->n);r->peak_bytes=MAX(r->peak_bytes,r->bytes);
  return TRUE;
}
static gboolean rolling_retire(RollingRing *r,gboolean qualified,RollingPush push,gpointer data){
  if(!qualified||!push||!r->n||!r->slot[r->head]||r->retired==G_MAXUINT)return FALSE;
  GstBuffer *b=r->slot[r->head];guint64 n=gst_buffer_get_size(b);
  if(!n||n>r->bytes||n>G_MAXUINT64-r->out_bytes)return FALSE;
  if(push(b,data)!=FEED_OK)return FALSE;
  r->slot[r->head]=NULL;r->head=(r->head+1)%SLOTS;r->n--;r->bytes-=n;r->retired++;r->out_bytes+=n;
  gst_buffer_unref(b);return TRUE;
}
static gboolean rolling_empty(const RollingRing *r){
  if(r->n||r->bytes||r->received!=r->retired||r->in_bytes!=r->out_bytes)return FALSE;
  for(guint i=0;i<SLOTS;i++)if(r->slot[i])return FALSE;
  return TRUE;
}
/* Failure teardown deliberately does not count discarded data as accepted. */
static void rolling_clear(RollingRing *r){
  for(guint i=0;i<SLOTS;i++)if(r->slot[i]){gst_buffer_unref(r->slot[i]);r->slot[i]=NULL;}
  r->n=0;r->bytes=0;r->head=0;
}
typedef struct {FeedResult result;GstBuffer *owned;guint calls;} RollingMock;
static FeedResult rolling_mock(GstBuffer *b,gpointer data){
  RollingMock *m=data;m->calls++;
  if(m->result!=FEED_OK)return m->result;
  if(m->owned)return FEED_CONFIG;
  m->owned=gst_buffer_ref(b);return FEED_OK;
}
static void rolling_gone(gpointer data,GstMiniObject *obj){(void)obj;(*(guint *)data)++;}
static gboolean rolling_selftest(void){
  RollingRing r={0};RollingMock m={FEED_OK,NULL,0};
  GstBuffer *b=NULL,*copy=NULL;guint gone=0,mem_gone=0;
  gboolean ok=FALSE;
#define RTEST(x) do{if(!(x))goto done;}while(0)
  b=gst_buffer_new_allocate(NULL,16,NULL);RTEST(b);
  GstMemory *mem=gst_buffer_peek_memory(b,0);RTEST(mem);
  gst_mini_object_weak_ref(GST_MINI_OBJECT(b),rolling_gone,&gone);
  gst_mini_object_weak_ref(GST_MINI_OBJECT(mem),rolling_gone,&mem_gone);
  copy=gst_buffer_copy(b);RTEST(copy&&gst_buffer_peek_memory(copy,0)==mem);
  RTEST(rolling_add(&r,b));gst_buffer_unref(b);b=NULL;
  RTEST(!rolling_retire(&r,FALSE,rolling_mock,&m)&&m.calls==0);
  FeedResult failures[]={FEED_TIMEOUT,FEED_CANCELLED,FEED_CONFIG,FEED_FLOW};
  for(guint i=0;i<G_N_ELEMENTS(failures);i++){
    m.result=failures[i];RTEST(!rolling_retire(&r,TRUE,rolling_mock,&m));
    RTEST(r.n==1&&r.head==0&&r.retired==0&&r.bytes==16&&!gone&&!mem_gone&&!m.owned);
  }
  m.result=FEED_OK;RTEST(rolling_retire(&r,TRUE,rolling_mock,&m)&&rolling_empty(&r)&&!gone);
  gst_buffer_unref(m.owned);m.owned=NULL;RTEST(gone==1&&!mem_gone);
  gst_buffer_unref(copy);copy=NULL;RTEST(mem_gone==1);
  RTEST(!rolling_retire(&r,TRUE,rolling_mock,&m));
  b=gst_buffer_new_allocate(NULL,1,NULL);RTEST(b);
  for(guint i=0;i<SLOTS;i++)RTEST(rolling_add(&r,b));
  RTEST(!rolling_add(&r,b)&&r.n==SLOTS&&r.received==SLOTS+1);
  for(guint i=0;i<SLOTS;i++){
    RTEST(rolling_retire(&r,TRUE,rolling_mock,&m));gst_buffer_unref(m.owned);m.owned=NULL;
  }
  RTEST(rolling_empty(&r)&&r.head==1);
  gst_buffer_unref(b);b=gst_buffer_new_allocate(NULL,CAP,NULL);RTEST(b&&rolling_add(&r,b));
  RTEST(!rolling_add(&r,b)&&r.bytes==CAP&&r.n==1);
  rolling_clear(&r);rolling_clear(&r);
  RTEST(!rolling_empty(&r)&&r.received==r.retired+1&&!r.n&&!r.bytes);
  ok=TRUE;
done:
  if(m.owned)gst_buffer_unref(m.owned);if(copy)gst_buffer_unref(copy);if(b)gst_buffer_unref(b);rolling_clear(&r);
#undef RTEST
  if(ok)g_print("C545D_ROLLING_SELFTEST_PASS,unqualified=1,failed_pushes=4,slot_cap=1,byte_cap=1,wrap=1,shared_memory_lifetime=1,cleanup=1,publication=0\n");
  return ok;
}
#endif
