/* Recorder session coordinator. One owner drives the epoch and media graph.
 * Other threads may request stop; join them before clearing the session.
 * The owner retains the graph through cooperative drain and cleanup. */
#ifndef C545D_SESSION_H
#define C545D_SESSION_H

#include <gio/gio.h>
#include "c545d_epoch_gate.h"
#include "c545d_retry_policy.h"

typedef enum {
    C545D_SESSION_STARTING,
    C545D_SESSION_GRAPH_OWNED,
    C545D_SESSION_SEALED,
    C545D_SESSION_STOPPED,
    C545D_SESSION_FAILED
} C545dSessionState;

typedef struct {
    GMutex lock;
    GCond cond;
    GCancellable *cancel;
    gchar *id;
    C545dEpochGate epoch; /* owner thread only */
    C545dSessionState state;
    gboolean stopped, waiting;
    gboolean audio_episode; /* owner only; persists across graph generations */
} C545dSession;

static inline void c545d_session_init(C545dSession *s) {
    g_mutex_init(&s->lock);
    g_cond_init(&s->cond);
    s->cancel = g_cancellable_new();
    s->id = g_uuid_string_random();
    s->state = C545D_SESSION_STARTING;
}

static inline void c545d_session_clear(C545dSession *s) {
    g_free(s->id);
    g_clear_object(&s->cancel);
    g_cond_clear(&s->cond);
    g_mutex_clear(&s->lock);
}

static inline gboolean c545d_session_stopped(C545dSession *s) {
    g_mutex_lock(&s->lock);
    gboolean stopped = s->stopped;
    g_mutex_unlock(&s->lock);
    return stopped;
}

/* Route a stop only to the intended session identity. Cancellation may call
 * user code synchronously, so deliver it outside the state mutex. */
static inline gboolean c545d_session_request_stop(C545dSession *s, const gchar *id) {
    if (g_strcmp0(id, s->id) != 0) return FALSE;
    g_mutex_lock(&s->lock);
    s->stopped = TRUE;
    if (s->state != C545D_SESSION_GRAPH_OWNED && s->state != C545D_SESSION_FAILED)
        s->state = C545D_SESSION_STOPPED;
    g_cond_broadcast(&s->cond);
    g_mutex_unlock(&s->lock);
    g_cancellable_cancel(s->cancel);
    return TRUE;
}

static inline gboolean c545d_session_wait(C545dSession *s, gint64 until) {
    g_mutex_lock(&s->lock);
    s->waiting = TRUE;
    g_cond_broadcast(&s->cond);
    while (!s->stopped && g_get_monotonic_time() < until)
        if (!g_cond_wait_until(&s->cond, &s->lock, until)) break;
    s->waiting = FALSE;
    gboolean keep = !s->stopped;
    g_mutex_unlock(&s->lock);
    return keep;
}

static inline gboolean c545d_session_resume(C545dSession *s, uint64_t generation) {
    g_mutex_lock(&s->lock);
    gboolean ready = FALSE;
    if (s->stopped) {
        if (s->epoch.generation) c545d_epoch_request(&s->epoch, C545D_E_OPERATOR);
    } else if (s->state == C545D_SESSION_SEALED) {
        ready = c545d_epoch_resume(&s->epoch, generation);
        if (ready) s->state = C545D_SESSION_STARTING;
    }
    g_mutex_unlock(&s->lock);
    return ready;
}

/* Resume reserves a generation. A separate claim arbitrates the gap between
 * that reservation and graph construction. After a claim the owner must
 * observe stop around blocking startup calls, then release the graph. */
static inline gboolean c545d_session_claim_graph(C545dSession *s, uint64_t generation) {
    g_mutex_lock(&s->lock);
    gboolean claimed = !s->stopped && s->state == C545D_SESSION_STARTING &&
        s->epoch.generation == generation && s->epoch.phase == C545D_E_ACTIVE;
    if (claimed) s->state = C545D_SESSION_GRAPH_OWNED;
    g_mutex_unlock(&s->lock);
    return claimed;
}

static inline gboolean c545d_session_finish_graph(C545dSession *s, gboolean clean) {
    g_mutex_lock(&s->lock);
    gboolean valid = s->state == C545D_SESSION_GRAPH_OWNED && clean &&
        (s->epoch.phase == C545D_E_SEALED ||
         (s->audio_episode && s->epoch.phase == C545D_E_EMPTY_AUDIO_ABORT) ||
         (s->stopped && s->epoch.phase == C545D_E_DRAINING && !s->epoch.opened_fragments &&
          !s->epoch.accepted[0] && !s->epoch.accepted[1] && !s->epoch.accepted[2]));
    if (s->stopped && s->epoch.generation) c545d_epoch_request(&s->epoch, C545D_E_OPERATOR);
    s->state = !valid ? C545D_SESSION_FAILED :
        s->stopped ? C545D_SESSION_STOPPED : C545D_SESSION_SEALED;
    g_mutex_unlock(&s->lock);
    return valid;
}

/* Owner-only path for a first or audio-retry generation that never
 * admitted or opened media. No fabricated EOS. Enter the first audio
 * episode only after successful empty-abort validation under the stop lock. */
