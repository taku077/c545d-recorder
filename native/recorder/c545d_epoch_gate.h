/* Experimental lifecycle component. Serialized caller; no I/O or GStreamer
 * ownership. A successful gate is necessary, not sufficient, for publication.
 * No finite recording deadline: watchdogs belong to actual progress checks. */
#ifndef C545D_EPOCH_GATE_H
#define C545D_EPOCH_GATE_H
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define C545D_EPOCH_TRACKS 3u
#define C545D_EPOCH_ALL 7u
typedef enum { C545D_E_ACTIVE, C545D_E_DRAINING, C545D_E_SEALED,
               C545D_E_FAILED, C545D_E_EMPTY_AUDIO_ABORT } C545dEpochPhase;
typedef enum { C545D_E_NONE, C545D_E_TRANSPORT, C545D_E_DOMAIN,
               C545D_E_STALL, C545D_E_OPERATOR, C545D_E_MUX_REFUSAL,
               C545D_E_AUDIO_SOURCE_LOSS, C545D_E_AUDIO_OWNERSHIP_LOSS,
               C545D_E_CLOCK_FORWARD_PENDING } C545dEpochReason;
typedef struct {
    uint64_t generation, accepted[3], closed_fragments, opened_fragments;
    unsigned eos_mask;
    bool stop_latched, output_eos;
    C545dEpochPhase phase;
    C545dEpochReason reason;
} C545dEpochGate;
/* Fresh zero-initialized session only. Use resume for the next epoch. */
static inline bool c545d_epoch_begin(C545dEpochGate *g, uint64_t generation) {
    if (!g || !generation || g->generation) return false;
    memset(g, 0, sizeof *g); g->generation = generation; return true;
}
/* Record newly qualified admission, not later movement of an already
 * accepted startup buffer. Caller serializes check and actual admission. */
static inline bool c545d_epoch_accept(C545dEpochGate *g, uint64_t gen, unsigned track) {
    if (!g || gen != g->generation || track >= C545D_EPOCH_TRACKS ||
        g->phase != C545D_E_ACTIVE || g->stop_latched || g->accepted[track] == UINT64_MAX) return false;
    ++g->accepted[track]; return true;
}
static inline bool c545d_epoch_request(C545dEpochGate *g, C545dEpochReason reason) {
    if (!g || reason < C545D_E_TRANSPORT || reason > C545D_E_MUX_REFUSAL || g->phase == C545D_E_FAILED) return false;
    if (reason == C545D_E_OPERATOR) g->stop_latched = true;
    /* Keep legacy enum values and priorities. A subsequent domain, stall,
     * operator or mux failure overrides a qualified audio loss. */
    if (g->reason == C545D_E_AUDIO_SOURCE_LOSS || g->reason == C545D_E_AUDIO_OWNERSHIP_LOSS ||
        g->reason == C545D_E_CLOCK_FORWARD_PENDING) {
        if (reason > C545D_E_TRANSPORT || g->reason == C545D_E_CLOCK_FORWARD_PENDING) g->reason = reason;
    } else if (reason > g->reason) g->reason = reason;
    if (g->phase == C545D_E_ACTIVE) g->phase = C545D_E_DRAINING;
    return true;
}
/* Explicit, serialized audio-loss eligibility. The caller owns evidence
 * collection: receiver silence alone or TCP readiness is not source proof.
 * This does not authorize a retry until the epoch is safely sealed. */
static inline bool c545d_epoch_request_audio_loss(C545dEpochGate *g, uint64_t gen,
        unsigned mask, bool evidence_qualified) {
    if (!g || !gen || g->generation != gen || g->phase != C545D_E_ACTIVE ||
        g->reason != C545D_E_NONE || g->stop_latched || !evidence_qualified || mask != 4u ||
        !g->accepted[0] || !g->accepted[1] || !g->accepted[2] || !g->opened_fragments)
        return false;
    g->reason = C545D_E_AUDIO_SOURCE_LOSS;
    g->phase = C545D_E_DRAINING;
    return true;
}
/* Distinct owner-side loss, never a generic STALL or network failure.
 * The serialized adapter must prove the isolated unexplained audio pull,
 * a valid generation and no competing error/pressure. Retry still needs
 * actual EOS, graph teardown and the adapter's independent media checks. */
static inline bool c545d_epoch_request_audio_ownership_loss(C545dEpochGate *g, uint64_t gen,
        unsigned mask, bool evidence_qualified) {
    if (!g || !gen || g->generation != gen || g->phase != C545D_E_ACTIVE ||
        g->reason != C545D_E_NONE || g->stop_latched || !evidence_qualified || mask != 4u ||
        !g->accepted[0] || !g->accepted[1] || !g->accepted[2] || !g->opened_fragments)
        return false;
    g->reason = C545D_E_AUDIO_OWNERSHIP_LOSS;
    g->phase = C545D_E_DRAINING;
    return true;
}
/* Distinct pending-clock boundary: not a missing pull, not an unknown domain.
 * Experimental adapter must first validate the unadmitted pending sample and
 * reserve a single-use hold ticket. Generic sealed resume stays prohibited. */
