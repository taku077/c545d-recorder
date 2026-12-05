#include "../native/recorder/c545d_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    C545dSession *session;
    GSocket *listener;
    guint16 port;
    GMutex lock;
    GCond cond;
    gboolean returned;
    gboolean connect_seen;
    gboolean cancelled;
    gint64 requested_at;
    gint64 latency_us;
} PendingConnect;

static gpointer hold_proxy_response(gpointer data) {
    PendingConnect *trial = data;
    GSocket *peer = g_socket_accept(trial->listener, NULL, NULL);
    gchar request[256] = {0};
    gsize received = 0;
    if (peer) {
        g_socket_set_timeout(peer, 5);
        while (received < sizeof(request) - 1) {
            gssize n = g_socket_receive(peer, request + received, sizeof(request) - 1 - received, NULL, NULL);
            if (n <= 0) break;
            received += (gsize)n;
            if (strstr(request, "\r\n\r\n")) break;
        }
    }
    trial->connect_seen = g_str_has_prefix(request, "CONNECT ") && strstr(request, "\r\n\r\n");
    trial->requested_at = g_get_monotonic_time();
    c545d_session_request_stop(trial->session, trial->session->id);
    /* Keep the peer open, with no response, until GIO returns. This rules
     * out EOF as the cause and synchronizes on actual handshake bytes. */
    g_mutex_lock(&trial->lock);
    gint64 deadline = g_get_monotonic_time() + 6 * G_TIME_SPAN_SECOND;
    while (!trial->returned)
        if (!g_cond_wait_until(&trial->cond, &trial->lock, deadline)) break;
    g_mutex_unlock(&trial->lock);
    if (peer) g_object_unref(peer);
    return NULL;
}

static gboolean connect_probe(GCancellable *cancel, gpointer data) {
    PendingConnect *trial = data;
    GSocketClient *client = g_socket_client_new();
    gchar *proxy_uri = g_strdup_printf("http://127.0.0.1:%u", trial->port);
    GProxyResolver *resolver = g_simple_proxy_resolver_new(proxy_uri, NULL);
    g_socket_client_set_proxy_resolver(client, resolver);
    g_socket_client_set_timeout(client, 5);
    GError *error = NULL;
    GSocketConnection *peer = g_socket_client_connect_to_uri(client, "http://127.0.0.1:9", 9, cancel, &error);
    gint64 returned_at = g_get_monotonic_time();
    trial->cancelled = !peer && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_mutex_lock(&trial->lock);
    trial->returned = TRUE;
    g_cond_signal(&trial->cond);
    g_mutex_unlock(&trial->lock);
    if (peer) g_object_unref(peer);
    g_clear_error(&error);
    g_object_unref(resolver);
    g_object_unref(client);
    g_free(proxy_uri);
    trial->latency_us = returned_at;
    return FALSE;
}

static void verify_pending_connect(void) {
    C545dSession session = {0};
    c545d_session_init(&session);
    PendingConnect trial = {.session = &session};
    g_mutex_init(&trial.lock);
    g_cond_init(&trial.cond);
    trial.listener = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
    assert(trial.listener);
    GInetAddress *loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
    GSocketAddress *local = g_inet_socket_address_new(loopback, 0);
    assert(g_socket_bind(trial.listener, local, FALSE, NULL));
    assert(g_socket_listen(trial.listener, NULL));
    g_socket_set_timeout(trial.listener, 5);
    GSocketAddress *bound = g_socket_get_local_address(trial.listener, NULL);
    assert(bound);
    trial.port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound));
    GThread *server = g_thread_new("pending-connect-peer", hold_proxy_response, &trial);
    C545dRetryPolicy policy = {0};
    assert(c545d_retry_init(&policy, g_get_monotonic_time(), 0, 0, 250, 4000));
    C545dSessionRetry result = c545d_session_retry(&session, &policy, connect_probe, NULL, &trial);
    g_thread_join(server);
    gint64 latency = trial.latency_us - trial.requested_at;
    printf("C545D_SESSION_CONNECT,request_seen=%u,cancelled=%u,attempts=%llu,latency_us=%lld\n",
           trial.connect_seen, trial.cancelled, (unsigned long long)policy.attempts, (long long)latency);
    assert(result == C545D_RETRY_STOPPED && trial.connect_seen && trial.cancelled &&
           policy.attempts == 1 && latency >= 0 && latency < G_TIME_SPAN_SECOND);
    g_object_unref(bound);
    g_object_unref(local);
    g_object_unref(loopback);
    g_object_unref(trial.listener);
    g_cond_clear(&trial.cond);
    g_mutex_clear(&trial.lock);
    c545d_session_clear(&session);
}

