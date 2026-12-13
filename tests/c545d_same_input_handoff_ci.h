#ifndef C545D_SAME_INPUT_HANDOFF_CI_H
#define C545D_SAME_INPUT_HANDOFF_CI_H
/* CI-only contract, shared by numeric and real-media probes. */
#include "../native/recorder/c545d_epoch_gate.h"
/* A consumed proposal alone does not distinguish acceptance from rejection.
 * This is a decision classification, NOT new authority or clock proof. */
typedef enum {
    HANDOFF_UNDECIDED, HANDOFF_ACCEPTED, HANDOFF_REJECTED_OTHER,
    HANDOFF_REJECTED_DOMAIN_PROPOSAL
} HandoffOutcome;
typedef struct {
    uint64_t generation, input_id, domain_id, started, budget;
    uint64_t accepted[3], end_ref[3];
    bool armed, consumed;
    C545dEpochReason reason;
    HandoffOutcome outcome;
    /* Separate one-attempt requalification, never rearm original decision. */
    uint64_t rejected_at, rejected_fragments, rejected_first_ref[3];
    bool requalification_spent, rejected_guard_mode;
} Handoff;

/* Snapshot equality covers EVERY named member. Struct assignment does not
 * guarantee equal padding bytes; padding is not epoch or ticket evidence. */
static inline bool handoff_epoch_same(const C545dEpochGate *a,const C545dEpochGate *b) {
    return a && b &&
        a->generation==b->generation &&
        a->accepted[0]==b->accepted[0] &&
        a->accepted[1]==b->accepted[1] &&
        a->accepted[2]==b->accepted[2] &&
        a->closed_fragments==b->closed_fragments &&
        a->opened_fragments==b->opened_fragments &&
        a->eos_mask==b->eos_mask &&
        a->stop_latched==b->stop_latched &&
        a->output_eos==b->output_eos &&
        a->phase==b->phase &&
        a->reason==b->reason;
}
static inline bool handoff_ticket_same(const Handoff *a,const Handoff *b) {
    return a && b &&
        a->generation==b->generation &&
        a->input_id==b->input_id &&
        a->domain_id==b->domain_id &&
        a->started==b->started &&
        a->budget==b->budget &&
        a->accepted[0]==b->accepted[0] &&
        a->accepted[1]==b->accepted[1] &&
        a->accepted[2]==b->accepted[2] &&
        a->end_ref[0]==b->end_ref[0] &&
        a->end_ref[1]==b->end_ref[1] &&
        a->end_ref[2]==b->end_ref[2] &&
        a->armed==b->armed &&
        a->consumed==b->consumed &&
        a->reason==b->reason &&
        a->outcome==b->outcome &&
        a->rejected_at==b->rejected_at &&
        a->rejected_fragments==b->rejected_fragments &&
        a->rejected_first_ref[0]==b->rejected_first_ref[0] &&
        a->rejected_first_ref[1]==b->rejected_first_ref[1] &&
        a->rejected_first_ref[2]==b->rejected_first_ref[2] &&
        a->requalification_spent==b->requalification_spent &&
        a->rejected_guard_mode==b->rejected_guard_mode;
}


typedef struct {
    uint64_t input_id, domain_id, now, next_generation, first_ref[3];
    bool input_healthy, continuity_proven, output_empty, output_null;
    bool hash_verified, closed_files_guarded, stop, pressure;
    unsigned ready_mask;
} Evidence;

