/* Serialized retry scheduling. No I/O, sleeps, threads or cancellation
 * ownership. The caller checks its stop latch before and after each probe.
 * Zero budgets mean no artificial outage deadline or attempt limit. */
#ifndef C545D_RETRY_POLICY_H
#define C545D_RETRY_POLICY_H
#include <stdint.h>
#include <stdbool.h>
typedef struct {
    uint64_t attempts, attempt_limit;
    int64_t start_us, last_us, deadline_us;
    uint32_t delay_ms, max_delay_ms;
    bool initialized, bounded_time;
} C545dRetryPolicy;

static inline bool c545d_retry_init(C545dRetryPolicy *p, int64_t now,
        int64_t budget_us, uint64_t attempts, uint32_t initial_ms, uint32_t cap_ms) {
    if (!p || p->initialized || now < 0 || budget_us < 0 ||
        !initial_ms || initial_ms > cap_ms ||
        (budget_us && now > INT64_MAX-budget_us)) return false;
    p->attempts=0; p->attempt_limit=attempts;
    p->start_us=p->last_us=now;
    p->deadline_us=budget_us ? now+budget_us : INT64_MAX;
    p->delay_ms=initial_ms; p->max_delay_ms=cap_ms;
    p->bounded_time=budget_us!=0; p->initialized=true; return true;
}
static inline bool c545d_retry_available(const C545dRetryPolicy *p, int64_t now) {
    return p && p->initialized && now>=p->last_us && now<p->deadline_us &&
        p->attempts<UINT64_MAX && (!p->attempt_limit || p->attempts<p->attempt_limit);
}
static inline bool c545d_retry_attempt(C545dRetryPolicy *p, int64_t now) {
    if (!c545d_retry_available(p,now)) return false;
    p->last_us=now; ++p->attempts; return true;
}
/* Called after a failed probe. Delay is capped and monotonic time cannot
 * overflow. Never launch another probe once cancellation is observed. */
static inline bool c545d_retry_backoff(C545dRetryPolicy *p, int64_t now, int64_t *until) {
    if (!until || !c545d_retry_available(p,now) || !p->attempts) return false;
    int64_t span=(int64_t)p->delay_ms*1000;
    *until=span>p->deadline_us-now ? p->deadline_us : now+span;
    p->last_us=now;
    p->delay_ms=p->delay_ms>p->max_delay_ms/2u ? p->max_delay_ms : p->delay_ms*2u;
    return true;
}
#endif
