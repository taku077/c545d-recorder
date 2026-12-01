/* CI-only shadow repair of actual held buffer headers. All original
 * buffers remain owned by capture; shadow never reaches a live output.
 * Receiver continuity is not independent clock evidence. */
static gboolean refs(GstBuffer *b,guint64 *lo,guint64 *hi,guint *n){
  NtpAudit audit;audit_ntp(b,&audit);
  if(!audit.count||audit.count>2||audit.invalid||audit.caps_diff||audit.duration_diff)return FALSE;
  *lo=GST_CLOCK_TIME_NONE;*hi=0;*n=audit.count;
  gpointer it=NULL;GstMeta *m;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
    if(is_ntp_meta(v)){*lo=MIN(*lo,v->timestamp);*hi=MAX(*hi,v->timestamp);}
  }
  return *lo>0&&*hi<G_MAXINT64;
}
static GstBuffer *shadow_ref(GstBuffer *in,guint64 chosen){
  guint64 lo,hi;guint n;
  if(!refs(in,&lo,&hi,&n)||!chosen||chosen>=G_MAXINT64)return NULL;
  GstBuffer *b=gst_buffer_copy(in);
  if(!b)return NULL;
  gpointer it=NULL;GstMeta *m;GstReferenceTimestampMeta *first=NULL;
  while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE))){
    GstReferenceTimestampMeta *v=(GstReferenceTimestampMeta*)m;
    if(!is_ntp_meta(v))continue;
    /* Unknown per-timestamp information cannot be silently rewritten. */
    if(v->info)goto fail;
    if(!first)first=v;
  }
  if(!first)goto fail;
  first->timestamp=chosen;
  if(n==2){
    it=NULL;
    while((m=gst_buffer_iterate_meta_filtered(b,&it,GST_REFERENCE_TIMESTAMP_META_API_TYPE)))
      if(is_ntp_meta((GstReferenceTimestampMeta*)m)&&m!=(GstMeta*)first)break;
    if(!m||!gst_buffer_remove_meta(b,m))goto fail;
  }
  guint64 a,c;guint count;
  if(!refs(b,&a,&c,&count)||count!=1||a!=chosen||c!=chosen||
     !refs(in,&a,&c,&count)||a!=lo||c!=hi||count!=n||
     GST_BUFFER_PTS(b)!=GST_BUFFER_PTS(in)||GST_BUFFER_DTS(b)!=GST_BUFFER_DTS(in)||
     GST_BUFFER_DURATION(b)!=GST_BUFFER_DURATION(in)||GST_BUFFER_FLAGS(b)!=GST_BUFFER_FLAGS(in)||
     GST_BUFFER_OFFSET(b)!=GST_BUFFER_OFFSET(in)||GST_BUFFER_OFFSET_END(b)!=GST_BUFFER_OFFSET_END(in)||
     gst_buffer_n_memory(b)!=gst_buffer_n_memory(in)||gst_buffer_get_size(b)!=gst_buffer_get_size(in))goto fail;
  for(guint i=0;i<gst_buffer_n_memory(in);i++)
    if(gst_buffer_peek_memory(b,i)!=gst_buffer_peek_memory(in,i))goto fail;
  return b;