static bool handoff_begin_reason(Handoff *h, const C545dEpochGate *e,
        C545dEpochReason expected,
        uint64_t input_id, uint64_t domain_id, uint64_t now,
        uint64_t budget, const uint64_t end_ref[3]) {
    if (!h || h->armed || h->consumed || !e || !end_ref || !input_id || !domain_id ||
        !budget || budget > UINT64_MAX-now || e->generation == UINT64_MAX ||
        !e->generation || e->phase != C545D_E_DRAINING ||
        e->reason != expected || e->stop_latched ||
        e->output_eos || !e->opened_fragments) return false;
    for (unsigned k=0;k<3;k++)
        if (!e->accepted[k] || !end_ref[k] || end_ref[k]==UINT64_MAX) return false;
    h->generation=e->generation; h->input_id=input_id; h->domain_id=domain_id;
    h->started=now; h->budget=budget;
    memcpy(h->accepted,e->accepted,sizeof h->accepted);
    memcpy(h->end_ref,end_ref,sizeof h->end_ref);
    h->reason=expected; h->armed=true; return true;
}
static bool handoff_begin(Handoff *h, const C545dEpochGate *e,
        uint64_t input_id, uint64_t domain_id, uint64_t now,
        uint64_t budget, const uint64_t end_ref[3]) {
    return handoff_begin_reason(h,e,C545D_E_AUDIO_OWNERSHIP_LOSS,input_id,domain_id,now,budget,end_ref);
}

/* Read-only prospective input checks. This is NOT a reservation,
 * independent clock proof, or permission to admit. The caller supplies
 * observed evidence; unknown/missing evidence must remain false.
 * Output closure checks deliberately remain in the final decision. */
static bool handoff_preflight(const Handoff *h,const C545dEpochGate *e,
        const Evidence *v) {
    if (!h || !h->armed || h->consumed || !e || !v ||
        e->generation!=h->generation ||
        e->phase!=C545D_E_DRAINING || e->reason!=h->reason ||
        e->stop_latched || v->stop || v->pressure || !v->input_healthy ||
        !v->continuity_proven || v->input_id!=h->input_id || v->domain_id!=h->domain_id ||
        v->next_generation!=h->generation+1 || v->now<h->started ||
        v->now-h->started>=h->budget || v->ready_mask!=7 ||
        memcmp(e->accepted,h->accepted,sizeof h->accepted)) return false;
    for (unsigned k=0;k<3;k++)
        if (v->first_ref[k]<h->end_ref[k] || v->first_ref[k]==UINT64_MAX) return false;
    return true;
}

/* Single-use decision AFTER the old output was closed. A false result must
 * never authorize a new owner; dispose of held media and use normal cleanup.
 * Re-evaluate the prospective checks on current evidence, not a cached pass.
 * The caller supplies the bounded hold budget from observed track headroom,
 * not from the ordinary output EOS timeout. This does not prove no loss. */
static bool handoff_take_reason(Handoff *h, const C545dEpochGate *e, const Evidence *v, bool guard_mode) {
    if (!h || !h->armed || h->consumed) return false;
    bool prospective=handoff_preflight(h,e,v);
    bool closed=e && v && v->output_empty && v->output_null &&
        (guard_mode ? (v->closed_files_guarded && !v->hash_verified) : v->hash_verified) &&
        e->output_eos && e->eos_mask==C545D_EPOCH_ALL && e->opened_fragments &&
        e->opened_fragments==e->closed_fragments;
    bool accepted=prospective && closed;
    HandoffOutcome outcome=accepted ? HANDOFF_ACCEPTED : HANDOFF_REJECTED_OTHER;
    /* Classify a sole proposed-domain mismatch without accepting it.
     * Restoring the comparison field in a local copy is NOT evidence that
     * the real source clock/domain is valid, and can never authorize input. */
    if (!accepted && closed && h->reason==C545D_E_AUDIO_OWNERSHIP_LOSS &&
        v->domain_id!=h->domain_id) {
        Evidence comparison=*v;
        comparison.domain_id=h->domain_id;
        if (handoff_preflight(h,e,&comparison))
            outcome=HANDOFF_REJECTED_DOMAIN_PROPOSAL;
    }
    if (outcome==HANDOFF_REJECTED_DOMAIN_PROPOSAL) {
        h->rejected_at=v->now;
        h->rejected_fragments=e->closed_fragments;
        h->rejected_guard_mode=guard_mode;
        memcpy(h->rejected_first_ref,v->first_ref,sizeof h->rejected_first_ref);
    }
    h->armed=false; h->consumed=true; h->outcome=outcome;
    return accepted;
}

