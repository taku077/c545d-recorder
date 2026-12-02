/* Fixed-size per-track admission progress watchdog. Serialized caller.
 * The caller excludes tracks with intentional EOS and starts monitoring
 * only after the qualified startup batch has drained. Not a clock oracle. */
#ifndef C545D_TRACK_PROGRESS_H
#define C545D_TRACK_PROGRESS_H
#include <stdint.h>
#include <stdbool.h>
typedef struct {
    uint64_t count[3], advanced_at[3], last_poll;
    bool initialized;
} C545dTrackProgress;
static inline bool c545d_track_poll(C545dTrackProgress *p, uint64_t now,
        const uint64_t count[3], unsigned live_mask, uint64_t timeout,
        unsigned *stalled) {
    if (!p || !count || !stalled || !timeout || (live_mask & ~7u) ||
        (p->initialized && now < p->last_poll)) return false;
    *stalled=0;
    for (unsigned k=0;k<3;k++)
        if (p->initialized && count[k]<p->count[k]) return false;
    for (unsigned k=0;k<3;k++) {
        if (!p->initialized || count[k]!=p->count[k] || !(live_mask & (1u<<k)))
            p->advanced_at[k]=now;
        p->count[k]=count[k];
        if ((live_mask & (1u<<k)) && now-p->advanced_at[k]>=timeout)
            *stalled|=1u<<k;
    }
    p->initialized=true; p->last_poll=now; return true;
}
/* Attribute only independently observed causes. FULL still triggers the
 * protective drain; it does not identify the track that stopped moving.
 * Pull silence during pressure is ambiguous at the appsink boundary. */
typedef struct {
    uint64_t pulled_at, offered_at, pulls_after_offer;
} C545dTrackInput;

typedef struct {
    unsigned withheld, starved;
} C545dTrackCause;

static inline C545dTrackCause c545d_track_cause(const C545dTrackInput input[3],
        uint64_t now, unsigned live, unsigned stalled, unsigned full,
        uint64_t full_timeout, uint64_t stall_timeout) {
    C545dTrackCause cause={0};
    for (unsigned k=0;k<3;k++) {
        unsigned bit=1u<<k;
        if (!(live&bit)) continue;
        if (!(full&bit) && input[k].pulls_after_offer &&
            now-input[k].pulled_at<full_timeout && now-input[k].offered_at>=full_timeout)
            cause.withheld|=bit;
        if (!full && (stalled&bit) && now-input[k].pulled_at>=stall_timeout)
            cause.starved|=bit;
    }
    return cause;
}
#endif
