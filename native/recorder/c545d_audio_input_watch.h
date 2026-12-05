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
#endif