static bool handoff_take_impl(Handoff *h, const C545dEpochGate *e, const Evidence *v, bool guard_mode) {
    if (!h || h->reason!=C545D_E_AUDIO_OWNERSHIP_LOSS) return false;
    return handoff_take_reason(h,e,v,guard_mode);
}
static bool handoff_take(Handoff *h, const C545dEpochGate *e, const Evidence *v) {
    return handoff_take_impl(h,e,v,false);
}

/* CI-only prospective authorization for an OLD-CADENCE-ONLY refusal before
 * any ownership decision. A changed mapping generation is not a new clock
 * domain. Caller must establish source provenance and clock trust independently;
 * this numerical contract cannot establish either. Never revive a consumed
 * token (including the deliberate domain-mismatch refusal).
 * Keep the original deadline, EOS, hash, stop and nonoverlap predicates.
 * All times below are ns. Two explicit rows per track; no inferred refs.
 * Boundary reference gap is NOT a measurement of missing decoded content. */
typedef struct {
    uint64_t input_id, domain_id, generation;
    uint64_t ref[3][2], duration[3][2];
    unsigned old_cadence_mask, source_same_mask, explicit_mask[2];
    bool domain_verified, conflict_free, fixture_only;
} FreshProof;

static bool fresh_proof_valid(const Handoff *h, const Evidence *v,
        const FreshProof *p) {
    const uint64_t tolerance=5000000, max_duration=1000000000;
    if (!h || !v || !p || !h->armed || h->consumed ||
        !p->fixture_only || !p->domain_verified || !p->conflict_free ||
        p->old_cadence_mask!=4 || p->source_same_mask!=7 ||
        p->explicit_mask[0]!=7 || p->explicit_mask[1]!=7 ||
        p->input_id!=h->input_id || p->input_id!=v->input_id ||
        p->domain_id!=h->domain_id || p->domain_id!=v->domain_id ||
        h->generation==UINT64_MAX || p->generation!=h->generation+1 ||
        p->generation!=v->next_generation) return false;
    for (unsigned k=0;k<3;k++) {
        uint64_t a=p->ref[k][0], b=p->ref[k][1], d=p->duration[k][0];
        if (a!=v->first_ref[k] || a<h->end_ref[k] || a==UINT64_MAX ||
            b==UINT64_MAX || b<=a || !d || d>max_duration ||
            !p->duration[k][1] || p->duration[k][1]>max_duration ||
            d>=UINT64_MAX-a || p->duration[k][1]>=UINT64_MAX-b)
            return false;
        uint64_t delta=b-a;
        if ((delta>d?delta-d:d-delta)>tolerance) return false;
    }
    return true;
}
/* Only the original UNUSED authority can be spent, exactly once. A failed
 * fresh proposal consumes it as well. Do not modify the old epoch. The
 * successful proof is a prerequisite, not a media/owner commit. */
static bool handoff_take_fresh(Handoff *h,const C545dEpochGate *old,
        const Evidence *v,const FreshProof *p) {
    if (!h || !h->armed || h->consumed) return false;
    Evidence checked={0};
    if (v) checked=*v;
    checked.continuity_proven=fresh_proof_valid(h,v,p);
    return handoff_take(h,old,&checked);
}

/* Separate, fixture-only candidate following a sole proposal rejection.
 * No new owner, no epoch mutation, no revival of the original Handoff.
 * The adapter must bind every flag to actual source/RTP/SR, raw sample
 * ownership, fresh mapping and current graph observations. This numeric
 * predicate is not proof of an independently trusted clock.
 * Only the already established same source domain is supported; a real
 * C545D_E_DOMAIN, changed source, restart or ambiguous proof is terminal. */
