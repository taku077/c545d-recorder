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
#endif
