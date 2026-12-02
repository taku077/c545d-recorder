/* CI-only observation: classify reference metadata at four receiver
 * boundaries. No timestamp mutation, selection, or media publication.
 * Each tap has one streaming writer; read counters only after NULL. */
#include <gst/gst.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <string.h>
typedef enum {REF_NONE,REF_INVALID,REF_MIXED,REF_OTHER,REF_ONE,REF_EXACT,REF_DURATION,REF_CONFLICT,REF_TYPES} RefKind;
static const char *kind_name[]={"none","invalid","mixed_domain","other_domain","single_ntp","exact_duplicate","duration_conflict","time_conflict"};
typedef struct {RefKind kind;guint count;guint64 span,lo,hi;} RefInfo;
static RefInfo classify_ref(GstBuffer *b){
  RefInfo r={REF_NONE,0,0};
  gpointer it=NULL;GstMeta *m;GstReferenceTimestampMeta *first=NULL;
  guint64 lo=GST_CLOCK_TIME_NONE,hi=0;
  gboolean invalid=FALSE,mixed=FALSE,duration=FALSE,ntp=FALSE;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;r.count++;
    gboolean caps_ok=v->reference&&gst_caps_get_size(v->reference)==1&&gst_caps_is_fixed(v->reference);
    if(!caps_ok||!v->timestamp||!GST_CLOCK_TIME_IS_VALID(v->timestamp))invalid=TRUE;
    else{lo=MIN(lo,v->timestamp);hi=MAX(hi,v->timestamp);}
    if(!first){first=v;ntp=caps_ok&&gst_structure_has_name(gst_caps_get_structure(v->reference,0),"timestamp/x-ntp");}
    else{
      if(!first->reference||!v->reference||!gst_caps_is_equal(first->reference,v->reference))mixed=TRUE;
      if(first->duration!=v->duration)duration=TRUE;
    }
  }
  if(!r.count)return r;
  if(invalid)r.kind=REF_INVALID;
  else if(mixed)r.kind=REF_MIXED;
  else if(!ntp)r.kind=REF_OTHER;
  else if(r.count==1)r.kind=REF_ONE;
  else if(hi!=lo)r.kind=REF_CONFLICT;
  else if(duration)r.kind=REF_DURATION;
  else r.kind=REF_EXACT;
  if(!invalid&&!mixed&&hi>=lo){r.span=hi-lo;r.lo=lo;r.hi=hi;}
  return r;
}
static gboolean test_case(GstCaps *a,GstCaps *b,guint64 t,guint64 d,RefKind want){
  GstBuffer *buf=gst_buffer_new();if(!buf)return FALSE;
  gboolean ok=TRUE;
  if(a)ok=gst_buffer_add_reference_timestamp_meta(buf,a,10*GST_SECOND,40000000u)!=NULL;
  if(ok&&b)ok=gst_buffer_add_reference_timestamp_meta(buf,b,t,d)!=NULL;
  RefInfo got=classify_ref(buf);
  ok=ok&&got.kind==want&&got.count==(guint)((a!=NULL)+(b!=NULL));
  gst_buffer_unref(buf);return ok;
}
static gboolean selftest(void){
  GstCaps *a=gst_caps_from_string("timestamp/x-ntp"),*b=gst_caps_from_string("timestamp/x-ntp,host=(string)other"),*p=gst_caps_from_string("timestamp/x-ptp,domain=(int)1");
  gboolean ok=a&&b&&p&&
    test_case(NULL,NULL,0,0,REF_NONE)&&
    test_case(a,NULL,0,0,REF_ONE)&&
    test_case(a,a,10*GST_SECOND,40000000u,REF_EXACT)&&
    test_case(a,a,10*GST_SECOND+30000,40000000u,REF_CONFLICT)&&
    test_case(a,a,10*GST_SECOND,GST_CLOCK_TIME_NONE,REF_DURATION)&&
    test_case(a,b,10*GST_SECOND,40000000u,REF_MIXED)&&
    test_case(a,p,10*GST_SECOND,40000000u,REF_MIXED)&&
    test_case(p,NULL,0,0,REF_OTHER);
  if(a)gst_caps_unref(a);if(b)gst_caps_unref(b);if(p)gst_caps_unref(p);
  if(ok)g_print("C545D_REF_STAGE_SELFTEST_PASS,cases=8,mutation=0,publication=0\n");
  return ok;
}
/* A bounded, read-only evidence join. A matching PTS alone is not
 * sufficient: require one completed contiguous RTP timestamp/SSRC
 * group, and the exact extrema of its reference metadata. */