typedef struct {
    FreshProof fresh;
    uint64_t checked_at;
    unsigned old_source_mask, retained_first_mask, retained_second_mask;
    bool receiver_unchanged, fresh_mapping_verified;
} PostRejectProof;

/* Guard-mode contract is numeric only. Actual adapter must retain the same
 * complete Windows handle set across refusal, requalification and audit.
 * Never reinterpret a hash-bound refusal as a guard-bound refusal or vice versa. */
static inline bool post_reject_candidate_once_impl(Handoff *h,const C545dEpochGate *e,
        const Evidence *v,const PostRejectProof *p,bool guard_mode) {
    const uint64_t max_budget=240000000, tolerance=5000000, max_duration=1000000000;
    if (!h || h->armed || !h->consumed ||
        h->outcome!=HANDOFF_REJECTED_DOMAIN_PROPOSAL || h->requalification_spent)
        return false;
    /* A failed attempt also spends this separate opportunity. */
    h->requalification_spent=true;
    if (!e || !v || !p || !h->rejected_fragments || !h->generation ||
        h->generation==UINT64_MAX || h->reason!=C545D_E_AUDIO_OWNERSHIP_LOSS ||
        e->reason!=h->reason || e->phase!=C545D_E_DRAINING ||
        e->generation!=h->generation || e->stop_latched || v->stop || v->pressure ||
        !v->input_healthy || !v->output_empty || !v->output_null ||
        h->rejected_guard_mode!=guard_mode ||
        (guard_mode ? (!v->closed_files_guarded || v->hash_verified) :
                      (!v->hash_verified || v->closed_files_guarded)) || !e->output_eos ||
        e->eos_mask!=C545D_EPOCH_ALL || e->opened_fragments!=h->rejected_fragments ||
        e->closed_fragments!=h->rejected_fragments ||
        memcmp(e->accepted,h->accepted,sizeof h->accepted) ||
        v->ready_mask!=7 || v->input_id!=h->input_id || v->domain_id!=h->domain_id ||
        v->next_generation!=h->generation+1 || !h->budget || h->budget>max_budget ||
        h->rejected_at<h->started || p->checked_at<=h->rejected_at ||
        v->now<p->checked_at || v->now-h->started>=h->budget ||
        !p->receiver_unchanged || !p->fresh_mapping_verified ||
        p->old_source_mask!=7 || p->retained_first_mask!=7 || p->retained_second_mask!=7)
        return false;
    const FreshProof *f=&p->fresh;
    if (!f->fixture_only || !f->domain_verified || !f->conflict_free ||
        f->old_cadence_mask!=0 || f->source_same_mask!=7 ||
        f->explicit_mask[0]!=7 || f->explicit_mask[1]!=7 ||
        f->input_id!=v->input_id || f->domain_id!=v->domain_id ||
        f->generation!=v->next_generation) return false;
    for (unsigned k=0;k<3;k++) {
        uint64_t a=f->ref[k][0], b=f->ref[k][1], d=f->duration[k][0];
        if (a!=h->rejected_first_ref[k] || a!=v->first_ref[k] ||
            a<h->end_ref[k] || a==UINT64_MAX || b==UINT64_MAX || b<=a ||
            !d || d>max_duration || !f->duration[k][1] ||
            f->duration[k][1]>max_duration || d>=UINT64_MAX-a ||
            f->duration[k][1]>=UINT64_MAX-b) return false;
        uint64_t delta=b-a;
        if ((delta>d?delta-d:d-delta)>tolerance) return false;
        if (k==2 && (d!=40000000 || f->duration[k][1]!=40000000 || delta<d))
            return false;
    }
    return true;
}

/* Existing actual recorder fixture remains hash-only until separately qualified. */
static inline bool post_reject_candidate_once(Handoff *h,const C545dEpochGate *e,
        const Evidence *v,const PostRejectProof *p) {
    return post_reject_candidate_once_impl(h,e,v,p,false);
}

