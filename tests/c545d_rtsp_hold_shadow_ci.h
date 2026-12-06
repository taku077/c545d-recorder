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
static gboolean shadow_plan_mode(Input x[TRACKS],Input shadow[TRACKS],Attr *a,SrState *state,const guint64 raw[N],gboolean recovery_trial,gboolean emit){
  SrRow sr[SR_CAP];guint n=0;
  AttrRow markers[256];guint nm=0;
  MixedProof proof[128];guint np=0;
  g_mutex_lock(&state->lock);
  gboolean valid=state->total<=SR_CAP&&!state->invalid&&!state->failed;
  if(valid)for(guint64 i=0;i<state->total;i++)if(state->rows[i].session==0)sr[n++]=state->rows[i];
  g_mutex_unlock(&state->lock);
  g_mutex_lock(&a->lock);
  valid=valid&&!a->marker_overflow&&!a->proof_overflow;nm=a->marker_count;np=a->proof_count;
  memcpy(markers,a->markers,nm*sizeof *markers);
  memcpy(proof,a->proof,np*sizeof *proof);
  g_mutex_unlock(&a->lock);
  if(!valid||!n||n>SR_CAP){g_printerr("SHADOW_SR_REJECT valid=%u,video_reports=%u\n",valid?1u:0u,n);return FALSE;}
  /* A single received report cannot exercise injected second-SR repair.
   * Still run the private full-epoch diagnostic if every held right AU
   * uniquely matches this report and the same continuity checks pass.
   * No repaired rows, no fault qualification, no publication. */
  for(guint i=1;i<n;i++)if(sr[i].ssrc!=sr[0].ssrc||
    !(guint32)(sr[i].tick-sr[i-1].tick)||(guint32)(sr[i].tick-sr[i-1].tick)>900000u||sr[i].ntp<=sr[i-1].ntp)return FALSE;
  for(guint k=0;k<TRACKS;k++){
    if(x[k].n!=count(k)||!x[k].caps)return FALSE;
    shadow[k].caps=gst_caps_ref(x[k].caps);
    for(guint i=0;i<x[k].n;i++)shadow[k].b[shadow[k].n++]=gst_buffer_ref(x[k].b[i]);
  }
  guint active=G_MAXUINT,suspect=G_MAXUINT,changed=0,prev=G_MAXUINT,recovered=0,recovery_gen=G_MAXUINT;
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
    if(nr==2&&recovery_trial&&suspect!=G_MAXUINT&&recovery_gen==G_MAXUINT&&suspect+1<n&&
       projections[suspect]&&projections[suspect+1]&&
       MIN(projections[suspect],projections[suspect+1])==lo&&
       MAX(projections[suspect],projections[suspect+1])==hi){
      /* Transition from injected report to its immediate successor.
       * Require the complete depay packet-group proof, not just the
       * marker projection. Original compressed payload is untouched. */
      guint hits=0;
      for(guint j=0;j<np;j++)if(proof[j].pts==raw[i]&&proof[j].lo==lo&&proof[j].hi==hi&&
        proof[j].ssrc==m->ssrc&&proof[j].tick==m->tick&&proof[j].seq==m->seq)hits++;
      guint64 chosen=projections[suspect+1];
      if(hits!=1||!projections[active]||rt_distance(chosen,projections[active])>500000u||
         rt_distance(chosen,projections[suspect])<=500000u) return FALSE;
      GstBuffer *copy=shadow_ref(x[1].b[i],chosen);
      if(!copy)return FALSE;
      gst_buffer_unref(shadow[1].b[i]);shadow[1].b[i]=copy;
      recovery_gen=suspect+1;recovered++;
      if(emit){
        g_print("C545D_SHADOW_RECOVERY_MIXED,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",lo_ns=%" G_GUINT64_FORMAT ",hi_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT "\n",i,m->ssrc,m->tick,m->seq,raw[i],lo,hi,chosen);
        g_print("C545D_SHADOW_RECOVERY_ROW,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",ref_ns=%" G_GUINT64_FORMAT ",sr_tick=%u,sr_ntp=%" G_GUINT64_FORMAT "\n",i,m->ssrc,m->tick,m->seq,raw[i],chosen,sr[recovery_gen].tick,sr[recovery_gen].ntp);
      }
      continue;
    }
    /* A normal small SR transition AFTER a proven recovery is distinct
     * from recovery out of the injected report. Keep the previous normal
     * projection for this AU; the next single-ref AU advances the report.
     * Exact pair, unique wire projections and complete packet proof. */
    gboolean pre_normal=suspect==G_MAXUINT&&recovery_gen==G_MAXUINT;
    if(nr==2&&(recovery_gen!=G_MAXUINT||(pre_normal&&hi>lo&&hi-lo<=500000u))){
      guint g=pre_normal?active:recovery_gen;
      if(g+1>=n||!projections[g]||!projections[g+1]||
         MIN(projections[g],projections[g+1])!=lo||
         MAX(projections[g],projections[g+1])!=hi||
         hi<=lo||hi-lo>500000u) return FALSE;
      guint hits=0,old_hits=0,new_hits=0;
      for(guint j=0;j<np;j++)if(proof[j].pts==raw[i]&&proof[j].lo==lo&&proof[j].hi==hi&&
        proof[j].ssrc==m->ssrc&&proof[j].tick==m->tick&&proof[j].seq==m->seq)hits++;
      for(guint j=0;j<n;j++){
        old_hits+=projections[j]==projections[g];
        new_hits+=projections[j]==projections[g+1];
      }
      guint64 prior=0;
      if(hits!=1||old_hits!=1||new_hits!=1||!idx||
         !sr_project(&sr[g],markers[idx-1].tick,&prior)||prior!=markers[idx-1].ref||
         rt_distance(projections[g],prior+gst_util_uint64_scale(6000,GST_SECOND,90000))>500000u)return FALSE;
      GstBuffer *copy=shadow_ref(x[1].b[i],projections[g]);
      if(!copy)return FALSE;
      gst_buffer_unref(shadow[1].b[i]);shadow[1].b[i]=copy;
      if(!pre_normal)recovered++;
      if(emit){
        g_print("%s,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",lo_ns=%" G_GUINT64_FORMAT ",hi_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT "\n",pre_normal?"C545D_SHADOW_PRE_NORMAL_MIXED":"C545D_SHADOW_NORMAL_MIXED",i,m->ssrc,m->tick,m->seq,raw[i],lo,hi,projections[g]);
        if(!pre_normal)g_print("C545D_SHADOW_RECOVERY_ROW,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",ref_ns=%" G_GUINT64_FORMAT ",sr_tick=%u,sr_ntp=%" G_GUINT64_FORMAT "\n",i,m->ssrc,m->tick,m->seq,raw[i],projections[g],sr[g].tick,sr[g].ntp);
      }
      continue;
    }
    if(nr==2){
      if(active+1>=n||!projections[active]||!projections[active+1]||
         MIN(projections[active],projections[active+1])!=lo||
         MAX(projections[active],projections[active+1])!=hi)return FALSE;
      /* The initial suspect mixed AU also needs the complete packet-group
       * proof used by the normal/recovery branches. A matching marker and
       * two SR projections alone cannot prove interior packet identity. */
      guint mixed_hits=0,old_hits=0,new_hits=0;
      for(guint j=0;j<np;j++)if(proof[j].pts==raw[i]&&proof[j].lo==lo&&proof[j].hi==hi&&
        proof[j].ssrc==m->ssrc&&proof[j].tick==m->tick&&proof[j].seq==m->seq)mixed_hits++;
      for(guint j=0;j<n;j++){
        old_hits+=projections[j]==projections[active];
        new_hits+=projections[j]==projections[active+1];
      }
      if(mixed_hits!=1||old_hits!=1||new_hits!=1)return FALSE;
      target=active+1;
    }
    if(recovery_gen!=G_MAXUINT){
      /* Require each later AU to be an exact unique normal projection,
       * and independently check these rows offline. No second fault,
       * ambiguous mixed recovery, or generation skip is admitted. */
      if(nr!=1||target<recovery_gen||target>recovery_gen+1||
         !projections[recovery_gen]||
         rt_distance(m->ref,projections[recovery_gen])>500000u)return FALSE;
      recovery_gen=target;recovered++;
      if(emit)g_print("C545D_SHADOW_RECOVERY_ROW,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",ref_ns=%" G_GUINT64_FORMAT ",sr_tick=%u,sr_ntp=%" G_GUINT64_FORMAT "\n",i,m->ssrc,m->tick,m->seq,raw[i],m->ref,sr[target].tick,sr[target].ntp);
      continue;
    }
    if(suspect!=G_MAXUINT&&recovery_trial&&target==suspect+1){
      if(nr!=1||!projections[active]||!projections[target])return FALSE;
      if(rt_distance(m->ref,projections[active])>500000u){
        /* Consecutive suspect SRs: permit only a single-ref AU and
         * immediate report successor with a unique projection and
         * continuous RTP identity (checked above). The prior accepted
         * reference is retained, never re-anchor to a suspect report.
         * Bound consecutive suspects to two in this finite experiment. */
        if(suspect!=active+1||idx==0||!projections[suspect]||
           rt_distance(m->ref,projections[suspect])<=500000u)return FALSE;
        guint64 prior=0;
        if(!sr_project(&sr[suspect],markers[idx-1].tick,&prior)||
           prior!=markers[idx-1].ref)return FALSE;
        suspect=target;
      }else{
      if(rt_distance(m->ref,projections[suspect])<=500000u)return FALSE;
      recovery_gen=target;recovered++;
      if(emit)g_print("C545D_SHADOW_RECOVERY_ROW,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",ref_ns=%" G_GUINT64_FORMAT ",sr_tick=%u,sr_ntp=%" G_GUINT64_FORMAT "\n",i,m->ssrc,m->tick,m->seq,raw[i],m->ref,sr[target].tick,sr[target].ntp);
      continue;
      }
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
    if(emit)g_print("C545D_SHADOW_ROW,track=1,row=%u,ssrc=%u,tick=%u,seq=%u,pts_ns=%" G_GUINT64_FORMAT ",old_ns=%" G_GUINT64_FORMAT ",suspect_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT "\n",
      i,m->ssrc,m->tick,m->seq,raw[i],m->ref,projections[suspect],projections[active]);
  }
  if(!changed){
    if(n!=1||active!=0||suspect!=G_MAXUINT){g_printerr("SHADOW_NO_CANDIDATE video_reports=%u\n",n);return FALSE;}
    if(emit)g_print("C545D_SHADOW_NO_FAULT_COVERAGE,video_reports=1,qualified_held_rows=75,changed=0,publication=0\n");
    return TRUE;
  }
  if(emit)g_print("C545D_SHADOW_RECOVERY_CENSUS,required=%u,recovered=%u,publication=0\n",recovery_trial?1u:0u,recovered);
  if(emit)g_print("C545D_SHADOW_PLAN,changed=%u,rows=440,publication=0\n",changed);
  return TRUE;
}

static gboolean shadow_plan(Input x[TRACKS],Input shadow[TRACKS],Attr *a,SrState *state,const guint64 raw[N]){
  return shadow_plan_mode(x,shadow,a,state,raw,
    !g_strcmp0(g_getenv("C545D_CI_SR_RECOVERY"),"window-60-90"),TRUE);
}

/* Narrow left small-span normalization. Exact complete RTP-group proof
 * captured at depay, exact two distinct SR projections, previous marker
 * continuity, original buffer unchanged. Not independent clock truth. */
static gboolean shadow_small_range(Input x[TRACKS],Input shadow[TRACKS],Attr *a,SrState *state,const guint64 raw[N],guint k,guint start,guint end,gboolean startup){
  SrRow sr[SR_CAP];guint n=0;
  g_mutex_lock(&state->lock);
  gboolean valid=state->total<=SR_CAP&&!state->invalid&&!state->failed;
  if(valid)for(guint64 i=0;i<state->total;i++)if(state->rows[i].session==0)sr[n++]=state->rows[i];
  g_mutex_unlock(&state->lock);
  if(!valid)return FALSE;
  g_mutex_lock(&a->lock);
  gboolean ok=FALSE;guint fixed=0;
  if(a->proof_overflow||a->marker_overflow)goto done;
  if(k>=2||start>end||end>x[k].n||end>shadow[k].n)goto done;
  for(guint i=start;i<end;i++){
    guint64 lo,hi;guint nr;
    NtpAudit audit;RtResult rc=audit_ntp(x[k].b[i],&audit);
    if(startup&&!audit.count&&rc==RT_OK)continue;
    if(!refs(x[k].b[i],&lo,&hi,&nr))goto done;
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
    GstBuffer *copy=shadow_ref(x[k].b[i],chosen);
    if(!copy)goto done;
    gst_buffer_unref(shadow[k].b[i]);shadow[k].b[i]=copy;fixed++;
    if(startup)g_print("C545D_START_SMALL_FIXED,track=%u,row=%u,span_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT ",publication=0\n",k,i,hi-lo,chosen);
    else g_print("C545D_LEFT_SMALL_FIXED,row=%u,span_ns=%" G_GUINT64_FORMAT ",chosen_ns=%" G_GUINT64_FORMAT ",publication=0\n",i,hi-lo,chosen);
  }
  if(startup)g_print("C545D_START_SMALL_CENSUS,track=%u,fixed=%u,gate_ns=500000,publication=0\n",k,fixed);
  else g_print("C545D_LEFT_SMALL_CENSUS,fixed=%u,gate_ns=500000,publication=0\n",fixed);
  ok=TRUE;
done:
  g_mutex_unlock(&a->lock);return ok;
}

static gboolean shadow_left_small(Input x[TRACKS],Input shadow[TRACKS],Attr *a,SrState *state,const guint64 raw[N]){
  return shadow_small_range(x,shadow,a,state,raw,0,prefix(0),count(0),FALSE);
}


/* Exact saved startup mixed-reference identity from job 142635387203.
 * Numeric proof record replay, not original RTP payload. */
static gboolean shadow_start_small_case(guint fault){
  Input x[TRACKS]={0},view[TRACKS]={0};
  Attr *a=g_new0(Attr,1);SrState *state=g_new0(SrState,1);
  GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  guint64 raw[N]={0};
  const guint64 lo=4005116679455695443ULL,hi=4005116679455758555ULL;
  const guint64 prev=4005116679389028776ULL;
  const guint64 pts=2734009055ULL,prior=2667342388ULL;
  gboolean ok=FALSE;
  g_mutex_init(&a->lock);g_mutex_init(&state->lock);
  if(!caps)goto done;
  state->total=2;
  state->rows[0]=(SrRow){1873674122u,1446305276u,17201845147675801835ULL,0,0};
  state->rows[1]=(SrRow){1873674122u,1446457411u,17201845154936237890ULL,0,0};
  a->marker_count=2;
  a->markers[0]=(AttrRow){.pts=prior,.ref=prev,.ssrc=1873674122u,.tick=1446451209u,.seq=14705,.marker=TRUE,.valid=TRUE};
  a->markers[1]=(AttrRow){.pts=pts,.ref=hi,.ssrc=1873674122u,.tick=1446457209u,.seq=14710,.marker=TRUE,.valid=TRUE};
  a->proof_count=1;
  a->proof[0]=(MixedProof){pts,lo,hi,1873674122u,1446457209u,14710};
  for(guint i=0;i<3;i++){
    GstBuffer *b=gst_buffer_new_allocate(NULL,4,NULL);
    if(!b)goto done;
    x[1].b[x[1].n++]=b;
    GST_BUFFER_PTS(b)=GST_BUFFER_DTS(b)=i==2?pts:i==1?prior:prior-66666667;
    GST_BUFFER_DURATION(b)=66666666;raw[i]=GST_BUFFER_PTS(b);
    if(i==1&&!gst_buffer_add_reference_timestamp_meta(b,caps,prev,66666666))goto done;
    if(i==2&&(!gst_buffer_add_reference_timestamp_meta(b,caps,lo,66666666)||
      !gst_buffer_add_reference_timestamp_meta(b,caps,hi,66666666)))goto done;
    /* Add metadata while the header is exclusively owned; only then
     * take the view reference, mirroring the actual capture path. */
    view[1].b[view[1].n++]=gst_buffer_ref(b);
  }
  if(fault==1)a->proof_count=0;
  if(fault==2){a->proof[1]=a->proof[0];a->proof_count=2;}
  if(fault==3)a->markers[0].tick--;
  if(fault==4)a->proof[0].seq++;
  if(fault==5)state->total=1;
  gboolean accepted=shadow_small_range(x,view,a,state,raw,1,0,3,TRUE);
  guint64 l,u;guint n;
  if(accepted!=(fault==0)||!refs(x[1].b[2],&l,&u,&n)||l!=lo||u!=hi||n!=2)goto done;
  if(view[1].b[0]!=x[1].b[0]||view[1].b[1]!=x[1].b[1])goto done;
  if(fault)ok=view[1].b[2]==x[1].b[2];
  else ok=view[1].b[2]!=x[1].b[2]&&refs(view[1].b[2],&l,&u,&n)&&n==1&&l==lo&&u==lo&&
    GST_BUFFER_PTS(view[1].b[2])==pts&&gst_buffer_peek_memory(view[1].b[2],0)==gst_buffer_peek_memory(x[1].b[2],0);
done:
  input_clear(&x[1]);input_clear(&view[1]);
  if(caps)gst_caps_unref(caps);
  g_mutex_clear(&a->lock);g_mutex_clear(&state->lock);g_free(a);g_free(state);
  return ok;
}
static gboolean shadow_start_small_selftest(void){
  for(guint i=0;i<6;i++)if(!shadow_start_small_case(i)){
    g_printerr("START_SMALL_SELFTEST_FAIL case=%u\n",i);return FALSE;
  }
  g_print("C545D_START_SMALL_SELFTEST_PASS,cases=6,accepted=1,rejected=5,saved_span_ns=63112,wire_live=0\n");
  return TRUE;
}

/* Exact numerical replay of left row113 from CI 46621396393.
 * Constructed RTP proof record is synthetic, not a replay of wire payloads.
 * Exercise actual shadow_left_small and header copy, not a duplicate model. */
static gboolean shadow_left_case(guint fault){
  Input x[TRACKS]={0},shadow[TRACKS]={0};
  Attr *a=g_new0(Attr,1);SrState *state=g_new0(SrState,1);
  GstCaps *caps=gst_caps_new_empty_simple("timestamp/x-ntp");
  GstBuffer *plain=gst_buffer_new_allocate(NULL,4,NULL),*mixed=gst_buffer_new_allocate(NULL,4,NULL);
  guint64 raw[N]={0};
  const guint64 lo=G_GUINT64_CONSTANT(4005107821461709443),hi=G_GUINT64_CONSTANT(4005107821461853666);
  const guint64 pts=G_GUINT64_CONSTANT(7640815044);
  const guint target=113;
  gboolean ok=FALSE;
  g_mutex_init(&a->lock);g_mutex_init(&state->lock);
  if(!caps||!plain||!mixed)goto done;
  GST_BUFFER_PTS(mixed)=pts;GST_BUFFER_DTS(mixed)=pts;GST_BUFFER_DURATION(mixed)=66666666;
  GST_BUFFER_OFFSET(mixed)=7;GST_BUFFER_OFFSET_END(mixed)=8;
  if(!gst_buffer_add_reference_timestamp_meta(plain,caps,lo,66666666)||
     !gst_buffer_add_reference_timestamp_meta(mixed,caps,lo,66666666)||
     !gst_buffer_add_reference_timestamp_meta(mixed,caps,hi,66666666))goto done;
  x[0].n=shadow[0].n=count(0);
  for(guint i=0;i<count(0);i++){
    x[0].b[i]=gst_buffer_ref(i==target?mixed:plain);
    shadow[0].b[i]=gst_buffer_ref(x[0].b[i]);
  }
  raw[target]=pts;
  state->total=2;
  state->rows[0]=(SrRow){192963668u,3049134273u,G_GUINT64_CONSTANT(17201807089901932631),0,0};
  state->rows[1]=(SrRow){192963668u,3049558351u,G_GUINT64_CONSTANT(17201807110140342516),0,0};
  a->marker_count=2;
  a->markers[0]=(AttrRow){.pts=G_GUINT64_CONSTANT(7574148378),.ref=G_GUINT64_CONSTANT(4005107821395042776),.ssrc=192963668u,.tick=3049552186u,.seq=14637,.marker=TRUE,.valid=TRUE};
  a->markers[1]=(AttrRow){.pts=pts,.ref=hi,.ssrc=192963668u,.tick=3049558186u,.seq=14642,.marker=TRUE,.valid=TRUE};
  a->proof_count=1;
  a->proof[0]=(MixedProof){pts,lo,hi,192963668u,3049558186u,14642};
  if(fault==1)a->proof_count=0;
  if(fault==2){a->proof[1]=a->proof[0];a->proof_count=2;}
  if(fault==3)a->markers[0].tick--;
  if(fault==4){state->rows[2]=state->rows[1];state->total=3;}
  if(fault==5)a->markers[0].ref++;
  if(fault==6)a->proof_overflow=TRUE;
  gboolean accepted=shadow_left_small(x,shadow,a,state,raw);
  guint64 l,u;guint n;
  if(!refs(mixed,&l,&u,&n)||l!=lo||u!=hi||n!=2)goto done;
  if(fault){ok=!accepted&&shadow[0].b[target]==mixed;goto done;}
  ok=accepted&&shadow[0].b[target]!=mixed&&refs(shadow[0].b[target],&l,&u,&n)&&
    n==1&&l==lo&&u==lo&&GST_BUFFER_PTS(shadow[0].b[target])==pts&&
    gst_buffer_peek_memory(shadow[0].b[target],0)==gst_buffer_peek_memory(mixed,0);
done:
  input_clear(&x[0]);input_clear(&shadow[0]);
  if(plain)gst_buffer_unref(plain);
  if(mixed)gst_buffer_unref(mixed);
  if(caps)gst_caps_unref(caps);
  g_mutex_clear(&a->lock);g_mutex_clear(&state->lock);g_free(a);g_free(state);
  return ok;
}
static gboolean shadow_left_selftest(void){
  for(guint i=0;i<7;i++)if(!shadow_left_case(i)){
    g_printerr("LEFT_SMALL_SELFTEST_FAIL case=%u\n",i);return FALSE;
  }
  g_print("C545D_LEFT_SMALL_SELFTEST_PASS,cases=7,accepted=1,rejected=6,saved_span_ns=144223,wire_live=0\n");
  return TRUE;
}