#define GROUP_SLOTS 32u
typedef struct {
  guint32 ssrc,tick;guint16 first,last;guint packets;
  guint64 pts,lo,hi;
  gboolean active,complete,valid;
} PacketGroup;
typedef struct {
  PacketGroup cur,closed[GROUP_SLOTS];guint next;
  guint64 groups,invalid,evicted,matched,unmatched,conflicts,exact_extrema,ambiguous;
} GroupAudit;
static void packet_group(GroupAudit *a,GstBuffer *b){
  GstRTPBuffer rtp=GST_RTP_BUFFER_INIT;
  if(!gst_rtp_buffer_map(b,GST_MAP_READ,&rtp)){a->invalid++;return;}
  guint32 ssrc=gst_rtp_buffer_get_ssrc(&rtp),tick=gst_rtp_buffer_get_timestamp(&rtp);
  guint16 seq=gst_rtp_buffer_get_seq(&rtp);
  gboolean marker=gst_rtp_buffer_get_marker(&rtp);
  gst_rtp_buffer_unmap(&rtp);
  guint64 pts=GST_BUFFER_PTS(b);RefInfo r=classify_ref(b);
  PacketGroup *g=&a->cur;
  if(!g->active||g->ssrc!=ssrc||g->tick!=tick){
    if(g->active){a->invalid++;memset(g,0,sizeof *g);}
    *g=(PacketGroup){.ssrc=ssrc,.tick=tick,.first=seq,.last=seq,.pts=pts,.lo=GST_CLOCK_TIME_NONE,.active=TRUE,.valid=TRUE};
  }else if(g->packets&&(guint16)(g->last+1)!=seq)g->valid=FALSE;
  if(!GST_CLOCK_TIME_IS_VALID(pts)||pts!=g->pts||r.kind!=REF_ONE)g->valid=FALSE;
  if(g->packets==G_MAXUINT)g->valid=FALSE;else g->packets++;
  g->last=seq;
  if(r.kind==REF_ONE){g->lo=MIN(g->lo,r.lo);g->hi=MAX(g->hi,r.hi);}
  if(marker){
    g->complete=TRUE;a->groups++;
    if(!g->valid)a->invalid++;
    if(a->closed[a->next].active)a->evicted++;
    a->closed[a->next]=*g;a->next=(a->next+1)%GROUP_SLOTS;
    memset(g,0,sizeof *g);
  }
}
static void match_group(GroupAudit *a,GstBuffer *b,RefInfo r,guint track){
  guint hits=0,index=0;
  for(guint i=0;i<GROUP_SLOTS;i++)if(a->closed[i].active&&a->closed[i].pts==GST_BUFFER_PTS(b)){hits++;index=i;}
  if(r.kind==REF_CONFLICT)a->conflicts++;
  if(hits!=1){a->unmatched++;if(hits>1)a->ambiguous++;return;}
  PacketGroup g=a->closed[index];a->closed[index].active=FALSE;
  if(!g.valid||!g.complete){a->unmatched++;return;}
  a->matched++;
  if(r.kind==REF_CONFLICT){
    gboolean exact=g.lo==r.lo&&g.hi==r.hi&&g.hi>g.lo;
    a->exact_extrema+=exact;
    if(a->conflicts<=32)g_print("C545D_REF_GROUP_CONFLICT,track=%u,tick=%u,packets=%u,packet_span_ns=%" G_GUINT64_FORMAT ",output_span_ns=%" G_GUINT64_FORMAT ",extrema_equal=%u,publication=0\n",track,g.tick,g.packets,g.hi-g.lo,r.span,exact);
  }
}

