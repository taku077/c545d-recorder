/* CI-only residual ownership observations. No object addresses or payloads.
 * Include after gst/gst.h. Use in a separately marked diagnostic arm;
 * tracer bookkeeping and snapshot allocations perturb process memory.
 */
#ifndef C545D_RECORD_RESIDUAL_CI_H
#define C545D_RECORD_RESIDUAL_CI_H
#include <gst/gst.h>
#include <gst/gsttracer.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  GstTracer *tracer;
  GHashTable *unknown_types;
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
     !g_signal_lookup("activity-start-tracking",G_OBJECT_TYPE(r->tracer))||
     !g_signal_lookup("activity-get-checkpoint",G_OBJECT_TYPE(r->tracer))||
     !g_signal_lookup("activity-stop-tracking",G_OBJECT_TYPE(r->tracer))){
    if(r->tracer)gst_object_unref(r->tracer);
    r->tracer=NULL;return FALSE;
  }
  r->unknown_types=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
  g_signal_emit_by_name(r->tracer,"activity-start-tracking");
  return TRUE;
}
static gboolean c545d_residual_objects(C545DResidual *r,guint index,guint *created_buffers,guint *removed_buffers){
  /* Never call get-live-objects during streaming: it transfers object
   * ownership. Activity checkpoints return only type names and addresses,
   * not references. Report counts only; no address or payload export.
   * Counts reflect tracer-observed activity, not exact live heap bytes. */
  const char *types[]={"GstBuffer","GstMemory","GstEvent","GstMessage",
    "GstCaps","GstSample","GstBufferList","GstQuery","GstPad","GstBufferPool"};
  const char *fields[]={"objects-created-list","objects-removed-list"};
  guint counts[2][G_N_ELEMENTS(types)+1]={{0}};
  guint totals[2]={0};
  GstStructure *snapshot=NULL;
  if(!r->tracer)return FALSE;
  g_signal_emit_by_name(r->tracer,"activity-get-checkpoint",&snapshot);
  if(!snapshot)return FALSE;
  for(guint direction=0;direction<2;direction++){
    const GValue *list=gst_structure_get_value(snapshot,fields[direction]);
    if(!list||!GST_VALUE_HOLDS_LIST(list)){
      gst_structure_free(snapshot);return FALSE;
    }
    totals[direction]=gst_value_list_get_size(list);
    if(totals[direction]>200000){gst_structure_free(snapshot);return FALSE;}
    for(guint i=0;i<totals[direction];i++){
      const GValue *v=gst_value_list_get_value(list,i);
      if(!GST_VALUE_HOLDS_STRUCTURE(v)){gst_structure_free(snapshot);return FALSE;}
      const GstStructure *row=gst_value_get_structure(v);
      const gchar *type=gst_structure_get_string(row,"type-name");
      if(!type){gst_structure_free(snapshot);return FALSE;}
      guint k;
      for(k=0;k<G_N_ELEMENTS(types);k++)if(!strcmp(type,types[k]))break;
      counts[direction][k]++;
      if(k==G_N_ELEMENTS(types)&&index<100){
        /* Only registered type identifiers; never object names or paths. */
        gsize len=strlen(type);
        if(!len||len>96||strspn(type,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_")!=len||
           (!g_hash_table_contains(r->unknown_types,type)&&g_hash_table_size(r->unknown_types)>=512)){
          gst_structure_free(snapshot);return FALSE;
        }
        gint64 *net=g_hash_table_lookup(r->unknown_types,type);
        if(!net){
          net=g_new0(gint64,1);
          g_hash_table_insert(r->unknown_types,g_strdup(type),net);
        }
        *net+=direction==0?1:-1;
      }
    }
  }
  gst_structure_free(snapshot);
  if(created_buffers)*created_buffers=counts[0][0];
  if(removed_buffers)*removed_buffers=counts[1][0];
  for(guint direction=0;direction<2;direction++){
    printf("C545D_RESIDUAL_ACTIVITY,index=%u,direction=%u,total=%u",index,direction,totals[direction]);
    for(guint k=0;k<G_N_ELEMENTS(counts[0]);k++)printf(",t%u=%u",k,counts[direction][k]);
    puts("");
  }
  if(index==10){
    GList *keys=g_hash_table_get_keys(r->unknown_types);
    keys=g_list_sort(keys,(GCompareFunc)g_strcmp0);
    guint rows=0;gint64 sum=0;
    for(GList *p=keys;p;p=p->next){
      const char *name=p->data;
      gint64 *net=g_hash_table_lookup(r->unknown_types,name);
      if(*net){
        printf("C545D_RESIDUAL_TYPE,name=%s,net=%lld\n",name,(long long)*net);
        sum+=*net;rows++;
      }
    }
    g_list_free(keys);
    printf("C545D_RESIDUAL_TYPE_TOTAL,rows=%u,net=%lld\n",rows,(long long)sum);
  }
  fflush(stdout);return TRUE;
}
/* Before pipeline creation: intentionally retain exactly one fixture buffer
 * across a checkpoint, then release it. Fail if instrumentation is blind. */
static gboolean c545d_residual_calibrate(C545DResidual *r){
  guint a=0,b=0,c=0,d=0;
  GstBuffer *buffer=gst_buffer_new();
  if(!buffer)return FALSE;
  gboolean ok=c545d_residual_objects(r,100,&a,&b);
  gst_buffer_unref(buffer);
  gboolean ok2=c545d_residual_objects(r,101,&c,&d);
  if(!ok||!ok2||a!=1||b!=0||c!=0||d!=1)return FALSE;
  puts("C545D_RESIDUAL_CALIBRATION,created=1,retained=1,removed=1");fflush(stdout);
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
  if(r->tracer){
    g_signal_emit_by_name(r->tracer,"activity-stop-tracking");
    gst_object_unref(r->tracer);
  }
  r->tracer=NULL;
  g_clear_pointer(&r->unknown_types,g_hash_table_destroy);
}
#endif
