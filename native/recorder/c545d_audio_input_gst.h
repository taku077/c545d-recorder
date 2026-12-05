/* GStreamer ingress observation at the sink pad of a post-rtspsrc queue.
 * The graph owner attaches, samples and detaches. Each installed probe owns
 * its counter until GStreamer has released the callback, including in-flight
 * dispatch. Callbacks never access the graph owner's storage. */
#ifndef C545D_AUDIO_INPUT_GST_H
#define C545D_AUDIO_INPUT_GST_H
#include <gst/gst.h>
#include "c545d_audio_input_watch.h"

typedef struct {
    GMutex lock;
    uint64_t packets;
} C545dRtpCounter;

typedef struct {
    GstElement *queue;
    GstPad *pad;
    gulong token;
    C545dRtpCounter *counter;
} C545dRtpTap;

static inline void c545d_rtp_counter_free(gpointer data) {
    C545dRtpCounter *counter = data;
    g_mutex_clear(&counter->lock);
    g_free(counter);
}

static inline GstPadProbeReturn c545d_rtp_tap_count(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
    (void)pad;
    C545dRtpCounter *counter = data;
    guint packets = 1;
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER_LIST)
        packets = gst_buffer_list_length(GST_PAD_PROBE_INFO_BUFFER_LIST(info));
    g_mutex_lock(&counter->lock);
    c545d_rx_count_add(&counter->packets, packets);
    g_mutex_unlock(&counter->lock);
    return GST_PAD_PROBE_OK;
}

static inline bool c545d_rtp_tap_attach(C545dRtpTap *tap, GstElement *queue) {
    if (!queue || tap->pad) return false;
    tap->pad = gst_element_get_static_pad(queue, "sink");
    if (!tap->pad) return false;
    tap->queue = gst_object_ref(queue);
    tap->counter = g_new0(C545dRtpCounter, 1);
    g_mutex_init(&tap->counter->lock);
    /* This data probe is nonblocking and never removes itself. */
    tap->token = gst_pad_add_probe(tap->pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST,
        c545d_rtp_tap_count, tap->counter, c545d_rtp_counter_free);
    return tap->token != 0;
}

static inline void c545d_rtp_tap_detach(C545dRtpTap *tap) {
    if (tap->token) gst_pad_remove_probe(tap->pad, tap->token);
    gst_clear_object(&tap->pad);
    gst_clear_object(&tap->queue);
    tap->token = 0;
    tap->counter = NULL;
}

/* Counter and queue levels are sampled independently. Skip a contended
 * reading instead of waiting for a streaming thread or reusing old data. */
static inline bool c545d_rtp_tap_sample(const C545dRtpTap *tap, C545dRxRow *row, unsigned track) {
    if (track >= 3 || !tap->token || !g_mutex_trylock(&tap->counter->lock)) return false;
    row->ingress[track] = tap->counter->packets;
    g_mutex_unlock(&tap->counter->lock);
    guint bytes, max_buffers, max_bytes;
    guint64 time, max_time;
    g_object_get(tap->queue, "current-level-buffers", &row->queued[track], "current-level-bytes", &bytes,
        "current-level-time", &time, "max-size-buffers", &max_buffers, "max-size-bytes", &max_bytes,
        "max-size-time", &max_time, NULL);
    if ((max_buffers && row->queued[track] >= max_buffers) || (max_bytes && bytes >= max_bytes) ||
        (max_time && time >= max_time)) row->pressure |= 1u << track;
    return true;
}

/* Startup evidence from the existing rtpbin receive pads, before its
 * dynamically created output pads. Owner owns the watch; signal closures
 * hold independent references. No new pads, stream filtering, state change
 * or retry permission. Limited to one wide video and one wide audio stream.
 * This only observes the local RTP manager, not the physical source. */
