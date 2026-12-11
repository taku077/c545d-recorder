"""CI-only synchronous splitmux/qtmux handoff, on top of qualified native mux patch.
Not a release plugin. No changes to the installed recorder or media files."""
import hashlib
from pathlib import Path
import sys
from patch_c545d_qtmux_preroll_ci import apply, once

def checked(path, expected):
    data=path.read_bytes()
    digest=hashlib.sha1(b"blob "+str(len(data)).encode()+b"\0"+data).hexdigest()
    if digest!=expected:
        raise ValueError("unexpected upstream blob "+path.name)
    return data.decode("utf-8")

def patch(isomp4, multifile, source_version="1.28.9"):
    # Existing tested mux-side serialization; keep its strict validations.
    apply(isomp4, source_version)
    q=isomp4/"gstqtmux.c"
    c=q.read_text(encoding="utf-8")
    anchor="static GstFlowReturn\ngst_qt_mux_add_buffer (GstQTMux * qtmux, GstQTMuxPad * pad, GstBuffer * buf)"
    helpers="""/* Private splitmux handshake. Only a successful mux write and complete
 * stop_file may seed the next synchronous fragment. Object data is local
 * to one muxer; no reference back to the muxer. */
#define C545D_ENABLED "c545d-ci-rollover-enabled"
#define C545D_ARMED "c545d-ci-rollover-armed"
#define C545D_SEALED "c545d-ci-rollover-sealed"
#define C545D_LAST "c545d-ci-rollover-last"
#define C545D_CAPS "c545d-ci-rollover-caps"

static void
c545d_clear_carry (GstQTMux *qtmux)
{
  g_object_set_data (G_OBJECT (qtmux), C545D_ARMED, NULL);
  g_object_set_data (G_OBJECT (qtmux), C545D_SEALED, NULL);
  g_object_set_data (G_OBJECT (qtmux), C545D_LAST, NULL);
  g_object_set_data (G_OBJECT (qtmux), C545D_CAPS, NULL);
}

/* Deep copy only the last complete original access unit, with a fixed
 * maximum byte count; do not retain arbitrary metadata or source memory. */
static GstBuffer *
c545d_copy_last_au (GstQTMux *qtmux, GstQTMuxPad *pad, GstBuffer *last)
{
  GstBuffer *copy;
  guint64 sample;
  guint8 bytes[8192];
  gsize size;
  if (!g_object_get_data (G_OBJECT (qtmux), C545D_ENABLED) ||
      g_strcmp0 (GST_PAD_NAME (pad), "audio_0") ||
      !c545d_prefix_format (qtmux, pad) ||
      !c545d_prefix_timestamp (last, &sample) ||
      gst_buffer_get_audio_clipping_meta (last) ||
      GST_BUFFER_FLAG_IS_SET (last, GST_BUFFER_FLAG_DISCONT) ||
      GST_BUFFER_FLAG_IS_SET (last, GST_BUFFER_FLAG_CORRUPTED) ||
      GST_BUFFER_FLAG_IS_SET (last, GST_BUFFER_FLAG_GAP))
    return NULL;
  size = gst_buffer_get_size (last);
  if (gst_buffer_extract (last, 0, bytes, size) != size)
    return NULL;
  copy = gst_buffer_new_allocate (NULL, size, NULL);
  if (!copy) return NULL;
  if (gst_buffer_fill (copy, 0, bytes, size) != size) {
    gst_buffer_unref (copy);
    return NULL;
  }
  GST_BUFFER_PTS (copy) = GST_BUFFER_PTS (last);
  GST_BUFFER_DTS (copy) = GST_BUFFER_DTS (last);
  GST_BUFFER_DURATION (copy) = GST_BUFFER_DURATION (last);
  return copy;
}

"""
    c=once(c,anchor,helpers+anchor)
    c=once(c,"  GstBuffer *last_buf = NULL;\n  GstClockTime duration;",
        "  GstBuffer *last_buf = NULL, *carry = NULL;\n  GstClockTime duration;")
    c=once(c,"  /* now we go and register this buffer/sample all over */\n  pad->flow_status",
        """  /* Capture only the final ORIGINAL audio AU, before ownership
   * transfers; install the copy only after a successful sample write. */
  if (!buf && g_object_get_data (G_OBJECT (qtmux), C545D_ENABLED) &&
      !g_strcmp0 (GST_PAD_NAME (pad), "audio_0")) {
    c545d_clear_carry (qtmux);
    carry = c545d_copy_last_au (qtmux, pad, last_buf);
  }
  /* now we go and register this buffer/sample all over */
  pad->flow_status""")
    c=once(c,"  if (pad->flow_status != GST_FLOW_OK)\n    goto sample_error;\n\n  pad->sample_offset += nsamples;",
        """  if (pad->flow_status != GST_FLOW_OK) {
    if (carry) gst_buffer_unref (carry);
    goto sample_error;
  }
  if (carry) {
    g_object_set_data_full (G_OBJECT (qtmux), C545D_LAST, carry,
        (GDestroyNotify) gst_buffer_unref);
    g_object_set_data_full (G_OBJECT (qtmux), C545D_CAPS,
        gst_caps_ref (pad->configured_caps), (GDestroyNotify) gst_caps_unref);
  }

  pad->sample_offset += nsamples;""")
    c=once(c,"    ret = gst_qt_mux_add_buffer (qtmux, best_pad, buf);\n  } else if (gst_qt_mux_are_all_pads_eos (qtmux)) {",
        """    if (buf && !g_strcmp0 (GST_PAD_NAME (best_pad), "audio_0") &&
        g_object_get_data (G_OBJECT (qtmux), C545D_ARMED)) {
      GstBuffer *prefix = g_object_get_data (G_OBJECT (qtmux), C545D_LAST);
      GstCaps *caps = g_object_get_data (G_OBJECT (qtmux), C545D_CAPS);
      guint64 p = 0, n = 0;
      gboolean valid = prefix && caps && !best_pad->last_buf &&
          best_pad->first_ts == GST_CLOCK_TIME_NONE &&
          c545d_prefix_format (qtmux, best_pad) &&
          gst_caps_is_equal (caps, best_pad->configured_caps) &&
          !gst_buffer_get_audio_clipping_meta (buf) &&
          !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_DISCONT) &&
          !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_CORRUPTED) &&
          !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_GAP) &&
          c545d_prefix_timestamp (prefix, &p) &&
          c545d_prefix_timestamp (buf, &n) &&
          p <= G_MAXUINT64 - 1024 && n == p + 1024;
      if (valid)
        prefix = gst_buffer_copy_deep (prefix);
      else
        prefix = NULL;
      /* A token is single use, even if insertion fails. */
      c545d_clear_carry (qtmux);
      if (!prefix || !gst_buffer_add_audio_clipping_meta (prefix,
              GST_FORMAT_DEFAULT, 1024, 0) ||
          !gst_buffer_add_custom_meta (prefix, "C545dAACPrerollMeta")) {
        if (prefix) gst_buffer_unref (prefix);
        gst_buffer_unref (buf);
        GST_ELEMENT_ERROR (qtmux, STREAM, MUX, (NULL),
            ("Unqualified synchronous AAC rollover"));
        return GST_FLOW_ERROR;
      }
      ret = gst_qt_mux_add_buffer (qtmux, best_pad, prefix);
      if (ret != GST_FLOW_OK) {
        gst_buffer_unref (buf);
        return ret;
      }
    }
    ret = gst_qt_mux_add_buffer (qtmux, best_pad, buf);
  } else if (gst_qt_mux_are_all_pads_eos (qtmux)) {
    if (g_object_get_data (G_OBJECT (qtmux), C545D_ARMED)) {
      c545d_clear_carry (qtmux);
      GST_ELEMENT_ERROR (qtmux, STREAM, MUX, (NULL),
          ("Unused synchronous AAC rollover token at EOS"));
      return GST_FLOW_ERROR;
    }""")
    c=once(c,'      GST_DEBUG_OBJECT (qtmux, "We are eos");\n      ret = GST_FLOW_EOS;',
        """      GST_DEBUG_OBJECT (qtmux, "We are eos");
      if (g_object_get_data (G_OBJECT (qtmux), C545D_ENABLED) &&
          g_object_get_data (G_OBJECT (qtmux), C545D_LAST))
        g_object_set_data (G_OBJECT (qtmux), C545D_SEALED, GINT_TO_POINTER (1));
      ret = GST_FLOW_EOS;""")
    q.write_bytes(c.encode("utf-8"))

    p=multifile/"gstsplitmuxsink.c"
    c=checked(p,{"1.28.9":"5050afa4c425e62b614e9d578ae5ce184c4cf9b6",
                 "1.28.10":"b3943e52551265e4385eed649b2e09580bd9089d"}[source_version])
    if source_version == "1.28.10":
        checked(multifile/"gstsplitmuxsink.h","6610287ec7348a4cd9cce4bd6ac016096dff8d84")
    # Upstream 1.28.10 already resets the entire stream context.
    # Preserve the original scoped correction only for the pinned 1.28.9 baseline.
    if source_version == "1.28.9":
    # On a full outer reset, the upstream context reset clears segments and
    # queues but leaves in_eos from the preceding epoch. check_completed_gop
    # then substitutes G_MAXINT64 for the next GOP's output boundary.
    # Limit the candidate correction to the explicitly enabled CI path.
        c=once(c, "  gst_segment_init (&ctx->in_segment, GST_FORMAT_UNDEFINED);\n  gst_segment_init (&ctx->out_segment, GST_FORMAT_UNDEFINED);",
            """  if (g_object_get_data (G_OBJECT (ctx->splitmux), "c545d-ci-rollover-enable"))
    ctx->in_eos = FALSE;
  gst_segment_init (&ctx->in_segment, GST_FORMAT_UNDEFINED);
  gst_segment_init (&ctx->out_segment, GST_FORMAT_UNDEFINED);""")
    helper="""/* Opt-in private test handshake. The token is NOT a release authorization.
 * Invalidate on outer graph reset, not the internal synchronous mux reset. */
static void
c545d_split_clear_carry (GstElement *muxer)
{
  if (!muxer) return;
  g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-enabled", NULL);
  g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-armed", NULL);
  g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-sealed", NULL);
  g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-last", NULL);
  g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-caps", NULL);
}

"""
    c=once(c,"static GstFlowReturn\nstart_next_fragment (GstSplitMuxSink * splitmux, MqStreamCtx * ctx)",
        helper+"static GstFlowReturn\nstart_next_fragment (GstSplitMuxSink * splitmux, MqStreamCtx * ctx)")
    c=once(c,"  if (splitmux->async_finalize) {\n    if (splitmux->muxed_out_bytes > 0",
        """  if (g_object_get_data (G_OBJECT (splitmux), "c545d-ci-rollover-enable")) {
    gboolean first = splitmux->next_fragment_id == splitmux->start_index;
    gboolean supported = !splitmux->async_finalize && splitmux->reset_muxer &&
        splitmux->start_index == 0 && splitmux->max_files == 0;
    gboolean sealed = !first &&
        g_object_get_qdata (G_OBJECT (sink), SENT_FRAGMENT_CLOSED) &&
        g_object_get_data (G_OBJECT (muxer), "c545d-ci-rollover-sealed") &&
        g_object_get_data (G_OBJECT (muxer), "c545d-ci-rollover-last");
    if (!supported || (!first && !sealed)) {
      c545d_split_clear_carry (muxer);
      GST_ELEMENT_ERROR (splitmux, STREAM, MUX, (NULL),
          ("Unqualified synchronous AAC handoff"));
      GST_SPLITMUX_LOCK (splitmux);
      GST_SPLITMUX_STATE_UNLOCK (splitmux);
      splitmux->switching_fragment = FALSE;
      gst_object_unref (muxer);
      gst_object_unref (sink);
      return GST_FLOW_ERROR;
    }
    if (first)
      c545d_split_clear_carry (muxer);
    g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-enabled", GINT_TO_POINTER (1));
    g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-sealed", NULL);
    g_object_set_data (G_OBJECT (muxer), "c545d-ci-rollover-armed",
        first ? NULL : GINT_TO_POINTER (1));
  }

  if (splitmux->async_finalize) {
    if (splitmux->muxed_out_bytes > 0""")
    # The synchronous sink remains unlocked after start_next_fragment.
    # On the next outer NULL->READY, create_sink reuses it without locking it.
    # Prevent the parent from reopening/truncating the prior filename on the
    # next READY->PAUSED; let start_next_fragment set a NEW filename first.
    c=once(c,"      g_signal_emit (splitmux, signals[SIGNAL_MUXER_ADDED], 0, splitmux->muxer);\n      g_signal_emit (splitmux, signals[SIGNAL_SINK_ADDED], 0, splitmux->sink);\n      GST_SPLITMUX_UNLOCK (splitmux);",
        """      if (g_object_get_data (G_OBJECT (splitmux), "c545d-ci-rollover-enable")) {
        GstState current = GST_STATE_VOID_PENDING;
        if (gst_element_get_state (splitmux->active_sink, &current, NULL, 0)
                != GST_STATE_CHANGE_SUCCESS || current != GST_STATE_NULL) {
          ret = GST_STATE_CHANGE_FAILURE;
          GST_SPLITMUX_UNLOCK (splitmux);
          goto beach;
        }
        gst_element_set_locked_state (splitmux->active_sink, TRUE);
        g_print ("C545D_SPLIT_SINK_HELD_NULL,publication=0\\n");
      }
      g_signal_emit (splitmux, signals[SIGNAL_MUXER_ADDED], 0, splitmux->muxer);
      g_signal_emit (splitmux, signals[SIGNAL_SINK_ADDED], 0, splitmux->sink);
      GST_SPLITMUX_UNLOCK (splitmux);""")
    # State transition cleanup must occur only after the child has stopped.
    c=once(c,"  ret = GST_ELEMENT_CLASS (parent_class)->change_state (element, transition);\n  if (ret == GST_STATE_CHANGE_FAILURE)",
        """  ret = GST_ELEMENT_CLASS (parent_class)->change_state (element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY ||
      transition == GST_STATE_CHANGE_READY_TO_NULL)
    c545d_split_clear_carry (splitmux->muxer);
  if (ret == GST_STATE_CHANGE_FAILURE)""")
    p.write_bytes(c.encode("utf-8"))
    p=multifile/"gstmultifile.c"
    c=checked(p,"d8fcb978fece28e53131c19251c417457868c405")
    for name in ("multifilesrc","multifilesink","splitfilesrc","imagesequencesrc","splitmuxsrc"):
        c=once(c,f"  ret |= GST_ELEMENT_REGISTER ({name}, plugin);\n","")
    p.write_bytes(c.encode("utf-8"))
    print("C545D_SPLIT_QTMUX_HANDOFF_SOURCE_READY,ci_only=1,publication=0")

if __name__=="__main__":
    patch(Path(sys.argv[1]),Path(sys.argv[2]))
