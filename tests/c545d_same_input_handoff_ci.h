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

/* Single-use decision AFTER the old output was closed. A false result must
 * never authorize a new owner; dispose of held media and use normal cleanup.
 * The caller supplies the bounded hold budget from observed track headroom,
 * not from the ordinary output EOS timeout. This does not prove no loss. */
static bool handoff_take_impl(Handoff *h, const C545dEpochGate *e, const Evidence *v, bool guard_mode) {
    if (!h || !h->armed || h->consumed) return false;
    h->armed=false; h->consumed=true;
    if (!e || !v || e->generation!=h->generation ||
        e->phase!=C545D_E_DRAINING || e->reason!=C545D_E_AUDIO_OWNERSHIP_LOSS ||
        e->stop_latched || v->stop || v->pressure || !v->input_healthy ||
        !v->continuity_proven || v->input_id!=h->input_id || v->domain_id!=h->domain_id ||
        v->next_generation!=h->generation+1 || v->now<h->started ||
        v->now-h->started>=h->budget || v->ready_mask!=7 ||
        !v->output_empty || !v->output_null ||
        (guard_mode ? (!v->closed_files_guarded || v->hash_verified) : !v->hash_verified) ||
        !e->output_eos || e->eos_mask!=C545D_EPOCH_ALL || !e->opened_fragments ||
        e->opened_fragments!=e->closed_fragments ||
        memcmp(e->accepted,h->accepted,sizeof h->accepted)) return false;
    for (unsigned k=0;k<3;k++)
        if (v->first_ref[k]<h->end_ref[k] || v->first_ref[k]==UINT64_MAX) return false;
    return true;
}

static bool handoff_take(Handoff *h, const C545dEpochGate *e, const Evidence *v) {
    return handoff_take_impl(h,e,v,false);
}

#endif