#define C545D_MANAGER_PAD_CAP 8u
typedef struct {
    GstPad *pad;
    gulong token;
    C545dRtpCounter *counter;
} C545dManagerSlot;
typedef struct {
    gint refs;
    GMutex lock;
    GstElement *manager;
    gulong select_id, manager_id, pad_id;
    C545dManagerSlot slot[C545D_MANAGER_PAD_CAP];
    guint selected, id[2]; /* video, audio; no guessed SDP numbering */
    gboolean closed, bad;
} C545dStartupManager;
typedef struct {
    uint64_t video_packets, audio_packets;
    gboolean valid;
} C545dStartupManagerSample;
static inline C545dStartupManager *c545d_manager_ref(C545dStartupManager *w) {
    g_atomic_int_inc(&w->refs);
    return w;
}
static inline void c545d_manager_unref(C545dStartupManager *w) {
    if (g_atomic_int_dec_and_test(&w->refs)) {
        g_mutex_clear(&w->lock);
        g_free(w);
    }
}
static inline void c545d_manager_closure_free(gpointer data, GClosure *closure) {
    (void)closure;
    c545d_manager_unref(data);
}
static inline gboolean c545d_manager_select(GstElement *src, guint num, GstCaps *caps, gpointer data) {
    (void)src;
    C545dStartupManager *w=data;
    const gchar *media=NULL;
    gboolean consistent=caps && gst_caps_get_size(caps)>0;
    if (consistent) for (guint i=0;i<gst_caps_get_size(caps);i++) {
        const GstStructure *s=gst_caps_get_structure(caps,i);
        const gchar *m=gst_structure_get_string(s,"media");
        /* In 1.28.8 select-stream runs BEFORE SETUP: SDP caps use
         * application/x-unknown; transport configuration later renames
         * them to application/x-rtp. This is selection evidence only.
         * Actual RTP manager pad activity/link and counts remain required. */
        if ((!gst_structure_has_name(s,"application/x-unknown") &&
             !gst_structure_has_name(s,"application/x-rtp")) || !m ||
            (media && g_strcmp0(media,m))) {consistent=FALSE;break;}
        media=m;
    }
    g_mutex_lock(&w->lock);
    if (!w->closed) {
        if (!consistent) w->bad=TRUE;
        else if (!g_strcmp0(media,"video") || !g_strcmp0(media,"audio")) {
            guint k=!g_strcmp0(media,"audio")?1u:0u, bit=1u<<k;
            if (num>=C545D_MANAGER_PAD_CAP ||
                ((w->selected&bit) && w->id[k]!=num) ||
                ((w->selected&(3u^bit)) && w->id[1u-k]==num)) w->bad=TRUE;
            else {w->selected|=bit;w->id[k]=num;}
        }
    }
    g_mutex_unlock(&w->lock);
    return TRUE; /* same selection as the existing unfiltered graph */
}
static inline void c545d_manager_attach_pad(C545dStartupManager *w, GstPad *pad) {
    const gchar *prefix="recv_rtp_sink_", *name=GST_PAD_NAME(pad);
    if (!g_str_has_prefix(name,prefix)) return;
    const gchar *suffix=name+strlen(prefix);
    gchar *end=NULL;
    guint64 id=g_ascii_strtoull(suffix,&end,10);
    g_mutex_lock(&w->lock);
    if (w->closed) goto done;
    if (!g_ascii_isdigit(*suffix) || !end || *end || id>=C545D_MANAGER_PAD_CAP ||
        GST_PAD_DIRECTION(pad)!=GST_PAD_SINK) {w->bad=TRUE;goto done;}
    C545dManagerSlot *s=&w->slot[id];
    if (s->pad) {if (s->pad!=pad) w->bad=TRUE;goto done;}
    s->pad=gst_object_ref(pad);
    s->counter=g_new0(C545dRtpCounter,1);
    g_mutex_init(&s->counter->lock);
    s->token=gst_pad_add_probe(pad,GST_PAD_PROBE_TYPE_BUFFER|GST_PAD_PROBE_TYPE_BUFFER_LIST,
        c545d_rtp_tap_count,s->counter,c545d_rtp_counter_free);
    if (!s->token) {s->counter=NULL;w->bad=TRUE;}
done:
    g_mutex_unlock(&w->lock);
}
static inline void c545d_manager_pad_added(GstElement *manager,GstPad *pad,gpointer data) {
    (void)manager;c545d_manager_attach_pad(data,pad);
}
static inline gboolean c545d_manager_existing(GstElement *manager,GstPad *pad,gpointer data) {
    (void)manager;c545d_manager_attach_pad(data,pad);return TRUE;
}
static inline void c545d_manager_created(GstElement *src,GstElement *manager,gpointer data) {
    (void)src;C545dStartupManager *w=data;
    g_mutex_lock(&w->lock);
    if (w->closed) {g_mutex_unlock(&w->lock);return;}
    if (w->manager) {w->bad=TRUE;g_mutex_unlock(&w->lock);return;}
    w->manager=gst_object_ref(manager);
    w->pad_id=g_signal_connect_data(manager,"pad-added",G_CALLBACK(c545d_manager_pad_added),
        c545d_manager_ref(w),c545d_manager_closure_free,(GConnectFlags)0);
    if (!w->pad_id) w->bad=TRUE;
    g_mutex_unlock(&w->lock);
    if (!gst_element_foreach_sink_pad(manager,c545d_manager_existing,w)) {
        g_mutex_lock(&w->lock);w->bad=TRUE;g_mutex_unlock(&w->lock);
    }
}
static inline C545dStartupManager *c545d_manager_watch(GstElement *src) {
    C545dStartupManager *w=g_new0(C545dStartupManager,1);
    w->refs=1;g_mutex_init(&w->lock);
    w->select_id=g_signal_connect_data(src,"select-stream",G_CALLBACK(c545d_manager_select),
        c545d_manager_ref(w),c545d_manager_closure_free,(GConnectFlags)0);
    w->manager_id=g_signal_connect_data(src,"new-manager",G_CALLBACK(c545d_manager_created),
        c545d_manager_ref(w),c545d_manager_closure_free,(GConnectFlags)0);
    if (!w->select_id || !w->manager_id) w->bad=TRUE;
    return w;
}
/* Owner calls only before close. Never report a contended/ambiguous
 * reading as zero. Pad activity/link checks are separate sampled evidence,
 * not an atomic assertion of the entire RTSP control session. */