static gpointer stop_reserved_generation(gpointer data) {
    C545dSession *session = data;
    assert(c545d_session_request_stop(session, session->id));
    return NULL;
}

static gboolean ready_probe(GCancellable *cancel, gpointer data) {
    unsigned *probes = data;
    ++*probes;
    return !g_cancellable_is_cancelled(cancel);
}

static gboolean exercise_graph(C545dSession *session, uint64_t generation, gpointer data) {
    const unsigned *probes = data;
    assert(generation == (uint64_t)*probes + 1);
    if (generation == 131) {
        /* The driver advanced the generation already. Another thread
         * completes Stop before the adapter can claim graph ownership. */
        GThread *stop = g_thread_new("stop-after-resume", stop_reserved_generation, session);
        g_thread_join(stop);
        assert(!c545d_session_claim_graph(session, generation));
        return TRUE;
    }
    assert(c545d_session_claim_graph(session, generation));
    assert(!c545d_session_claim_graph(session, generation));
    C545dEpochGate *epoch = &session->epoch;
    assert(c545d_epoch_fragment(epoch, generation, TRUE));
    for (unsigned track = 0; track < 3; ++track)
        assert(c545d_epoch_accept(epoch, generation, track));
    assert(c545d_epoch_request(epoch, C545D_E_TRANSPORT));
    for (unsigned track = 0; track < 3; ++track)
        assert(c545d_epoch_track_eos(epoch, generation, track));
    assert(c545d_epoch_fragment(epoch, generation, FALSE));
    assert(c545d_epoch_output_eos(epoch, generation));
    assert(c545d_epoch_seal(epoch, generation, TRUE, TRUE));
    return c545d_session_finish_graph(session, TRUE);
}

static void verify_session_isolation(void) {
    C545dSession old = {0}, fresh = {0};
    c545d_session_init(&old);
    unsigned probes = 0;
    assert(c545d_session_run(&old, exercise_graph, ready_probe, NULL, &probes, 0, 0));
    assert(probes == 130 && old.epoch.generation == 131 && old.state == C545D_SESSION_STOPPED);
    c545d_session_init(&fresh);
    assert(g_strcmp0(old.id, fresh.id));
    assert(!c545d_session_request_stop(&fresh, old.id));
    assert(!c545d_session_stopped(&fresh) && !g_cancellable_is_cancelled(fresh.cancel));
    assert(c545d_epoch_begin(&fresh.epoch, 1));
    assert(c545d_session_claim_graph(&fresh, 1));
    /* An incomplete graph drain cannot be reused after Stop. */
    assert(c545d_session_request_stop(&fresh, fresh.id));
    assert(!c545d_session_finish_graph(&fresh, TRUE));
    assert(fresh.state == C545D_SESSION_FAILED && !c545d_session_resume(&fresh, 2));
    puts("C545D_SESSION_LIFECYCLE_PASS,recovered=130,post_resume_launch_blocked=1,stale_stop_rejected=1,incomplete_drain_rejected=1");
    c545d_session_clear(&fresh);
    c545d_session_clear(&old);
}

/* No actual RTSP here: exercise the real session driver and epoch gate
 * with explicit synthetic evidence, including failure priority and Stop. */
