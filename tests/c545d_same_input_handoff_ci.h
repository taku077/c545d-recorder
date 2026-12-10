#ifndef C545D_SAME_INPUT_HANDOFF_CI_H
#define C545D_SAME_INPUT_HANDOFF_CI_H
/* CI-only contract, shared by numeric and real-media probes. */
#include "../native/recorder/c545d_epoch_gate.h"
typedef struct {
    uint64_t generation, input_id, domain_id, started, budget;
    uint64_t accepted[3], end_ref[3];
    bool armed, consumed;
} Handoff;

typedef struct {
    uint64_t input_id, domain_id, now, next_generation, first_ref[3];
    bool input_healthy, continuity_proven, output_empty, output_null;
    bool hash_verified, closed_files_guarded, stop, pressure;
    unsigned ready_mask;
} Evidence;

static bool handoff_begin(Handoff *h, const C545dEpochGate *e,
        uint64_t input_id, uint64_t domain_id, uint64_t now,
        uint64_t budget, const uint64_t end_ref[3]) {
    if (!h || h->armed || h->consumed || !e || !end_ref || !input_id || !domain_id ||
        !budget || budget > UINT64_MAX-now || e->generation == UINT64_MAX ||
        !e->generation || e->phase != C545D_E_DRAINING ||
        e->reason != C545D_E_AUDIO_OWNERSHIP_LOSS || e->stop_latched ||
        e->output_eos || !e->opened_fragments) return false;
    for (unsigned k=0;k<3;k++)
        if (!e->accepted[k] || !end_ref[k] || end_ref[k]==UINT64_MAX) return false;
    h->generation=e->generation; h->input_id=input_id; h->domain_id=domain_id;
    h->started=now; h->budget=budget;
    memcpy(h->accepted,e->accepted,sizeof h->accepted);
    memcpy(h->end_ref,end_ref,sizeof h->end_ref);
    h->armed=true; return true;
}

/* Read-only prospective input checks. This is NOT a reservation,
 * independent clock proof, or permission to admit. The caller supplies
 * observed evidence; unknown/missing evidence must remain false.
 * Output closure checks deliberately remain in the final decision. */
static bool handoff_preflight(const Handoff *h,const C545dEpochGate *e,
        const Evidence *v) {
    if (!h || !h->armed || h->consumed || !e || !v ||
        e->generation!=h->generation ||
        e->phase!=C545D_E_DRAINING || e->reason!=C545D_E_AUDIO_OWNERSHIP_LOSS ||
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
static bool handoff_take_impl(Handoff *h, const C545dEpochGate *e, const Evidence *v, bool guard_mode) {
    if (!h || !h->armed || h->consumed) return false;
    bool prospective=handoff_preflight(h,e,v);
    h->armed=false; h->consumed=true;
    if (!prospective || !v->output_empty || !v->output_null ||
        (guard_mode ? (!v->closed_files_guarded || v->hash_verified) : !v->hash_verified) ||
        !e->output_eos || e->eos_mask!=C545D_EPOCH_ALL || !e->opened_fragments ||
        e->opened_fragments!=e->closed_fragments) return false;
    return true;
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

#endif