typedef struct {guint track,stage;guint64 rows,kind[REF_TYPES],max_span;guint max_count,events;GroupAudit *audit;} Tap;
static void observe(Tap *t,GstBuffer *b){
  if(!b)return;
  RefInfo r=classify_ref(b);t->kind[r.kind]++;t->rows++;
  if(t->audit&&t->stage==0)packet_group(t->audit,b);
  if(t->audit&&t->stage==1)match_group(t->audit,b,r,t->track);
  t->max_span=MAX(t->max_span,r.span);t->max_count=MAX(t->max_count,r.count);
  /* Finite anomaly evidence; no caps text, payload, or retained references. */
  if(r.count>1&&t->events<32){
    g_print("C545D_REF_STAGE_EVENT,track=%u,stage=%u,row=%" G_GUINT64_FORMAT ",pts_ns=%" G_GUINT64_FORMAT ",kind=%s,count=%u,span_ns=%" G_GUINT64_FORMAT ",publication=0\n",t->track,t->stage,t->rows-1,GST_BUFFER_PTS(b),kind_name[r.kind],r.count,r.span);
    t->events++;
  }
}
static GstPadProbeReturn inspect(GstPad *pad,GstPadProbeInfo *info,gpointer data){
  (void)pad;Tap *t=data;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)observe(t,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)observe(t,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static gboolean attach(GstElement *p,const char *element,const char *pad_name,Tap *t){
  GstElement *e=gst_bin_get_by_name(GST_BIN(p),element);
  GstPad *pad=e?gst_element_get_static_pad(e,pad_name):NULL;
  gulong token=pad?gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,inspect,t,NULL):0;
  if(pad)gst_object_unref(pad);if(e)gst_object_unref(e);return token!=0;
}
int main(void){
  if(g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||
     g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  const gchar *mode=g_getenv("C545D_CI_REF_MODE");
  if(g_strcmp0(mode,"auto")&&g_strcmp0(mode,"none"))return 3;
  gst_init(NULL,NULL);if(!selftest())return 5;
  gchar *desc=g_strdup_printf(
    "rtspsrc name=w location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=200 buffer-mode=%s add-reference-timestamp-meta=true "
    "w. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay name=d0 ! h264parse name=p0 ! video/x-h264,stream-format=byte-stream,alignment=au ! avdec_h264 name=c0 ! fakesink sync=false async=false "
    "w. ! application/x-rtp,media=audio,encoding-name=PCMA ! rtppcmadepay name=d2 ! alawdec name=c2 ! fakesink sync=false async=false "
    "rtspsrc name=t location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=200 buffer-mode=%s add-reference-timestamp-meta=true "
    "t. ! application/x-rtp,media=video,encoding-name=H264 ! rtph264depay name=d1 ! h264parse name=p1 ! video/x-h264,stream-format=byte-stream,alignment=au ! avdec_h264 name=c1 ! fakesink sync=false async=false "
    "t. ! application/x-rtp,media=audio ! fakesink sync=false async=false",mode,mode);
  GError *err=NULL;GstElement *p=gst_parse_launch(desc,&err);g_free(desc);
  Tap taps[3][4]={0};GroupAudit audit[2]={0};GstBus *bus=NULL;gboolean ok=FALSE;
  if(!p||err)goto done;
  for(guint k=0;k<3;k++)for(guint s=0;s<4;s++){
    if(k==2&&s==2)continue;
    Tap *t=&taps[k][s];t->track=k;t->stage=s;
    if(k<2&&s<2)t->audit=&audit[k];
    gchar name[3]={(s<2?'d':s==2?'p':'c'),(gchar)('0'+k),0};
    if(!attach(p,name,s==0?"sink":"src",t))goto done;
  }
  bus=gst_element_get_bus(p);if(!bus||gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  gint64 deadline=g_get_monotonic_time()+45*G_TIME_SPAN_SECOND;
  while(g_get_monotonic_time()<deadline){
    GstMessage *m=gst_bus_timed_pop_filtered(bus,100*GST_MSECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(m){gst_message_unref(m);goto done;}
  }
  ok=TRUE;
done:
  if(p){gst_element_set_state(p,GST_STATE_NULL);if(gst_element_get_state(p,NULL,NULL,10*GST_SECOND)!=GST_STATE_CHANGE_SUCCESS)return 4;}
  guint stages=0;
  for(guint k=0;k<3;k++)for(guint s=0;s<4;s++){
    if(k==2&&s==2)continue;
    Tap *t=&taps[k][s];guint64 sum=0;
    for(guint z=0;z<REF_TYPES;z++)sum+=t->kind[z];
    if(sum!=t->rows||t->rows<(k==2?1000:600))ok=FALSE;
    if(t->rows)stages++;
    g_print("C545D_REF_STAGE,track=%u,stage=%u,rows=%" G_GUINT64_FORMAT,k,s,t->rows);
    for(guint z=0;z<REF_TYPES;z++)g_print(",%s=%" G_GUINT64_FORMAT,kind_name[z],t->kind[z]);
    g_print(",max_count=%u,max_same_domain_span_ns=%" G_GUINT64_FORMAT ",publication=0\n",t->max_count,t->max_span);
  }
  for(guint k=0;k<2;k++){
    GroupAudit *a=&audit[k];
    if(a->matched+a->unmatched!=taps[k][1].rows||a->conflicts!=taps[k][1].kind[REF_CONFLICT]||a->exact_extrema>a->conflicts)ok=FALSE;
    g_print("C545D_REF_GROUP_SUMMARY,track=%u,groups=%" G_GUINT64_FORMAT ",invalid=%" G_GUINT64_FORMAT ",evicted=%" G_GUINT64_FORMAT ",matched=%" G_GUINT64_FORMAT ",unmatched=%" G_GUINT64_FORMAT ",ambiguous=%" G_GUINT64_FORMAT ",conflicts=%" G_GUINT64_FORMAT ",exact_extrema=%" G_GUINT64_FORMAT ",publication=0\n",k,a->groups,a->invalid,a->evicted,a->matched,a->unmatched,a->ambiguous,a->conflicts,a->exact_extrema);
  }
  g_print("C545D_REF_STAGE_RESULT,ok=%u,mode=%s,stages=%u,seconds=45,mutation=0,qualification=0,publication=0\n",ok,mode,stages);
  if(bus)gst_object_unref(bus);if(p)gst_object_unref(p);if(err)g_error_free(err);return ok?0:1;
}