static void seed_audio_epoch(C545dEpochGate *e) {
    assert(c545d_epoch_begin(e, 1));
    assert(c545d_epoch_fragment(e, 1, true));
    for (unsigned k=0;k<3;k++) assert(c545d_epoch_accept(e, 1, k));
}
static void finish_audio_epoch(C545dEpochGate *e) {
    for (unsigned k=0;k<3;k++) assert(c545d_epoch_track_eos(e, 1, k));
    assert(c545d_epoch_fragment(e, 1, false));
    assert(c545d_epoch_output_eos(e, 1));
    assert(!c545d_epoch_seal(e, 1, false, true));
    assert(!c545d_epoch_seal(e, 1, true, false));
    assert(c545d_epoch_seal(e, 1, true, true));
}
static gboolean audio_loss_graph(C545dSession *s, uint64_t gen, gpointer data) {
    unsigned *probes=data;
    assert(c545d_session_claim_graph(s, gen));
    assert(c545d_epoch_fragment(&s->epoch, gen, true));
    for (unsigned k=0;k<3;k++) assert(c545d_epoch_accept(&s->epoch, gen, k));
    if(gen==1){
        assert(*probes==0);
        assert(c545d_epoch_request_audio_loss(&s->epoch, gen, 4, true));
        assert(!c545d_epoch_recoverable(&s->epoch));
        finish_audio_epoch(&s->epoch);
    }else{
        assert(gen==2 && *probes==1);
        assert(s->epoch.reason==C545D_E_NONE);
        assert(c545d_epoch_request(&s->epoch, C545D_E_OPERATOR));
        for(unsigned k=0;k<3;k++) assert(c545d_epoch_track_eos(&s->epoch,gen,k));
        assert(c545d_epoch_fragment(&s->epoch,gen,false));
        assert(c545d_epoch_output_eos(&s->epoch,gen));
        assert(c545d_epoch_seal(&s->epoch,gen,true,true));
    }
    return c545d_session_finish_graph(s,TRUE);
}
static void verify_audio_loss_gate(void) {
    C545dEpochGate e={0};
    seed_audio_epoch(&e);
    assert(!c545d_epoch_request(&e,C545D_E_AUDIO_SOURCE_LOSS));
    assert(!c545d_epoch_request_audio_loss(&e,2,4,true));
    assert(!c545d_epoch_request_audio_loss(&e,1,4,false));
    for(unsigned mask=0;mask<8;mask++) if(mask!=4)
        assert(!c545d_epoch_request_audio_loss(&e,1,mask,true));
    assert(e.phase==C545D_E_ACTIVE && e.reason==C545D_E_NONE);
    assert(c545d_epoch_request_audio_loss(&e,1,4,true));
    assert(!c545d_epoch_request_audio_loss(&e,1,4,true));
    assert(!c545d_epoch_recoverable(&e) && !c545d_epoch_resume(&e,2));
    assert(!c545d_epoch_output_eos(&e,1));
    finish_audio_epoch(&e);
    assert(c545d_epoch_recoverable(&e) && !c545d_epoch_resume(&e,1));
    assert(c545d_epoch_resume(&e,2) && e.reason==C545D_E_NONE);
    const C545dEpochReason blocked[]={C545D_E_DOMAIN,C545D_E_STALL,C545D_E_OPERATOR,C545D_E_MUX_REFUSAL};
    for(unsigned i=0;i<sizeof(blocked)/sizeof(blocked[0]);i++){
        memset(&e,0,sizeof(e));seed_audio_epoch(&e);
        assert(c545d_epoch_request_audio_loss(&e,1,4,true));
        assert(c545d_epoch_request(&e,blocked[i]));
        finish_audio_epoch(&e);
        assert(e.reason==blocked[i] && !c545d_epoch_recoverable(&e) && !c545d_epoch_resume(&e,2));
    }
    memset(&e,0,sizeof(e));seed_audio_epoch(&e);e.accepted[2]=0;
    assert(!c545d_epoch_request_audio_loss(&e,1,4,true));
    C545dSession s={0};c545d_session_init(&s);unsigned probes=0;
    assert(c545d_session_run(&s,audio_loss_graph,ready_probe,NULL,&probes,0,0));
    assert(probes==1 && s.epoch.generation==2 && s.epoch.stop_latched);
    c545d_session_clear(&s);
    C545dSession stopped={0};c545d_session_init(&stopped);
    seed_audio_epoch(&stopped.epoch);
    assert(c545d_session_claim_graph(&stopped,1));
    assert(c545d_epoch_request_audio_loss(&stopped.epoch,1,4,true));
    finish_audio_epoch(&stopped.epoch);
    assert(c545d_session_finish_graph(&stopped,TRUE));
    assert(c545d_session_request_stop(&stopped,stopped.id));
    assert(!c545d_session_resume(&stopped,2));
    c545d_session_clear(&stopped);
    puts("C545D_AUDIO_LOSS_GATE_PASS,distinct_reason=1,synthetic_driver_resume=1,invalid_evidence_blocked=1,incomplete_drain_blocked=1,terminal_priority=1,stop_blocked=1,actual_rtsp=0,publication=0");
}
static void verify_audio_ownership_gate(void) {
    C545dEpochGate e={0};
    seed_audio_epoch(&e);
    assert(!c545d_epoch_request(&e,C545D_E_AUDIO_OWNERSHIP_LOSS));
    assert(!c545d_epoch_request_audio_ownership_loss(&e,2,4,true));
    assert(!c545d_epoch_request_audio_ownership_loss(&e,1,4,false));
    for(unsigned mask=0;mask<8;mask++) if(mask!=4)
        assert(!c545d_epoch_request_audio_ownership_loss(&e,1,mask,true));
    assert(c545d_epoch_request_audio_ownership_loss(&e,1,4,true));
    assert(!c545d_epoch_request_audio_ownership_loss(&e,1,4,true));
    assert(!c545d_epoch_recoverable(&e) && !c545d_epoch_resume(&e,2));
    assert(c545d_epoch_request(&e,C545D_E_TRANSPORT));
    assert(e.reason==C545D_E_AUDIO_OWNERSHIP_LOSS);
    finish_audio_epoch(&e);
    assert(c545d_epoch_resume(&e,2) && e.reason==C545D_E_NONE);
    const C545dEpochReason blocked[]={C545D_E_DOMAIN,C545D_E_STALL,C545D_E_OPERATOR,C545D_E_MUX_REFUSAL};
    for(unsigned i=0;i<sizeof(blocked)/sizeof(blocked[0]);i++){
        memset(&e,0,sizeof(e));seed_audio_epoch(&e);
        assert(c545d_epoch_request_audio_ownership_loss(&e,1,4,true));
        assert(c545d_epoch_request(&e,blocked[i]));
        finish_audio_epoch(&e);
        assert(e.reason==blocked[i] && !c545d_epoch_recoverable(&e) && !c545d_epoch_resume(&e,2));
    }
    memset(&e,0,sizeof(e));seed_audio_epoch(&e);e.accepted[2]=0;
    assert(!c545d_epoch_request_audio_ownership_loss(&e,1,4,true));
    memset(&e,0,sizeof(e));assert(c545d_epoch_begin(&e,1));
    assert(!c545d_epoch_request_audio_ownership_loss(&e,1,4,true));
    puts("C545D_AUDIO_OWNERSHIP_GATE_PASS,distinct_reason=1,invalid_evidence_blocked=1,incomplete_drain_blocked=1,terminal_priority=1,actual_rtsp=0,publication=0");
}
/* Actual coordinator with synthetic graph outcomes, no RTSP. */
typedef struct {
    unsigned graphs, probes;
    uint64_t attempts[8];
    gint64 at[8];
    gboolean reset, terminal, initial, ownership;
} AudioEpisodeTrial;
static gboolean episode_probe(GCancellable *cancel, gpointer data) {
    AudioEpisodeTrial *t=data;
    assert(t->probes<8);
    t->at[t->probes++]=g_get_monotonic_time();
    return !g_cancellable_is_cancelled(cancel);
}
static void episode_result(uint64_t attempts, gboolean connected, uint32_t delay, gpointer data) {
    AudioEpisodeTrial *t=data;
    assert(connected && !delay && t->probes);
    t->attempts[t->probes-1]=attempts;
}
static gboolean episode_graph(C545dSession *s, uint64_t gen, gpointer data) {
    AudioEpisodeTrial *t=data;
    assert(gen==++t->graphs && c545d_session_claim_graph(s,gen));
    if(gen==2||(gen==1&&t->initial)){
        assert(!c545d_session_audio_stable(s,gen,TRUE));
        assert(!c545d_session_finish_audio_startup(s,gen,FALSE,TRUE,TRUE,TRUE));
        assert(!c545d_session_finish_audio_startup(s,gen,TRUE,FALSE,TRUE,TRUE));
        assert(!c545d_session_finish_audio_startup(s,gen,TRUE,TRUE,FALSE,TRUE));
        assert(!c545d_session_finish_audio_startup(s,gen,TRUE,TRUE,TRUE,FALSE));
        assert(!c545d_session_finish_audio_startup(s,gen+1,TRUE,TRUE,TRUE,TRUE));
        assert(c545d_session_finish_audio_startup(s,gen,TRUE,TRUE,TRUE,TRUE));
        assert(s->audio_episode && s->epoch.phase==C545D_E_EMPTY_AUDIO_ABORT && !s->epoch.output_eos);
        return TRUE;
    }
    assert(c545d_epoch_fragment(&s->epoch,gen,TRUE));
    for(unsigned k=0;k<3;k++)assert(c545d_epoch_accept(&s->epoch,gen,k));
    if(gen==3 && t->reset){
        assert(!c545d_session_audio_stable(s,gen,FALSE));
        assert(!c545d_session_audio_stable(s,gen-1,TRUE));
        assert(c545d_session_audio_stable(s,gen,TRUE));
    }
    assert(!c545d_session_finish_audio_startup(s,gen,TRUE,TRUE,TRUE,TRUE));
    if(gen==3 && t->terminal) assert(c545d_epoch_request(&s->epoch,C545D_E_MUX_REFUSAL));
    else if(gen==4 && t->reset) assert(c545d_epoch_request(&s->epoch,C545D_E_OPERATOR));
    else if(t->ownership) assert(c545d_epoch_request_audio_ownership_loss(&s->epoch,gen,4,TRUE));
    else assert(c545d_epoch_request_audio_loss(&s->epoch,gen,4,TRUE));
    for(unsigned k=0;k<3;k++)assert(c545d_epoch_track_eos(&s->epoch,gen,k));
    assert(c545d_epoch_fragment(&s->epoch,gen,FALSE));
    assert(c545d_epoch_output_eos(&s->epoch,gen));
    assert(c545d_epoch_seal(&s->epoch,gen,TRUE,TRUE));
    return c545d_session_finish_graph(s,TRUE);
}
static gpointer stop_episode_wait(gpointer data) {
    C545dSession *s=data;
    g_mutex_lock(&s->lock);
    gint64 deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
    while(!s->waiting && !s->stopped)
        if(!g_cond_wait_until(&s->cond,&s->lock,deadline))break;
    gboolean waiting=s->waiting;
    g_mutex_unlock(&s->lock);
    assert(waiting);
    assert(c545d_session_request_stop(s,s->id));
    return NULL;
}
static void verify_audio_episode(void) {
    for(unsigned mode=0;mode<3;mode++){
        C545dSession s={0};c545d_session_init(&s);
        AudioEpisodeTrial t={0};t.reset=mode==1;t.terminal=mode==2;
        gboolean ok=c545d_session_run(&s,episode_graph,episode_probe,episode_result,&t,0,2);
        assert(ok==t.reset);
        assert(t.probes==(t.reset?3u:2u) && t.graphs==t.probes+1);
        assert(t.attempts[0]==1 && t.attempts[1]==2);
        assert(t.at[1]-t.at[0]>=250000);
        if(t.reset) assert(t.attempts[2]==1);
        if(t.terminal) assert(s.epoch.reason==C545D_E_MUX_REFUSAL);
        c545d_session_clear(&s);
    }
    C545dSession s={0};c545d_session_init(&s);
    AudioEpisodeTrial t={0};
    GThread *stop=g_thread_new("audio-episode-stop",stop_episode_wait,&s);
    assert(c545d_session_run(&s,episode_graph,episode_probe,episode_result,&t,0,0));
    g_thread_join(stop);
    assert(t.probes==1 && t.graphs==2 && c545d_session_stopped(&s));
    c545d_session_clear(&s);
    puts("C545D_AUDIO_EPISODE_PASS,empty_startup=1,cross_generation_limit=1,backoff=1,explicit_stable_reset=1,terminal_block=1,stop_wait=1,actual_rtsp=0");
    C545dSession initial={0};c545d_session_init(&initial);
    AudioEpisodeTrial first={0};first.initial=TRUE;first.reset=TRUE;
    assert(c545d_session_run(&initial,episode_graph,episode_probe,episode_result,&first,0,2));
    assert(first.graphs==4 && first.probes==3 && first.attempts[0]==1 &&
        first.attempts[1]==2 && first.attempts[2]==1 && first.at[1]-first.at[0]>=250000);
    c545d_session_clear(&initial);
    C545dSession blocked={0};c545d_session_init(&blocked);
    assert(c545d_epoch_begin(&blocked.epoch,1)&&c545d_session_claim_graph(&blocked,1));
    assert(!c545d_session_finish_audio_startup(&blocked,1,FALSE,TRUE,TRUE,TRUE)&&!blocked.audio_episode);
    assert(c545d_session_request_stop(&blocked,blocked.id));
    assert(!c545d_session_finish_audio_startup(&blocked,1,TRUE,TRUE,TRUE,TRUE)&&!blocked.audio_episode);
    c545d_session_clear(&blocked);
    puts("C545D_INITIAL_AUDIO_EPISODE_PASS,first_empty=1,second_empty=1,shared_limit=1,reset=1,stop_block=1,actual_rtsp=0");
}
static void verify_ownership_episode(void) {
    for(unsigned mode=0;mode<3;mode++){
        C545dSession s={0};c545d_session_init(&s);
        AudioEpisodeTrial t={0};t.ownership=TRUE;t.reset=mode==1;t.terminal=mode==2;
        gboolean ok=c545d_session_run(&s,episode_graph,episode_probe,episode_result,&t,0,2);
        assert(ok==t.reset && t.probes==(t.reset?3u:2u) && t.graphs==t.probes+1);
        assert(t.attempts[0]==1 && t.attempts[1]==2 && t.at[1]-t.at[0]>=250000);
        if(t.reset) assert(t.attempts[2]==1);
        if(t.terminal) assert(s.epoch.reason==C545D_E_MUX_REFUSAL);
        c545d_session_clear(&s);
    }
    C545dSession s={0};c545d_session_init(&s);
    AudioEpisodeTrial t={0};t.ownership=TRUE;
    GThread *stop=g_thread_new("ownership-episode-stop",stop_episode_wait,&s);
    assert(c545d_session_run(&s,episode_graph,episode_probe,episode_result,&t,0,0));
    g_thread_join(stop);
    assert(t.probes==1 && t.graphs==2 && c545d_session_stopped(&s));
    c545d_session_clear(&s);
    puts("C545D_AUDIO_OWNERSHIP_EPISODE_PASS,shared_limit=1,backoff=1,explicit_stable_reset=1,terminal_block=1,stop_wait=1,actual_rtsp=0,publication=0");
}
int main(void) {
    verify_audio_ownership_gate();
    verify_ownership_episode();
    verify_audio_episode();
    verify_audio_loss_gate();
    verify_pending_connect();
    verify_session_isolation();
    return 0;
}
