/* Post-rtspsrc input observations, not camera or wire-level fault evidence.
 * One owner samples and classifies per graph generation. No I/O, allocation,
 * fixture dependencies or decision to resume a sealed epoch. */
#ifndef C545D_AUDIO_INPUT_WATCH_H
#define C545D_AUDIO_INPUT_WATCH_H
#include "c545d_epoch_gate.h"
#include "c545d_track_progress.h"

#define C545D_RX_HISTORY 16u
#define C545D_AUDIO_INPUT_SAMPLE_MS 200u
#define C545D_AUDIO_TRACK_MASK 4u

typedef struct {
    uint64_t tick, ingress[3], pulled[3], admitted[3];
    unsigned pressure, queued[3], pending;
} C545dRxRow;

typedef struct {
    C545dRxRow row[C545D_RX_HISTORY];
    uint64_t generation;
    unsigned n;
    bool bad;
} C545dRxHistory;

typedef struct {
    uint64_t generation, span_ms;
    unsigned mask, moving, ingress_moving, pressure;
    bool valid;
} C545dRxCandidate;

/* UINT64_MAX is a permanent invalid/saturated reading within this generation. */
static inline void c545d_rx_count_add(uint64_t *count, uint64_t increment) {
    *count = increment > UINT64_MAX - *count ? UINT64_MAX : *count + increment;
}

static inline void c545d_rx_begin(C545dRxHistory *h, uint64_t generation) {
    memset(h, 0, sizeof *h);
    h->generation = generation;
}

static inline bool c545d_rx_record(C545dRxHistory *h, uint64_t generation, const C545dRxRow *r) {
    if (!h || !r || !generation || generation != h->generation || h->bad ||
        h->n > C545D_RX_HISTORY) return false;
    const C545dRxRow *p = h->n ? &h->row[h->n - 1] : NULL;
    bool valid = !((r->pressure | r->pending) & ~C545D_EPOCH_ALL) && (!p || r->tick >= p->tick);
    for (unsigned k = 0; k < 3; k++) {
        if (r->ingress[k] == UINT64_MAX || r->pulled[k] == UINT64_MAX || r->admitted[k] == UINT64_MAX ||
            (p && (r->ingress[k] < p->ingress[k] || r->pulled[k] < p->pulled[k] ||
                   r->admitted[k] < p->admitted[k]))) valid = false;
    }
    if (!valid) {
        h->bad = true;
        return false;
    }
    if (h->n == C545D_RX_HISTORY) {
        for (unsigned j = 1; j < h->n; j++) h->row[j - 1] = h->row[j];
        h->n--;
    }
    h->row[h->n++] = *r;
    return true;
}

static inline C545dRxCandidate c545d_rx_candidate(const C545dRxHistory *h) {
    C545dRxCandidate v = {0};
    if (!h || !h->generation || h->bad || h->n < 2 || h->n > C545D_RX_HISTORY) return v;
    const C545dRxRow *b = &h->row[h->n - 1];
    unsigned i = 0;
    while (i + 1 < h->n && b->tick - h->row[i].tick > 2500) i++;
    const C545dRxRow *a = &h->row[i];
    v.span_ms = b->tick - a->tick;
    if (v.span_ms < 2000) return v;
    for (unsigned j = i + 1; j < h->n; j++)
        if (h->row[j].tick - h->row[j - 1].tick > 500) return v;
    v.valid = true;
    v.generation = h->generation;
    for (unsigned k = 0; k < 3; k++) {
        unsigned bit = 1u << k;
        if (b->ingress[k] != a->ingress[k]) v.ingress_moving |= bit;
        if (b->ingress[k] != a->ingress[k] || b->pulled[k] != a->pulled[k] ||
            b->admitted[k] != a->admitted[k]) v.moving |= bit;
        for (unsigned j = i; j < h->n; j++) {
            const C545dRxRow *r = &h->row[j];
            if (((r->pressure | r->pending) & bit) || r->queued[k]) v.pressure |= bit;
        }
    }
    for (unsigned k = 0; k < 3; k++) {
        unsigned bit = 1u << k, peers = C545D_EPOCH_ALL ^ bit;
        if (a->ingress[k] && a->pulled[k] && a->admitted[k] && !((v.moving | v.pressure) & bit) &&
            (v.ingress_moving & peers) == peers) v.mask |= bit;
    }
    return v;
}

