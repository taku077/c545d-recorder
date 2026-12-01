/* Private, bounded packet capture at rtpbin receive pads (CI only).
 * The capture clock is monotonic probe-entry time, not NIC arrival.
 * All bytes are copied into a fixed arena; disk writes after NULL only.
 * No camera, no credentials, no upload. */
#include <gst/gst.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <stdio.h>
#include <string.h>
#define CAP_BYTES (32u*1024u*1024u)
#define CAP_ROWS 32768u
#define CAP_TAPS 8u
typedef struct {guint64 ns;guint32 off,n;guint8 track,session,rtcp;} Row;
typedef struct Capture Capture;
typedef struct {Capture *c;GstPad *pad;gulong token;guint8 track,session,rtcp;} Tap;
struct Capture {GMutex lock;Row *rows;guint8 *bytes;guint n,used,ntaps,bad;guint64 start;Tap taps[CAP_TAPS];GstElement *manager[2];gulong added[2],new_manager[2];};
typedef struct {Capture *c;guint track;} Owner;
static void record(Tap *t,GstBuffer *b){
  guint64 now=gst_util_get_timestamp();
  Capture *c=t->c;
  if(!b)return;
  gsize n=gst_buffer_get_size(b);
  g_mutex_lock(&c->lock);
  if(!n||n>65536||c->n>=CAP_ROWS||n>CAP_BYTES-c->used||now<c->start){c->bad++;goto end;}
  if(gst_buffer_extract(b,0,c->bytes+c->used,n)!=n){c->bad++;goto end;}
  Row *r=&c->rows[c->n++];*r=(Row){now-c->start,c->used,(guint32)n,t->track,t->session,t->rtcp};
  c->used+=(guint)n;
end:g_mutex_unlock(&c->lock);
}
static GstPadProbeReturn probe(GstPad *pad,GstPadProbeInfo *info,gpointer d){
  (void)pad;Tap *t=d;
  if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER)record(t,GST_PAD_PROBE_INFO_BUFFER(info));
  else if(GST_PAD_PROBE_INFO_TYPE(info)&GST_PAD_PROBE_TYPE_BUFFER_LIST){
    GstBufferList *l=GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    if(l)for(guint i=0;i<gst_buffer_list_length(l);i++)record(t,gst_buffer_list_get(l,i));
  }
  return GST_PAD_PROBE_OK;
}
static void attach(Owner *o,GstPad *pad){
  const gchar *name=GST_PAD_NAME(pad),*tail=NULL;guint8 rtcp=0;
  if(g_str_has_prefix(name,"recv_rtp_sink_"))tail=name+strlen("recv_rtp_sink_");
  else if(g_str_has_prefix(name,"recv_rtcp_sink_")){tail=name+strlen("recv_rtcp_sink_");rtcp=1;}
  else return;
  Capture *c=o->c;g_mutex_lock(&c->lock);
  if(strcmp(tail,"0")&&strcmp(tail,"1")){c->bad++;goto end;}
  guint8 session=(guint8)(tail[0]-'0');
  for(guint i=0;i<c->ntaps;i++){
    Tap *t=&c->taps[i];
    if(t->pad==pad)goto end;
    if(t->track==o->track&&t->session==session&&t->rtcp==rtcp){c->bad++;goto end;}
  }
  if(c->ntaps==CAP_TAPS){c->bad++;goto end;}
  Tap *t=&c->taps[c->ntaps++];*t=(Tap){c,gst_object_ref(pad),0,(guint8)o->track,session,rtcp};
  t->token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,probe,t,NULL);
  if(!t->token)c->bad++;
