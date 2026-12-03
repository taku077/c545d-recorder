/* CI-only, pure admission decision. No allocation, queue, timestamp rewrite,
 * clock commit or EOS side effect. Caller must establish all peer endpoints
 * from committed admission, not unqualified input or output queue levels.
 * All three tracks required: finite EOS/startup handling is NOT qualified. */
#ifndef C545D_CI_LEAD_POLICY_H
#define C545D_CI_LEAD_POLICY_H
#include <stdint.h>
#include <stdbool.h>
typedef enum {
    C545D_LEAD_INVALID, C545D_LEAD_ALLOW, C545D_LEAD_DEFER,
    C545D_LEAD_WAIT_EXPIRED
} C545dLeadDecision;
static inline C545dLeadDecision c545d_lead_decide(
    const uint64_t committed_end[3], unsigned valid_mask, unsigned track,
    uint64_t proposed_pts, uint64_t duration, uint64_t lead_limit,
    bool waiting, uint64_t wait_since, uint64_t now, uint64_t wait_limit) {
    if (!committed_end || valid_mask != 7u || track >= 3u ||
        !duration || !lead_limit || !wait_limit ||
        proposed_pts == UINT64_MAX || duration == UINT64_MAX ||
        duration >= UINT64_MAX - proposed_pts ||
        (waiting && wait_since > now) || (!waiting && wait_since))
        return C545D_LEAD_INVALID;
    for (unsigned k=0;k<3;k++)
        if (!committed_end[k] || committed_end[k] == UINT64_MAX)
            return C545D_LEAD_INVALID;
    uint64_t end=proposed_pts+duration;
    if (end <= committed_end[track]) return C545D_LEAD_INVALID;
    unsigned a=(track+1u)%3u,b=(track+2u)%3u;
    uint64_t peer=committed_end[a]<committed_end[b]?committed_end[a]:committed_end[b];
    if (end<=peer || end-peer<=lead_limit) return C545D_LEAD_ALLOW;
    if (waiting && now-wait_since>=wait_limit)
        return C545D_LEAD_WAIT_EXPIRED;
    return C545D_LEAD_DEFER;
}
#endif