fail:
  gst_buffer_unref(b);return NULL;
}
static gboolean shadow_plan(Input x[TRACKS],Input shadow[TRACKS],Attr *a,SrState *state,const guint64 raw[N]){
  SrRow sr[SR_CAP];guint n=0;
  AttrRow markers[256];guint nm=0;
  g_mutex_lock(&state->lock);
  gboolean valid=state->total<=SR_CAP&&!state->invalid&&!state->failed;
  if(valid)for(guint64 i=0;i<state->total;i++)if(state->rows[i].session==0)sr[n++]=state->rows[i];
  g_mutex_unlock(&state->lock);
  g_mutex_lock(&a->lock);
  valid=valid&&!a->marker_overflow;nm=a->marker_count;
  memcpy(markers,a->markers,nm*sizeof *markers);
  g_mutex_unlock(&a->lock);
  if(!valid||n<2||n>SR_CAP)return FALSE;
  for(guint i=1;i<n;i++)if(sr[i].ssrc!=sr[0].ssrc||
    !(guint32)(sr[i].tick-sr[i-1].tick)||(guint32)(sr[i].tick-sr[i-1].tick)>900000u||sr[i].ntp<=sr[i-1].ntp)return FALSE;
  for(guint k=0;k<TRACKS;k++){
    if(x[k].n!=count(k)||!x[k].caps)return FALSE;
    shadow[k].caps=gst_caps_ref(x[k].caps);
    for(guint i=0;i<x[k].n;i++)shadow[k].b[shadow[k].n++]=gst_buffer_ref(x[k].b[i]);
  }
  guint active=G_MAXUINT,suspect=G_MAXUINT,changed=0,prev=G_MAXUINT;
  for(guint i=prefix(1);i<count(1);i++){
    guint idx=G_MAXUINT,hits=0;guint64 lo,hi;guint nr;
    if(!refs(x[1].b[i],&lo,&hi,&nr))return FALSE;
    for(guint j=0;j<nm;j++)if(markers[j].pts==raw[i]&&markers[j].ssrc==sr[0].ssrc){
      idx=j;hits++;
    }
    if(hits!=1)return FALSE;
    AttrRow *m=&markers[idx];
    if(m->ref!=lo&&m->ref!=hi)return FALSE;
    if(prev!=G_MAXUINT&&(idx!=prev+1||(guint32)(m->tick-markers[prev].tick)!=6000u||
        !(guint16)(m->seq-markers[prev].seq)||(guint16)(m->seq-markers[prev].seq)>128u))return FALSE;
    prev=idx;
    guint gen=G_MAXUINT,match=0;guint64 projections[SR_CAP]={0};
    for(guint j=0;j<n;j++)if(sr_project(&sr[j],m->tick,&projections[j])&&projections[j]==m->ref){gen=j;match++;}
    if(match!=1)return FALSE;
    if(active==G_MAXUINT){if(nr!=1)return FALSE;active=gen;}
    /* A mixed AU can have a marker still matching the earlier report.
     * Require exact old/new candidates, never merely a numerical span. */
    guint target=gen;
    if(nr==2){
      if(active+1>=n||!projections[active]||!projections[active+1]||
         MIN(projections[active],projections[active+1])!=lo||
         MAX(projections[active],projections[active+1])!=hi)return FALSE;
      target=active+1;
    }
    if(suspect==G_MAXUINT&&target!=active){
      if(target!=active+1||idx<3||!projections[active])return FALSE;
      if(rt_distance(projections[target],projections[active])>500000u){
        for(guint j=idx-3;j<idx;j++){
          guint64 p;AttrRow *v=&markers[j],*next=&markers[j+1];
          if(v->ssrc!=m->ssrc||!sr_project(&sr[active],v->tick,&p)||p!=v->ref||
             (guint32)(next->tick-v->tick)!=6000u||!(guint16)(next->seq-v->seq)||
             (guint16)(next->seq-v->seq)>128u)return FALSE;
        }
        guint64 prediction=markers[idx-1].ref+gst_util_uint64_scale(6000,GST_SECOND,90000);
        if(rt_distance(projections[active],prediction)>500000u||
           rt_distance(projections[target],prediction)<=500000u)return FALSE;
        suspect=target;
      }else{
        if(nr!=1)return FALSE;
        active=target;
      }
    }
    if(suspect==G_MAXUINT)continue;
    if(target!=suspect||!projections[active]||!projections[suspect]||
       rt_distance(projections[active],projections[suspect])<=500000u)return FALSE;
    if(nr==1&&m->ref!=projections[suspect])return FALSE;
    GstBuffer *copy=shadow_ref(x[1].b[i],projections[active]);
    if(!copy)return FALSE;
    gst_buffer_unref(shadow[1].b[i]);shadow[1].b[i]=copy;changed++;
    g_print("C545D_SHADOW_ROW,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",old_ns=%" G_GUINT64_FORMAT ",suspect_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT "\n",
      i,m->ssrc,m->tick,m->seq,raw[i],m->ref,projections[suspect],projections[active]);
  }
  if(!changed)return FALSE;
  g_print("C545D_SHADOW_PLAN,changed=%u,rows=440,publication=0\n",changed);
  return TRUE;
}

