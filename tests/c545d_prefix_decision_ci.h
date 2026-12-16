/* CI-only state for one second-prefix candidate on one exclusive appsrc.
 * Caller serializes all operations with one gate mutex. No I/O here. */
#ifndef C545D_PREFIX_DECISION_CI_H
#define C545D_PREFIX_DECISION_CI_H
#include <stdbool.h>
#include <stdint.h>
typedef struct { uint64_t pts, duration, bytes; } C545dPrefixKey;
typedef enum { PREFIX_PENDING, PREFIX_COMMITTED, PREFIX_REJECTED } C545dPrefixDecision;
typedef enum { PREFIX_PRIOR, PREFIX_CANDIDATE, PREFIX_UNKNOWN } C545dPrefixVisit;
typedef struct {
    C545dPrefixKey prior, candidate;
    C545dPrefixDecision decision;
    bool prior_seen, candidate_seen, delivered, dropped, fault;
} C545dPrefixState;
static inline bool prefix_key_equal(C545dPrefixKey a, C545dPrefixKey b) {
    return a.pts==b.pts && a.duration==b.duration && a.bytes==b.bytes;
}
static inline bool prefix_state_init(C545dPrefixState *s, C545dPrefixKey prior, C545dPrefixKey candidate) {
    if (!prior.bytes || !candidate.bytes || !prior.duration || !candidate.duration ||
        prior.pts==UINT64_MAX || candidate.pts==UINT64_MAX || candidate.pts<=prior.pts) return false;
    *s=(C545dPrefixState){.prior=prior,.candidate=candidate};
    return true;
}
static inline C545dPrefixVisit prefix_state_visit(C545dPrefixState *s, C545dPrefixKey key) {
    if (!s->prior_seen && !s->candidate_seen && prefix_key_equal(key,s->prior)) {
        s->prior_seen=true; return PREFIX_PRIOR;
    }
    if (!s->candidate_seen && prefix_key_equal(key,s->candidate)) {
        s->candidate_seen=true; return PREFIX_CANDIDATE;
    }
    s->fault=true;
    if (s->decision==PREFIX_PENDING) s->decision=PREFIX_REJECTED;
    return PREFIX_UNKNOWN;
}
static inline bool prefix_state_commit(C545dPrefixState *s) {
    if (s->decision!=PREFIX_PENDING || s->fault) return false;
    s->decision=PREFIX_COMMITTED; return true;
}
static inline void prefix_state_reject(C545dPrefixState *s) {
    if (s->decision==PREFIX_PENDING) s->decision=PREFIX_REJECTED;
}
static inline bool prefix_state_release(C545dPrefixState *s) {
    if (!s->candidate_seen || s->delivered || s->dropped || s->decision==PREFIX_PENDING) {
        s->fault=true; return false;
    }
    if (s->decision==PREFIX_COMMITTED) { s->delivered=true; return true; }
    s->dropped=true; return false;
}
static inline bool prefix_state_drained(const C545dPrefixState *s, bool enqueued) {
    return !s->fault && (s->decision==PREFIX_COMMITTED ?
        enqueued && s->candidate_seen && s->delivered && !s->dropped :
        s->decision==PREFIX_REJECTED && !s->delivered &&
        (enqueued ? s->candidate_seen && s->dropped : !s->candidate_seen && !s->dropped));
}
#endif