static inline C545dStartupManagerSample c545d_manager_sample(C545dStartupManager *w) {
    C545dStartupManagerSample v={0};
    GstPad *pads[2]={0};uint64_t counts[2]={0};
    if (!w || !g_mutex_trylock(&w->lock)) return v;
    if (!w->closed && !w->bad && w->selected==3u && w->manager) {
        v.valid=TRUE;
        for (guint k=0;k<2;k++) {
            C545dManagerSlot *s=&w->slot[w->id[k]];
            if (!s->pad || !s->token || !s->counter || !g_mutex_trylock(&s->counter->lock)) {
                v.valid=FALSE;break;
            }
            counts[k]=s->counter->packets;
            g_mutex_unlock(&s->counter->lock);
            pads[k]=gst_object_ref(s->pad);
            if (counts[k]==UINT64_MAX) {v.valid=FALSE;break;}
        }
    }
    g_mutex_unlock(&w->lock);
    for (guint k=0;k<2;k++) {
        if (!pads[k] || !gst_pad_is_active(pads[k]) || !gst_pad_is_linked(pads[k])) v.valid=FALSE;
        gst_clear_object(&pads[k]);
    }
    if (v.valid) {v.video_packets=counts[0];v.audio_packets=counts[1];}
    return v;
}
static inline void c545d_manager_close(C545dStartupManager *w,GstElement *src) {
    if (!w) return;
    g_mutex_lock(&w->lock);w->closed=TRUE;g_mutex_unlock(&w->lock);
    if (w->select_id) g_signal_handler_disconnect(src,w->select_id);
    if (w->manager_id) g_signal_handler_disconnect(src,w->manager_id);
    if (w->manager && w->pad_id) g_signal_handler_disconnect(w->manager,w->pad_id);
    for (guint i=0;i<C545D_MANAGER_PAD_CAP;i++) {
        C545dManagerSlot *s=&w->slot[i];
        if (s->token) gst_pad_remove_probe(s->pad,s->token);
        gst_clear_object(&s->pad);
    }
    gst_clear_object(&w->manager);
    c545d_manager_unref(w);
}
#endif