end:g_mutex_unlock(&c->lock);
}
static void added(GstElement *m,GstPad *pad,gpointer d){(void)m;attach(d,pad);}
static gboolean existing(GstElement *m,GstPad *pad,gpointer d){(void)m;attach(d,pad);return TRUE;}
static void manager(GstElement *src,GstElement *m,gpointer d){
  (void)src;Owner *o=d;Capture *c=o->c;
  g_mutex_lock(&c->lock);
  if(c->manager[o->track]){c->bad++;g_mutex_unlock(&c->lock);return;}
  c->manager[o->track]=gst_object_ref(m);
  c->added[o->track]=g_signal_connect(m,"pad-added",G_CALLBACK(added),o);
  g_mutex_unlock(&c->lock);
  gst_element_foreach_sink_pad(m,existing,o);
}
static gboolean save(Capture *c,const gchar *path){
  FILE *f=NULL;if(fopen_s(&f,path,"wb")||!f)return FALSE;
  gboolean ok=fwrite("C54PKT01",1,8,f)==8;
  for(guint i=0;ok&&i<c->n;i++){
    Row *r=&c->rows[i];guint8 h[16]={0};
    GST_WRITE_UINT64_LE(h,r->ns);GST_WRITE_UINT32_LE(h+8,r->n);
    h[12]=r->track;h[13]=r->session;h[14]=r->rtcp;
    ok=fwrite(h,1,sizeof h,f)==sizeof h&&fwrite(c->bytes+r->off,1,r->n,f)==r->n;
  }
  return fclose(f)==0&&ok;
}
int main(int argc,char **argv){
  if(argc!=2||g_strcmp0(g_getenv("GITHUB_ACTIONS"),"true")||g_strcmp0(g_getenv("RUNNER_OS"),"Windows")||g_strcmp0(g_getenv("RUNNER_ENVIRONMENT"),"github-hosted"))return 3;
  gst_init(NULL,NULL);
  Capture c={0};g_mutex_init(&c.lock);c.bytes=g_malloc(CAP_BYTES);c.rows=g_new0(Row,CAP_ROWS);
  Owner owner[2]={{&c,0},{&c,1}};
  GstElement *src[2]={0};GstBus *bus=NULL;GError *err=NULL;
  gboolean ok=FALSE,stopped=FALSE;
  GstElement *p=gst_parse_launch(
    "rtspsrc location=rtsp://127.0.0.1:554/stream1 protocols=tcp latency=750 name=wide "
    "wide. ! application/x-rtp,media=video ! fakesink sync=false async=false "
    "wide. ! application/x-rtp,media=audio ! fakesink sync=false async=false "
    "rtspsrc location=rtsp://127.0.0.1:554/stream6 protocols=tcp latency=750 name=tele "
    "tele. ! application/x-rtp,media=video ! fakesink sync=false async=false "
    "tele. ! application/x-rtp,media=audio ! fakesink sync=false async=false",&err);
  if(!p||err)goto done;
  for(guint k=0;k<2;k++){
    src[k]=gst_bin_get_by_name(GST_BIN(p),k?"tele":"wide");
    if(!src[k])goto done;
    c.new_manager[k]=g_signal_connect(src[k],"new-manager",G_CALLBACK(manager),&owner[k]);
  }
  bus=gst_element_get_bus(p);c.start=gst_util_get_timestamp();
  if(gst_element_set_state(p,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)goto done;
  /* No waits in pad callbacks. Finite wall deadline independent of media. */
  guint64 end=c.start+20*GST_SECOND;
  while(gst_util_get_timestamp()<end){
    GstMessage *m=gst_bus_timed_pop_filtered(bus,100*GST_MSECOND,GST_MESSAGE_ERROR|GST_MESSAGE_EOS);
    if(m){gst_message_unref(m);goto done;}
  }
  ok=TRUE;
done:
  if(p){gst_element_set_state(p,GST_STATE_NULL);
    stopped=gst_element_get_state(p,NULL,NULL,10*GST_SECOND)==GST_STATE_CHANGE_SUCCESS;}
  /* If threads are not quiescent, process exit owns cleanup. Never free live taps. */
  if(p&&!stopped)return 4;
  for(guint k=0;k<2;k++){
    if(src[k]&&c.new_manager[k])g_signal_handler_disconnect(src[k],c.new_manager[k]);
    if(c.manager[k]&&c.added[k])g_signal_handler_disconnect(c.manager[k],c.added[k]);
  }
  for(guint i=0;i<c.ntaps;i++){Tap *t=&c.taps[i];if(t->token)gst_pad_remove_probe(t->pad,t->token);gst_object_unref(t->pad);}
  for(guint k=0;k<2;k++){if(c.manager[k])gst_object_unref(c.manager[k]);if(src[k])gst_object_unref(src[k]);}
  if(bus)gst_object_unref(bus);if(p)gst_object_unref(p);if(err)g_error_free(err);
  ok=ok&&c.ntaps==CAP_TAPS&&!c.bad&&c.n&&save(&c,argv[1]);
  g_print("C545D_PACKET_CAPTURE,ok=%u,taps=%u,rows=%u,payload_bytes=%u,overflow_or_invalid=%u,arena_bytes=%u,publication=0\n",ok,c.ntaps,c.n,c.used,c.bad,CAP_BYTES);
  g_free(c.rows);g_free(c.bytes);g_mutex_clear(&c.lock);return ok?0:1;
}