static inline gboolean c545d_session_finish_audio_startup(C545dSession *s, uint64_t gen,
        gboolean evidence_qualified, gboolean output_never_started,
        gboolean empty, gboolean quiesced) {
    g_mutex_lock(&s->lock);
    gboolean eligible = s->state == C545D_SESSION_GRAPH_OWNED &&
        (s->audio_episode || gen == 1) && !s->stopped &&
        c545d_epoch_empty_audio_abort(&s->epoch, gen,
            evidence_qualified, output_never_started, empty, quiesced);
    if (eligible) {
        s->audio_episode = TRUE;
        s->state = C545D_SESSION_SEALED;
    }
    g_mutex_unlock(&s->lock);
    return eligible;
}
/* Only the owner may end an episode on independently sustained, qualified
 * three-track progress; neither TCP readiness nor elapsed wall time alone.
 * The adapter must supply that proof. No new stability threshold here. */
static inline gboolean c545d_session_audio_stable(C545dSession *s, uint64_t gen,
        gboolean sustained_qualified) {
    g_mutex_lock(&s->lock);
    gboolean ok = s->audio_episode && !s->stopped && sustained_qualified &&
        s->state == C545D_SESSION_GRAPH_OWNED && s->epoch.generation == gen &&
        s->epoch.phase == C545D_E_ACTIVE && s->epoch.reason == C545D_E_NONE &&
        s->epoch.accepted[0] && s->epoch.accepted[1] && s->epoch.accepted[2] &&
        s->epoch.opened_fragments;
    if (ok) s->audio_episode = FALSE;
    g_mutex_unlock(&s->lock);
    return ok;
}

/* Production retry policy is unbounded over the session lifetime.
 * The caller supplies a cancellable, individually bounded probe. */
typedef gboolean (*C545dSessionProbe)(GCancellable *cancel, gpointer data);
typedef void (*C545dSessionProbeResult)(uint64_t attempts, gboolean connected,
                                       uint32_t delay_ms, gpointer data);
typedef enum { C545D_RETRY_READY, C545D_RETRY_STOPPED, C545D_RETRY_FAILED } C545dSessionRetry;

static inline C545dSessionRetry c545d_session_retry(C545dSession *s, C545dRetryPolicy *policy,
        C545dSessionProbe probe, C545dSessionProbeResult result, gpointer data) {
    while (!c545d_session_stopped(s) && c545d_retry_attempt(policy, g_get_monotonic_time())) {
        gboolean connected = probe(s->cancel, data);
        if (c545d_session_stopped(s)) return C545D_RETRY_STOPPED;
        if (result) result(policy->attempts, connected, connected ? 0 : policy->delay_ms, data);
        if (connected) return C545D_RETRY_READY;
        int64_t until = 0;
        if (!c545d_retry_backoff(policy, g_get_monotonic_time(), &until)) break;
        if (!c545d_session_wait(s, until)) return C545D_RETRY_STOPPED;
    }
    return c545d_session_stopped(s) ? C545D_RETRY_STOPPED : C545D_RETRY_FAILED;
}

typedef gboolean (*C545dSessionGraph)(C545dSession *session, uint64_t generation, gpointer data);

/* The graph adapter claims the generation, owns all media, and finishes the
 * claim only after cleanup. An adapter declining a stopped claim can return
 * success with state STOPPED. Production passes zero retry budget and limit.
 * There is no duration or epoch-count limit in this driver. */
static inline gboolean c545d_session_run(C545dSession *s, C545dSessionGraph graph,
        C545dSessionProbe probe, C545dSessionProbeResult result, gpointer data,
        int64_t retry_budget_us, uint64_t retry_limit) {
    if (!c545d_epoch_begin(&s->epoch, 1)) return FALSE;
    C545dRetryPolicy audio_policy = {0};
    for (;;) {
        if (c545d_session_stopped(s)) return TRUE;
        if (!graph(s, s->epoch.generation, data)) return FALSE;
        g_mutex_lock(&s->lock);
        C545dSessionState state = s->state;
        g_mutex_unlock(&s->lock);
        if (state == C545D_SESSION_STOPPED) return TRUE;
        if (state != C545D_SESSION_SEALED) return FALSE;
        if (!c545d_epoch_recoverable(&s->epoch))
            return s->epoch.reason == C545D_E_OPERATOR;
        C545dRetryPolicy transport_policy = {0};
        if (!s->audio_episode) {
            audio_policy = (C545dRetryPolicy){0};
            if (s->epoch.reason == C545D_E_AUDIO_SOURCE_LOSS ||
                s->epoch.reason == C545D_E_AUDIO_OWNERSHIP_LOSS)
                s->audio_episode = TRUE;
        }
        C545dRetryPolicy *policy = s->audio_episode ? &audio_policy : &transport_policy;
        if (!policy->initialized) {
            if (!c545d_retry_init(policy, g_get_monotonic_time(), retry_budget_us,
                                  retry_limit, 250, 4000)) return FALSE;
        } else {
            /* Previous probe succeeded but its graph did not prove sustained
             * recovery. Charge another delay before any new connection. */
            int64_t until = 0;
            if (!c545d_retry_backoff(policy, g_get_monotonic_time(), &until))
                return c545d_session_stopped(s);
            if (!c545d_session_wait(s, until)) return TRUE;
        }
        C545dSessionRetry retry = c545d_session_retry(s, policy, probe, result, data);
        if (retry == C545D_RETRY_STOPPED) return TRUE;
        if (retry != C545D_RETRY_READY) return FALSE;
        if (s->audio_episode) {
            int64_t now = g_get_monotonic_time();
            if (now < policy->last_us || now >= policy->deadline_us)
                return c545d_session_stopped(s);
        }
        if (!c545d_session_resume(s, s->epoch.generation + 1))
            return c545d_session_stopped(s);
    }
}

#endif
