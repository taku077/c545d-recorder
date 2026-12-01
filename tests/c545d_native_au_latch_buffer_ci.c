/* Disposable native CI fixture: actual GstBuffer/RTP/reference metadata.
 * Synthetic packet bytes, NOT a valid encoded picture or physical camera.
 * Mapping generation and AU proof are injected fixture facts, not inferred.
 * No downstream push, production timing policy or live clock trust. */
#include <gst/gst.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <stdio.h>
#include <string.h>
#define CAP 128u
#define RATE 90000u
#define LIMIT (2u*1024u*1024u)
typedef struct {guint32 epoch,ssrc,version,tick;guint64 ref;} Mapping;
typedef struct {Mapping mapping;guint16 seq;guint32 tick;guint64 pts,ref;} Tail;
typedef struct {guint16 seq;guint32 tick,ssrc;gboolean marker;} Id;
typedef struct {GstBuffer *out[CAP];guint n;Tail tail;} Batch;
static guint64 dist(guint64 a,guint64 b){return a>b?a-b:b-a;}
static gboolean eqmap(const Mapping *a,const Mapping *b){
  return a->epoch==b->epoch&&a->ssrc==b->ssrc&&a->version==b->version&&a->tick==b->tick&&a->ref==b->ref;
}
static gboolean project(const Mapping *m,guint32 tick,guint64 *ref){
  guint32 diff=tick-m->tick;
  gboolean f=diff<0x80000000u;
  guint32 d=f?diff:(guint32)(0u-diff);
  if(d>10u*RATE||!GST_CLOCK_TIME_IS_VALID(m->ref))return FALSE;
  guint64 ns=gst_util_uint64_scale(d,GST_SECOND,RATE);
  if(f){if(ns>=GST_CLOCK_TIME_NONE-m->ref)return FALSE;*ref=m->ref+ns;}
  else{if(ns>m->ref)return FALSE;*ref=m->ref-ns;}
  return TRUE;
}
static gboolean id_read(GstBuffer *b,Id *id){
  GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_READ,&r))return FALSE;
  id->seq=gst_rtp_buffer_get_seq(&r);id->tick=gst_rtp_buffer_get_timestamp(&r);
  id->ssrc=gst_rtp_buffer_get_ssrc(&r);id->marker=gst_rtp_buffer_get_marker(&r);
  gboolean ok=gst_rtp_buffer_get_payload_type(&r)==96&&gst_rtp_buffer_get_payload_len(&r)>0;
  gst_rtp_buffer_unmap(&r);return ok;
}
static gboolean is_ntp(GstReferenceTimestampMeta *m){
  return m->reference&&gst_caps_get_size(m->reference)==1&&
    gst_structure_has_name(gst_caps_get_structure(m->reference,0),"timestamp/x-ntp");
}
static GstReferenceTimestampMeta *one_ntp(GstBuffer *b){
  gpointer it=NULL;GstMeta *meta;GstReferenceTimestampMeta *found=NULL;
  while((meta=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *r=(GstReferenceTimestampMeta*)meta;
    if(is_ntp(r)){if(found)return NULL;found=r;}
  }
  return found&&GST_CLOCK_TIME_IS_VALID(found->timestamp)?found:NULL;
}
static void finalized(gpointer data,GstMiniObject *obj){(void)obj;(*(guint*)data)++;}
static void clear(Batch *b){for(guint i=0;i<b->n;i++)gst_clear_buffer(&b->out[i]);memset(b,0,sizeof(*b));}
/* Output must be empty. All checks precede allocation; failure injection
 * simulates a copy-stage failure, proving partial output is never published.
 * Counters belong to the synchronous test and outlive every copied object. */
static gboolean transact(GstBuffer *const *in,const Mapping *maps,guint n,const Tail *prev,
    GstCaps *domain,guint64 bound,gboolean trusted,gboolean parsed,guint inject,
    guint *created,guint *freed,Batch *out){
  if(!in||!maps||!prev||!domain||!out||out->n||!trusted||!parsed||
     !n||n>CAP||bound>=GST_SECOND||!prev->mapping.version)return FALSE;
  Id first,last;GstReferenceTimestampMeta *base;
  if(!id_read(in[0],&first)||!(base=one_ntp(in[0]))||!gst_caps_is_equal(base->reference,domain))return FALSE;
  guint64 pts=GST_BUFFER_PTS(in[0]),latched,expected;
  guint32 step=first.tick-prev->tick;
  if(!GST_CLOCK_TIME_IS_VALID(pts)||!GST_CLOCK_TIME_IS_VALID(prev->pts)||pts<=prev->pts||
     !GST_CLOCK_TIME_IS_VALID(prev->ref)||first.ssrc!=prev->mapping.ssrc||
     !step||step>2u*RATE||(guint16)(first.seq-prev->seq)!=1||
     !project(&maps[0],first.tick,&latched)||latched<=prev->ref)return FALSE;
  expected=gst_util_uint64_scale(step,GST_SECOND,RATE);
  if(dist(latched-prev->ref,expected)>bound)return FALSE;
  last=first;Mapping prior=prev->mapping;gsize bytes=0;
  for(guint i=0;i<n;i++){
    Id id;GstReferenceTimestampMeta *r;const Mapping *m=&maps[i];guint64 projection;
    if(!id_read(in[i],&id)||!(r=one_ntp(in[i]))||
       !gst_caps_is_equal(r->reference,domain)||r->duration!=base->duration||
       GST_BUFFER_PTS(in[i])!=pts||id.tick!=first.tick||id.ssrc!=first.ssrc||
       id.marker!=(i==n-1)||(i&&(guint16)(id.seq-last.seq)!=1)||
       GST_BUFFER_FLAG_IS_SET(in[i],GST_BUFFER_FLAG_DISCONT)||
       GST_BUFFER_FLAG_IS_SET(in[i],GST_BUFFER_FLAG_CORRUPTED)||
       GST_BUFFER_FLAG_IS_SET(in[i],GST_BUFFER_FLAG_GAP)||
       m->epoch!=prev->mapping.epoch||m->ssrc!=first.ssrc||
       !m->version||m->version<prior.version||
       (m->version==prior.version&&!eqmap(m,&prior))||
       !project(m,id.tick,&projection)||projection!=r->timestamp||
       dist(projection,latched)>bound||gst_buffer_get_size(in[i])>LIMIT-bytes)return FALSE;
    bytes+=gst_buffer_get_size(in[i]);last=id;prior=*m;
  }
  Batch tmp={0};
  for(guint i=0;i<n;i++){
    if(i==inject)goto fail;
    GstBuffer *b=gst_buffer_copy(in[i]);
    if(!b)goto fail;
    tmp.out[tmp.n++]=b;(*created)++;
    gst_mini_object_weak_ref(GST_MINI_OBJECT(b),finalized,freed);
    GstReferenceTimestampMeta *r=one_ntp(b);
    if(!gst_buffer_is_writable(b)||!r||!gst_caps_is_equal(r->reference,domain)||
       !gst_buffer_remove_meta(b,&r->parent)||
       !gst_buffer_add_reference_timestamp_meta(b,domain,latched,base->duration))goto fail;
  }
  tmp.tail.mapping=prior;tmp.tail.seq=last.seq;tmp.tail.tick=first.tick;
  tmp.tail.pts=pts;tmp.tail.ref=latched;*out=tmp;return TRUE;
fail:clear(&tmp);return FALSE;
}
static GstBuffer *packet(GstCaps *domain,GstCaps *other,guint16 seq,guint32 tick,guint64 pts,
    gboolean mark,guint64 ref,guint seed){
  GstBuffer *b=gst_rtp_buffer_new_allocate(16,0,0);GstRTPBuffer r=GST_RTP_BUFFER_INIT;
  if(!b||!gst_rtp_buffer_map(b,GST_MAP_WRITE,&r)){if(b)gst_buffer_unref(b);return NULL;}
  gst_rtp_buffer_set_payload_type(&r,96);gst_rtp_buffer_set_seq(&r,seq);
  gst_rtp_buffer_set_timestamp(&r,tick);gst_rtp_buffer_set_ssrc(&r,7);gst_rtp_buffer_set_marker(&r,mark);
  guint8 *p=gst_rtp_buffer_get_payload(&r);
  for(guint i=0;i<16;i++)p[i]=(guint8)(seed+i);
  gst_rtp_buffer_unmap(&r);
  GST_BUFFER_PTS(b)=pts;GST_BUFFER_DTS(b)=GST_CLOCK_TIME_NONE;
  GST_BUFFER_DURATION(b)=66666667;GST_BUFFER_OFFSET(b)=seed;
  if(!gst_buffer_add_reference_timestamp_meta(b,domain,ref,GST_CLOCK_TIME_NONE)||
     !gst_buffer_add_reference_timestamp_meta(b,other,1234+seed,7)){gst_buffer_unref(b);return NULL;}
  return b;
}
static gboolean preserved(GstBuffer *a,GstBuffer *b,GstCaps *other,guint64 source,guint64 chosen){
  guint8 x[28],y[28];GstReferenceTimestampMeta *ra=one_ntp(a),*rb=one_ntp(b);
  GstReferenceTimestampMeta *oa=gst_buffer_get_reference_timestamp_meta(a,other),*ob=gst_buffer_get_reference_timestamp_meta(b,other);
  guint af=GST_BUFFER_FLAGS(a),bf=GST_BUFFER_FLAGS(b),diff=af^bf;
  guint bad=0;
  if(a==b)bad|=1u;
  if(gst_buffer_get_size(a)!=sizeof x||gst_buffer_get_size(b)!=sizeof y||
     gst_buffer_extract(a,0,x,sizeof x)!=sizeof x||gst_buffer_extract(b,0,y,sizeof y)!=sizeof y||memcmp(x,y,sizeof x))bad|=2u;
  if(!ra||!rb||ra->timestamp!=source||rb->timestamp!=chosen||ra->duration!=rb->duration||!gst_caps_is_equal(ra->reference,rb->reference))bad|=4u;
  if(!oa||!ob||oa->timestamp!=ob->timestamp||oa->duration!=ob->duration||!gst_caps_is_equal(oa->reference,ob->reference))bad|=8u;
  if(GST_BUFFER_PTS(a)!=GST_BUFFER_PTS(b)||GST_BUFFER_DTS(a)!=GST_BUFFER_DTS(b)||
     GST_BUFFER_DURATION(a)!=GST_BUFFER_DURATION(b)||GST_BUFFER_OFFSET(a)!=GST_BUFFER_OFFSET(b)||
     GST_BUFFER_OFFSET_END(a)!=GST_BUFFER_OFFSET_END(b))bad|=16u;
  /* GstBuffer memory bookkeeping is not a media flag: copy may clear TAG_MEMORY.
   * Preserve all other flag bits, and report the exact difference even on pass. */
  if(diff&~(guint)GST_BUFFER_FLAG_TAG_MEMORY)bad|=32u;
  printf("C545D_AU_PRESERVE_DETAIL,bad=%u,flags_before=%u,flags_after=%u,flags_xor=%u\n",bad,af,bf,diff);
  return bad==0;
}
#define CHECK(expr) do{if(!(expr)){fprintf(stderr,"C545D_AU_NATIVE_FAIL,line=%d\n",__LINE__);goto done;}}while(0)
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows"))return 2;
  gst_init(NULL,NULL);guint major,minor,micro,nano;gst_version(&major,&minor,&micro,&nano);
  GstCaps *domain=gst_caps_from_string("timestamp/x-ntp,host=(string)fixture"),*other=gst_caps_new_empty_simple("timestamp/x-driver");
  GstCaps *wrong=gst_caps_from_string("timestamp/x-ntp,host=(string)other");
  GstBuffer *in[5]={0},*next=NULL;Batch batch={0},rejected={0};
  Mapping a={1,7,10,0,10000000000ULL},b={1,7,11,0,10000225890ULL},maps[5];
  Tail prev={a,65533,0xffffe890u,1,9933333333ULL}; /* 2^32 - 6000 */
  guint created=0,freed=0,source_freed=0,negative=0;gboolean ok=FALSE;
  CHECK(major==1&&minor==28&&micro==8&&domain&&other&&wrong);
  for(guint i=0;i<5;i++){
    maps[i]=i<2?a:b;in[i]=packet(domain,other,(guint16)(65534u+i),0,66666668,i==4,maps[i].ref,i);
    CHECK(in[i]);gst_mini_object_weak_ref(GST_MINI_OBJECT(in[i]),finalized,&source_freed);
  }
  CHECK(transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&batch));
  CHECK(batch.n==5&&batch.tail.mapping.version==11&&batch.tail.ref==a.ref&&batch.tail.seq==2);
  for(guint i=0;i<5;i++)CHECK(preserved(in[i],batch.out[i],other,maps[i].ref,a.ref));
  guint64 ref;CHECK(project(&b,6000,&ref));
  next=packet(domain,other,3,6000,133333335,TRUE,ref,9);CHECK(next);
  CHECK(transact(&next,&b,1,&batch.tail,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));
  CHECK(preserved(next,rejected.out[0],other,ref,ref));clear(&rejected);
  /* Rollback all partial copy batches (0..4 outputs), not merely first failure. */
  for(guint i=0;i<5;i++){guint c=created,f=freed;
    CHECK(!transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,i,&created,&freed,&rejected));
    CHECK(!rejected.n&&created-c==i&&freed-f==i);negative++;
  }
  #define REJECT(expr) do{CHECK(!(expr));CHECK(!rejected.n);negative++;}while(0)
  REJECT(transact(in,maps,5,&prev,domain,500000,FALSE,TRUE,CAP,&created,&freed,&rejected));
  REJECT(transact(in,maps,5,&prev,domain,500000,TRUE,FALSE,CAP,&created,&freed,&rejected));
  REJECT(transact(in,maps,4,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));
  REJECT(transact(in,maps,5,&prev,domain,225889,TRUE,TRUE,CAP,&created,&freed,&rejected));
  REJECT(transact(in,maps,5,&prev,wrong,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));
  Mapping saved=maps[2];maps[2].version=9;
  REJECT(transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));maps[2]=saved;
  maps[2].ref++;REJECT(transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));maps[2]=saved;
  GstReferenceTimestampMeta *extra=gst_buffer_add_reference_timestamp_meta(in[2],domain,b.ref,GST_CLOCK_TIME_NONE);
  CHECK(extra);REJECT(transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));
  CHECK(gst_buffer_remove_meta(in[2],&extra->parent));
  GST_BUFFER_FLAG_SET(in[2],GST_BUFFER_FLAG_DISCONT);
  REJECT(transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));GST_BUFFER_FLAG_UNSET(in[2],GST_BUFFER_FLAG_DISCONT);
  GstBuffer *swap=in[1];in[1]=in[2];in[2]=swap;
  REJECT(transact(in,maps,5,&prev,domain,500000,TRUE,TRUE,CAP,&created,&freed,&rejected));swap=in[1];in[1]=in[2];in[2]=swap;
  for(guint i=0;i<5;i++)CHECK(preserved(in[i],batch.out[i],other,maps[i].ref,a.ref));
  clear(&batch);CHECK(created==freed&&source_freed==0);
  for(guint i=0;i<5;i++)gst_clear_buffer(&in[i]);
  CHECK(source_freed==5);
  printf("C545D_AU_NATIVE_BUFFER_PASS,negative=%u,copies=%u,freed=%u,source_freed=%u,payload_unchanged=1,other_meta=1,wrap=1,fixture_only=1\n",negative,created,freed,source_freed);
  ok=TRUE;
done:
  clear(&batch);clear(&rejected);for(guint i=0;i<5;i++)gst_clear_buffer(&in[i]);gst_clear_buffer(&next);
  if(domain)gst_caps_unref(domain);if(other)gst_caps_unref(other);if(wrong)gst_caps_unref(wrong);
  gst_deinit();return ok?0:3;
}
