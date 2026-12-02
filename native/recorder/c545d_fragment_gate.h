/* Experimental synchronous splitmuxsink fragment identity contract.
 * Serialized caller, fixed storage; no path creation or filesystem trust.
 * Use a fresh private output directory for each generation. */
#ifndef C545D_FRAGMENT_GATE_H
#define C545D_FRAGMENT_GATE_H
#include "c545d_epoch_gate.h"
#include <stdio.h>
#include <string.h>
#include <limits.h>
#define C545D_FRAGMENT_PATH_CAP 1024u

typedef struct {
    uint64_t generation, next_id, opened_at, last_closed_at;
    bool pending, initialized;
    char prefix[C545D_FRAGMENT_PATH_CAP];
} C545dFragmentGate;

/* prefix is an exact, caller-validated absolute path ending in segment-.
 * The graph uses prefix + %010d.mp4, start-index=0, max-files=0.
 * Only synchronous finalization (one in-flight fragment) is supported. */
static inline bool c545d_fragment_begin(C545dFragmentGate *f, const C545dEpochGate *e,
                                        const char *prefix) {
    if (!f || !e || !prefix || f->initialized || !e->generation ||
        e->phase != C545D_E_ACTIVE || e->opened_fragments || e->closed_fragments) return false;
    size_t n = strlen(prefix);
    if (!n || n > C545D_FRAGMENT_PATH_CAP - 15u || strchr(prefix, '%')) return false;
    *f = (C545dFragmentGate){0};
    memcpy(f->prefix, prefix, n + 1u);
    f->generation = e->generation; f->initialized = true; return true;
}

static inline bool c545d_fragment_event(C545dFragmentGate *f, C545dEpochGate *e,
        uint64_t generation, uint64_t id, const char *location, uint64_t running_ns,
        bool opened) {
    char expected[C545D_FRAGMENT_PATH_CAP];
    if (!f || !e || !location || !f->initialized || generation != f->generation ||
        generation != e->generation || id != f->next_id || id > INT_MAX ||
        running_ns == UINT64_MAX || opened == f->pending) return false;
    if (e->closed_fragments != f->next_id ||
        e->opened_fragments != f->next_id + (f->pending ? 1u : 0u)) return false;
    int n = snprintf(expected, sizeof expected, "%s%010d.mp4", f->prefix, (int)id);
    if (n < 0 || (size_t)n >= sizeof expected || strcmp(expected, location)) return false;
    if (opened) {
        if (id && running_ns < f->last_closed_at) return false;
    } else if (running_ns < f->opened_at) return false;
    if (!c545d_epoch_fragment(e, generation, opened)) return false;
    if (opened) { f->opened_at = running_ns; f->pending = true; }
    else { f->last_closed_at = running_ns; f->pending = false; ++f->next_id; }
    return true;
}
/* This validates event correspondence, NOT the on-disk file or MP4 content. */
static inline bool c545d_fragment_complete(const C545dFragmentGate *f, const C545dEpochGate *e) {
    return f && e && f->initialized && f->generation == e->generation && !f->pending &&
        f->next_id && f->next_id == e->closed_fragments && f->next_id == e->opened_fragments;
}
#endif