/* Narrow left small-span normalization. Exact complete RTP-group proof
 * captured at depay, exact two distinct SR projections, previous marker
 * continuity, original buffer unchanged. Not independent clock truth. */
static gboolean shadow_left_small(Input x[TRACKS],Input shadow[TRACKS],Attr *a,SrState *state,const guint64 raw[N]){
  SrRow sr[SR_CAP];guint n=0;
  g_mutex_lock(&state->lock);
  gboolean valid=state->total<=SR_CAP&&!state->invalid&&!state->failed;
  if(valid)for(guint64 i=0;i<state->total;i++)if(state->rows[i].session==0)sr[n++]=state->rows[i];
  g_mutex_unlock(&state->lock);
  if(!valid)return FALSE;
  g_mutex_lock(&a->lock);
  gboolean ok=FALSE;guint fixed=0;
  if(a->proof_overflow||a->marker_overflow)goto done;
  for(guint i=prefix(0);i<count(0);i++){
    guint64 lo,hi;guint nr;
    if(!refs(x[0].b[i],&lo,&hi,&nr))goto done;
    if(nr==1)continue;
    if(hi<=lo||hi-lo>500000u)goto done;
    MixedProof *p=NULL;guint hits=0;
    for(guint j=0;j<a->proof_count;j++)if(a->proof[j].pts==raw[i]&&a->proof[j].lo==lo&&a->proof[j].hi==hi){p=&a->proof[j];hits++;}
    if(hits!=1||!p)goto done;
    guint idx=G_MAXUINT;hits=0;
    for(guint j=0;j<a->marker_count;j++)if(a->markers[j].pts==p->pts&&a->markers[j].ssrc==p->ssrc&&
       a->markers[j].tick==p->tick&&a->markers[j].seq==p->seq){idx=j;hits++;}
    if(hits!=1||idx==0)goto done;
    AttrRow *prev=&a->markers[idx-1],*current=&a->markers[idx];
    if(prev->ssrc!=p->ssrc||(guint32)(p->tick-prev->tick)!=6000u||
       !(guint16)(p->seq-prev->seq)||(guint16)(p->seq-prev->seq)>128u||
       (current->ref!=lo&&current->ref!=hi))goto done;
    guint l=0,u=0,prior=0;guint64 chosen=0;
    for(guint j=0;j<n;j++){
      guint64 projected,old;
      if(sr[j].ssrc!=p->ssrc||!sr_project(&sr[j],p->tick,&projected))continue;
      l+=projected==lo;u+=projected==hi;
      if((projected==lo||projected==hi)&&sr_project(&sr[j],prev->tick,&old)&&old==prev->ref){
        chosen=projected;prior++;
      }
    }
    if(l!=1||u!=1||prior!=1||rt_distance(chosen,prev->ref+gst_util_uint64_scale(6000,GST_SECOND,90000))>500000u)goto done;
    GstBuffer *copy=shadow_ref(x[0].b[i],chosen);
    if(!copy)goto done;
    gst_buffer_unref(shadow[0].b[i]);shadow[0].b[i]=copy;fixed++;
    g_print("C545D_LEFT_SMALL_FIXED,row=%u,span_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT ",publication=0\n",i,hi-lo,chosen);
  }
  g_print("C545D_LEFT_SMALL_CENSUS,fixed=%u,gate_ns=500000,publication=0\n",fixed);
  ok=TRUE;
done:
  g_mutex_unlock(&a->lock);return ok;
}
