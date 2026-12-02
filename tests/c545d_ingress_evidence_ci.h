/* Synthetic fixture offline evidence only. Never a stop/retry decision.
 * Counts are deltas in an externally aligned observation window after settling.
 * Source and receiver counters need not have the same packet granularity.
 * Missing source evidence is NOT zero source progress. No injection target input.
 */
#ifndef C545D_INGRESS_EVIDENCE_CI_H
#define C545D_INGRESS_EVIDENCE_CI_H
#include <stdbool.h>
#include <stdint.h>
typedef struct {
    uint64_t source_seen, source_sent, source_dropped;
    uint64_t ingress, pulled, admitted;
    bool source_valid, receiver_valid, pressure;
} C545dIngressWindow;
typedef struct {
    unsigned silent_ingress, source_suppression, pressure_observed;
    unsigned pull_without_admission, ambiguous, missing_evidence;
} C545dIngressEvidence;
static inline bool c545d_ingress_evidence(const C545dIngressWindow rows[3],
        unsigned live, C545dIngressEvidence *out) {
    if (!rows || !out || !live || (live & ~7u)) return false;
    C545dIngressEvidence e={0};
    for (unsigned k=0;k<3;k++) {
        unsigned bit=1u<<k;
        const C545dIngressWindow *r=&rows[k];
        if (!(live&bit)) continue;
        if (r->source_valid && (r->source_sent>r->source_seen ||
            r->source_dropped!=r->source_seen-r->source_sent)) return false;
        if (!r->receiver_valid) {e.missing_evidence|=bit; continue;}
        if (r->pressure) e.pressure_observed|=bit;
        if (!r->ingress) e.silent_ingress|=bit;
        if (r->pulled && !r->admitted && !r->pressure) e.pull_without_admission|=bit;
        /* Source-side suppression is established only by independent source
         * evidence plus receiver silence; cannot infer it from FULL or silence.
         * Pressure on a peer is not evidence against observed suppression. */
        if (r->source_valid && r->source_seen && !r->source_sent &&
            r->source_dropped==r->source_seen && !r->ingress && !r->pulled && !r->admitted)
            e.source_suppression|=bit;
        if (!r->source_valid) e.missing_evidence|=bit;
        if ((!r->ingress || !r->admitted) && !(e.source_suppression&bit) &&
            !(e.pull_without_admission&bit)) e.ambiguous|=bit;
    }
    *out=e; return true;
}
#endif