static inline bool c545d_epoch_request_forward_pending(C545dEpochGate *g, uint64_t gen,
        bool evidence_qualified) {
    if (!g || !gen || g->generation != gen || g->phase != C545D_E_ACTIVE ||
        g->reason != C545D_E_NONE || g->stop_latched || !evidence_qualified ||
        !g->accepted[0] || !g->accepted[1] || !g->accepted[2] || !g->opened_fragments)
        return false;
    g->reason = C545D_E_CLOCK_FORWARD_PENDING;
    g->phase = C545D_E_DRAINING;
    return true;
}
/* Caller reports verified fragment messages, not file existence. Counts only;
 * a separate identity/path audit is required. Supports close/open overlap. */
static inline bool c545d_epoch_fragment(C545dEpochGate *g, uint64_t gen, bool opened) {
    if (!g || gen != g->generation || g->phase >= C545D_E_SEALED || g->output_eos) return false;
    if (opened) {
        if (g->opened_fragments == UINT64_MAX) return false;
        ++g->opened_fragments;
    } else {
        if (g->closed_fragments >= g->opened_fragments) return false;
        ++g->closed_fragments;
    }
    return true;
}
/* Only after actual GST_FLOW_OK, after startup and pending ownership has
 * been resolved by caller. Never use this to send EOS or discard buffers. */
static inline bool c545d_epoch_track_eos(C545dEpochGate *g, uint64_t gen, unsigned track) {
    if (!g || gen != g->generation || track >= C545D_EPOCH_TRACKS || g->phase != C545D_E_DRAINING ||
        (g->eos_mask & (1u << track))) return false;
    g->eos_mask |= 1u << track; return true;
}
static inline bool c545d_epoch_output_eos(C545dEpochGate *g, uint64_t gen) {
    if (!g || gen != g->generation || g->phase != C545D_E_DRAINING ||
        g->eos_mask != C545D_EPOCH_ALL || !g->opened_fragments ||
        g->closed_fragments != g->opened_fragments || g->output_eos) return false;
    g->output_eos = true; return true;
}
/* All three queues empty, no pending references, graph NULL confirmed.
 * Caller separately validates media, paths, file integrity and clock trust. */
static inline bool c545d_epoch_seal(C545dEpochGate *g, uint64_t gen, bool empty, bool quiesced) {
    if (!g || gen != g->generation || g->phase != C545D_E_DRAINING || !g->output_eos || !empty || !quiesced) return false;
    g->phase = C545D_E_SEALED; return true;
}
/* Separate no-output startup disposition. Never manufacture EOS or a
 * sealed MP4. The owner must independently establish qualified audio input
 * absence, no output ever started, all unadmitted ownership resolved and
 * both graphs NULL. Unknown, clock, output and generic stalls are terminal. */
static inline bool c545d_epoch_empty_audio_abort(C545dEpochGate *g, uint64_t gen,
        bool evidence_qualified, bool output_never_started, bool empty, bool quiesced) {
    if (!g || !gen || g->generation != gen || g->phase != C545D_E_ACTIVE ||
        g->reason != C545D_E_NONE || g->stop_latched || !evidence_qualified ||
        !output_never_started || !empty || !quiesced || g->opened_fragments ||
        g->closed_fragments || g->accepted[0] || g->accepted[1] || g->accepted[2] ||
        g->output_eos || g->eos_mask) return false;
    g->reason = C545D_E_AUDIO_SOURCE_LOSS;
    g->phase = C545D_E_EMPTY_AUDIO_ABORT;
    return true;
}
static inline void c545d_epoch_fail(C545dEpochGate *g) { if (g) g->phase = C545D_E_FAILED; }
static inline bool c545d_epoch_recoverable(const C545dEpochGate *g) {
    return g && !g->stop_latched &&
        ((g->phase == C545D_E_SEALED &&
          (g->reason == C545D_E_TRANSPORT || g->reason == C545D_E_AUDIO_SOURCE_LOSS ||
           g->reason == C545D_E_AUDIO_OWNERSHIP_LOSS)) ||
         (g->phase == C545D_E_EMPTY_AUDIO_ABORT && g->reason == C545D_E_AUDIO_SOURCE_LOSS));
}
/* Only a safely sealed transport-fault or qualified audio-loss epoch may advance. The caller must
 * additionally establish transport and clock trust and honor session stop. */
static inline bool c545d_epoch_resume(C545dEpochGate *g, uint64_t gen) {
    if (!c545d_epoch_recoverable(g) || gen <= g->generation) return false;
    memset(g, 0, sizeof *g); g->generation = gen; return true;
}
#endif
