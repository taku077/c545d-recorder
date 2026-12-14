/* Hosted full-entry fixture only. In gstappsink 1.28.9 render_common
 * updates queue status and unlocks the queue before calling new_sample.
 * Park the streaming task after enqueue #2. Never pull in the callback,
 * retain a sample, change capacity, or wait for another track in the owner
 * while holding an appsink lock. Callback refs can outlive owner cleanup. */
typedef struct {
  GMutex lock;
  GCond changed;
  GstAppSink *track[3];
  gint64 until;
  guint parked,target;
  gboolean released,failed;
} EntryBarrier;

static void entry_barrier_clear(gpointer data){
  EntryBarrier *b=data;
  g_cond_clear(&b->changed);
  g_mutex_clear(&b->lock);
}

static void entry_barrier_unref(gpointer data){
  g_atomic_rc_box_release_full(data,entry_barrier_clear);
}

static GstFlowReturn entry_arrival(GstAppSink *sink,gpointer data){
  EntryBarrier *b=data;
  g_mutex_lock(&b->lock);
  if(!b->released&&!b->failed){
    guint64 level=gst_app_sink_get_current_level_buffers(sink);
    guint target=b->target;
    if(level>=target){
      guint k=0;
      while(k<3&&sink!=b->track[k])k++;
      if(level!=target||k==3||(b->parked&(1u<<k)))b->failed=TRUE;
      else b->parked|=1u<<k;
      g_cond_broadcast(&b->changed);
      while(!b->released&&!b->failed&&target==b->target){
        if(!g_cond_wait_until(&b->changed,&b->lock,b->until)&&!b->released&&target==b->target){
          b->failed=TRUE;
          g_cond_broadcast(&b->changed);
        }
      }
    }
  }
  g_mutex_unlock(&b->lock);
  return GST_FLOW_OK;
}

static EntryBarrier *entry_barrier_arm(GstElement *sink[3]){
  EntryBarrier *b=g_atomic_rc_box_new0(EntryBarrier);
  GstAppSinkCallbacks cb={0};
  cb.new_sample=entry_arrival;
  g_mutex_init(&b->lock);
  g_cond_init(&b->changed);
  b->target=1;
  b->until=g_get_monotonic_time()+240000;
  for(guint k=0;k<3;k++)b->track[k]=GST_APP_SINK(sink[k]);
  for(guint k=0;k<3;k++)
    gst_app_sink_set_callbacks(b->track[k],&cb,g_atomic_rc_box_acquire(b),entry_barrier_unref);
  return b;
}

static gboolean entry_barrier_wait(EntryBarrier *b,gint64 until){
  g_mutex_lock(&b->lock);
  while(!b->failed&&b->parked!=7&&g_cond_wait_until(&b->changed,&b->lock,until)){}
  gboolean ready=!b->failed&&b->parked==7&&g_get_monotonic_time()<until;
  g_mutex_unlock(&b->lock);
  return ready;
}

static gboolean entry_barrier_release(EntryBarrier **slot){
  EntryBarrier *b=*slot;
  *slot=NULL;
  g_mutex_lock(&b->lock);
  gboolean ok=b->target==2&&b->parked==7&&!b->failed&&g_get_monotonic_time()<b->until;
  b->released=TRUE;
  g_cond_broadcast(&b->changed);
  g_mutex_unlock(&b->lock);
  fprintf(stderr,"C545D_ENTRY_BARRIER,parked=%u,pass=%u,publication=0\n",b->parked,(guint)ok);
  entry_barrier_unref(b);
  return ok;
}

/* One pre-fault rendezvous. The prospective injection is still a normal
 * pending owner. No fault, discarded sample or handoff clock yet. */
static gboolean entry_barrier_prime(EntryBarrier *b,guint64 levels[3]){
  gint64 start=g_get_monotonic_time();
  gboolean ok=entry_barrier_wait(b,start+80000);
  for(guint k=0;k<3;k++){
    levels[k]=gst_app_sink_get_current_level_buffers(b->track[k]);
    if(levels[k]!=1)ok=FALSE;
  }
  g_mutex_lock(&b->lock);
  gint64 elapsed=g_get_monotonic_time()-start;
  ok=ok&&!b->failed&&b->target==1&&elapsed<80000;
  guint mask=b->parked;
  if(ok){
    b->parked=0;
    b->target=2;
    g_cond_broadcast(&b->changed);
  }
  g_mutex_unlock(&b->lock);
  fprintf(stderr,"C545D_ENTRY_PRIME,mask=%u,pass=%u,elapsed_us=%llu,publication=0\n",
    mask,(guint)ok,(unsigned long long)elapsed);
  return ok;
}