typedef enum {
    C545D_AUDIO_INPUT_UNKNOWN, C545D_AUDIO_INPUT_PROGRESS, C545D_AUDIO_INPUT_ABSENT,
    C545D_AUDIO_INPUT_PRESSURE, C545D_AUDIO_INPUT_ALL_QUIET, C545D_AUDIO_INPUT_EOS,
    C545D_AUDIO_INPUT_TERMINAL
} C545dAudioInputState;

/* Use only the candidate returned from the current fresh observation, or a
 * zero candidate when unavailable. Admission timeout comes from the existing
 * watchdog. Actual EOS and terminal reasons take precedence over silence. */
static inline C545dAudioInputState c545d_audio_input_classify(C545dRxCandidate observation,
        const C545dEpochGate *epoch, unsigned live, unsigned stalled, unsigned full,
        C545dTrackCause cause) {
    if (!epoch || !epoch->generation) return C545D_AUDIO_INPUT_UNKNOWN;
    if (epoch->phase != C545D_E_ACTIVE || epoch->reason != C545D_E_NONE || epoch->stop_latched)
        return C545D_AUDIO_INPUT_TERMINAL;
    if ((live | stalled | full | cause.starved | cause.withheld) & ~C545D_EPOCH_ALL)
        return C545D_AUDIO_INPUT_UNKNOWN;
    if (live != C545D_EPOCH_ALL) return C545D_AUDIO_INPUT_EOS;
    if (full || cause.withheld) return C545D_AUDIO_INPUT_PRESSURE;
    if (!observation.valid || observation.generation != epoch->generation)
        return C545D_AUDIO_INPUT_UNKNOWN;
    if ((observation.pressure & C545D_AUDIO_TRACK_MASK) && (stalled & C545D_AUDIO_TRACK_MASK))
        return C545D_AUDIO_INPUT_PRESSURE;
    if (!observation.moving) return C545D_AUDIO_INPUT_ALL_QUIET;
    if (observation.moving & C545D_AUDIO_TRACK_MASK) return C545D_AUDIO_INPUT_PROGRESS;
    if (stalled == C545D_AUDIO_TRACK_MASK && cause.starved == C545D_AUDIO_TRACK_MASK &&
        observation.mask == C545D_AUDIO_TRACK_MASK) return C545D_AUDIO_INPUT_ABSENT;
    return C545D_AUDIO_INPUT_UNKNOWN;
}

/* Pre-admission recovery observation: deliberately separate from the live
 * loss classifier, which requires previously admitted audio. The owner
 * provides a FRESH successfully sampled row, verified negotiated/linked
 * live tracks, and the existing bounded startup deadline result. A failed
 * sample is NULL, never the previous row. This is receiver absence evidence
 * only; it cannot authorize retry without the separate empty-graph cleanup
 * and session-episode checks. No new startup deadline is set here. */
static inline bool c545d_audio_startup_absent(C545dRxHistory *h,
        const C545dEpochGate *epoch, const C545dRxRow *fresh,
        unsigned negotiated, unsigned live, bool deadline_elapsed,
        bool output_never_started) {
    if (!h || !epoch || !fresh || !epoch->generation ||
        epoch->phase != C545D_E_ACTIVE || epoch->reason != C545D_E_NONE ||
        epoch->stop_latched || epoch->opened_fragments || epoch->closed_fragments ||
        epoch->accepted[0] || epoch->accepted[1] || epoch->accepted[2] ||
        epoch->eos_mask || epoch->output_eos || !output_never_started ||
        negotiated != C545D_EPOCH_ALL || live != C545D_EPOCH_ALL) return false;
    if (!c545d_rx_record(h, epoch->generation, fresh)) return false;
    if (!deadline_elapsed) return false;
    C545dRxCandidate v = c545d_rx_candidate(h);
    if (!v.valid || v.generation != epoch->generation ||
        (v.ingress_moving & 3u) != 3u || (v.moving & 4u) ||
        (v.pressure & 4u)) return false;
    const C545dRxRow *last = &h->row[h->n-1];
    unsigned i=0;
    while (i+1<h->n && last->tick-h->row[i].tick>2500) i++;
    const C545dRxRow *first=&h->row[i];
    if (last->ingress[2] || last->pulled[2] ||
        last->pulled[0]<=first->pulled[0] || last->pulled[1]<=first->pulled[1])
        return false;
    for (unsigned j=i;j<h->n;j++) {
        const C545dRxRow *row=&h->row[j];
        if (row->pressure || row->pending || row->admitted[0] ||
            row->admitted[1] || row->admitted[2] || row->queued[2])
            return false;
    }
    return true;
}
#endif