/* CI-only no-discard forward boundary. An actual adapter must independently
 * prove the packet/media identities, common domain and pending ownership.
 * Marker IDs alone do NOT prove time. No producer is integrated yet.
 * Record the already pulled but never admitted audio sample in the ticket;
 * first new audio must be that exact sample, not the next one. */
typedef struct {
    uint64_t last_audio_id, pending_id, pending_ref, pending_duration;
    bool owned_unadmitted, exact_source, domain_verified, fixture_only;
} PendingForwardProof;
typedef struct {
    Handoff hold;
    PendingForwardProof pending;
} PendingForwardHandoff;

static inline bool pending_forward_begin(PendingForwardHandoff *ticket,C545dEpochGate *old,
        uint64_t input_id,uint64_t domain_id,uint64_t now,uint64_t budget,
        const uint64_t end_ref[3],const PendingForwardProof *p) {
    const uint64_t tol=5000000, max_step=2000000000, max_budget=240000000;
    if(!ticket||!old||!p||!end_ref||ticket->hold.armed||ticket->hold.consumed||
       !p->fixture_only||!p->owned_unadmitted||!p->exact_source||!p->domain_verified||
       p->last_audio_id==UINT64_MAX||p->pending_id!=p->last_audio_id+1||
       p->pending_duration!=40000000||p->pending_ref==UINT64_MAX||
       p->pending_ref<end_ref[2]||p->pending_ref-end_ref[2]<=tol||
       p->pending_ref-end_ref[2]>max_step-p->pending_duration||
       p->pending_duration>=UINT64_MAX-p->pending_ref||
       !budget||budget>max_budget) return false;
    /* Stage both objects, commit only after every check; no half-drain. */
    C545dEpochGate next=*old; Handoff h={0};
    if(!c545d_epoch_request_forward_pending(&next,old->generation,true)||
       !handoff_begin_reason(&h,&next,C545D_E_CLOCK_FORWARD_PENDING,input_id,domain_id,
           now,budget,end_ref)) return false;
    ticket->hold=h;ticket->pending=*p;*old=next;return true;
}

/* Guarded file evidence is a separate explicit mode, never a hash claim.
 * The caller must hold the real write/delete-denying handles until the
 * deferred audit. This contract alone proves neither protection nor media. */
static inline bool pending_forward_take_impl(PendingForwardHandoff *ticket,const C545dEpochGate *old,
        const Evidence *v,const FreshProof *fresh,const PendingForwardProof *current,
        uint64_t second_audio_id,bool guard_mode) {
    if(!ticket||!ticket->hold.armed||ticket->hold.consumed) return false;
    Handoff *h=&ticket->hold; const PendingForwardProof *p=&ticket->pending;
    Evidence checked={0}; if(v)checked=*v;
    checked.continuity_proven=current&&fresh&&v&&current->fixture_only&&
        current->owned_unadmitted&&current->exact_source&&current->domain_verified&&
        current->last_audio_id==p->last_audio_id&&current->pending_id==p->pending_id&&
        current->pending_ref==p->pending_ref&&current->pending_duration==p->pending_duration&&
        p->pending_id!=UINT64_MAX&&second_audio_id==p->pending_id+1&&
        fresh->ref[2][0]==p->pending_ref&&fresh->duration[2][0]==p->pending_duration&&
        fresh->duration[2][1]==p->pending_duration&&fresh->ref[2][1]>=p->pending_ref+p->pending_duration&&
        fresh_proof_valid(h,v,fresh);
    return handoff_take_reason(h,old,&checked,guard_mode);
}
static inline bool pending_forward_take(PendingForwardHandoff *ticket,const C545dEpochGate *old,
        const Evidence *v,const FreshProof *fresh,const PendingForwardProof *current,
        uint64_t second_audio_id) {
    return pending_forward_take_impl(ticket,old,v,fresh,current,second_audio_id,false);
}
#endif
