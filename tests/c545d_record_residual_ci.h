/* CI-only residual ownership observations. No object addresses or payloads.
 * Include after gst/gst.h. Use in a separately marked diagnostic arm;
 * tracer bookkeeping and snapshot allocations perturb process memory.
 */
#ifndef C545D_RECORD_RESIDUAL_CI_H
#define C545D_RECORD_RESIDUAL_CI_H
#include <gst/gst.h>
#include <gst/gsttracerutils.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  GstTracer *tracer;
} C545DResidual;

static gboolean c545d_residual_open(C545DResidual *r){
  GList *list=gst_tracing_get_active_tracers();
  guint found=0;
  for(GList *p=list;p;p=p->next){
    if(!strcmp(G_OBJECT_TYPE_NAME(p->data),"GstLeaksTracer")){
      found++;
      if(!r->tracer)r->tracer=gst_object_ref(p->data);
    }
  }
  g_list_free_full(list,(GDestroyNotify)gst_object_unref);
  if(found!=1||!r->tracer||
     !g_signal_lookup("get-live-objects",G_OBJECT_TYPE(r->tracer))){
    if(r->tracer)gst_object_unref(r->tracer);
    r->tracer=NULL;return FALSE;
  }
  return TRUE;
}
static gboolean c545d_residual_objects(C545DResidual *r,guint index){
  /* Count exact type names, including an explicit unknown bucket.
   * This is a census of objects visible to the tracer, not all allocations. */
  const char *types[]={"GstBuffer","GstMemory","GstEvent","GstMessage",
    "GstCaps","GstSample","GstBufferList","GstQuery","GstPad","GstBufferPool"};
  guint counts[G_N_ELEMENTS(types)+1]={0};
  GstStructure *snapshot=NULL;
  if(!r->tracer)return FALSE;
  g_signal_emit_by_name(r->tracer,"get-live-objects",&snapshot);
  if(!snapshot)return FALSE;
  const GValue *list=gst_structure_get_value(snapshot,"live-objects-list");
  if(!list||!GST_VALUE_HOLDS_LIST(list)){
    gst_structure_free(snapshot);return FALSE;
  }
  guint total=gst_value_list_get_size(list);
  if(total>200000){gst_structure_free(snapshot);return FALSE;}
  for(guint i=0;i<total;i++){
    const GValue *v=gst_value_list_get_value(list,i);
    if(!GST_VALUE_HOLDS_STRUCTURE(v)){gst_structure_free(snapshot);return FALSE;}
    const GstStructure *row=gst_value_get_structure(v);
    const gchar *type=gst_structure_get_string(row,"type-name");
    if(!type){gst_structure_free(snapshot);return FALSE;}
    guint k;
    for(k=0;k<G_N_ELEMENTS(types);k++)if(!strcmp(type,types[k]))break;
    counts[k]++;
  }
  gst_structure_free(snapshot);
  printf("C545D_RESIDUAL_OBJECTS,index=%u,total=%u",index,total);
  for(guint k=0;k<G_N_ELEMENTS(counts);k++)printf(",t%u=%u",k,counts[k]);
  puts("");fflush(stdout);
  return TRUE;
}
static gboolean c545d_residual_queues(GstElement *pipeline,guint index){
  if(!GST_IS_BIN(pipeline))return FALSE;
  /* Only the seven explicitly named production-equivalent queues.
   * No topology changes or extra refs retained between snapshots. */
  const char *names[]={"ci_q_out","ci_q_wide_rtp","ci_q_tele_rtp",
    "ci_q_wide_raw","ci_q_tele_raw","ci_q_audio","ci_q_discard"};
  guint64 sum_bytes=0,sum_buffers=0;
  for(guint k=0;k<G_N_ELEMENTS(names);k++){
    GstElement *q=gst_bin_get_by_name(GST_BIN(pipeline),names[k]);
    if(!q)return FALSE;
    guint buffers=0,bytes=0,max_buffers=0,max_bytes=0;
    guint64 time=0,max_time=0;
    g_object_get(q,"current-level-buffers",&buffers,"current-level-bytes",&bytes,
      "current-level-time",&time,"max-size-buffers",&max_buffers,
      "max-size-bytes",&max_bytes,"max-size-time",&max_time,NULL);
    gst_object_unref(q);
    sum_bytes+=bytes;sum_buffers+=buffers;
    printf("C545D_RESIDUAL_QUEUE,index=%u,id=%u,buffers=%u,bytes=%u,ns=%llu,max_buffers=%u,max_bytes=%u,max_ns=%llu\n",
      index,k,buffers,bytes,(unsigned long long)time,max_buffers,max_bytes,(unsigned long long)max_time);
  }
  printf("C545D_RESIDUAL_QUEUE_TOTAL,index=%u,queues=%u,buffers=%llu,bytes=%llu\n",
    index,(unsigned)G_N_ELEMENTS(names),(unsigned long long)sum_buffers,(unsigned long long)sum_bytes);
  fflush(stdout);return TRUE;
}
static void c545d_residual_close(C545DResidual *r){
  if(r->tracer)gst_object_unref(r->tracer);
  r->tracer=NULL;
}
#endif
