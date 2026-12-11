"""CI-only actual AAC encoder compatibility. No timestamp or caps rewriting."""
from pathlib import Path
import sys
from patch_c545d_prefix_preserve_ci import apply as previous
from patch_c545d_qtmux_preroll_ci import once

def apply(isomp4,multifile,source_version="1.28.9"):
    previous(isomp4,multifile,source_version)
    q=isomp4/"gstqtmux.c"
    c=q.read_text(encoding="utf-8")
    h=isomp4/"gstqtmux.h"
    s=h.read_text(encoding="utf-8")
    s=once(s,"  guint64 c545d_first_sample, c545d_count;","  guint64 c545d_first_sample, c545d_count, c545d_last_samples;")
    h.write_bytes(s.encode("utf-8"))
    c=once(c,"  qtpad->c545d_count = qtpad->c545d_first_sample = 0;",
        "  qtpad->c545d_count = qtpad->c545d_first_sample = qtpad->c545d_last_samples = 0;")
    c=once(c,"  guint8 bytes[2];\n  gint rate","  guint8 bytes[5];\n  gsize size;\n  gint rate")
    c=once(c,"""  return asc && gst_buffer_get_size (asc) == 2 &&
      gst_buffer_extract (asc, 0, bytes, 2) == 2 &&
      bytes[0] == 0x11 && bytes[1] == 0x88;""","""  if (!asc) return FALSE;
  size = gst_buffer_get_size (asc);
  /* Exact observed configurations only: extended ASC explicitly says no SBR.
   * Retain full codec_data and exact caps equality across the boundary. */
  return (size == 2 || size == 5) &&
      gst_buffer_extract (asc, 0, bytes, size) == size &&
      bytes[0] == 0x11 && bytes[1] == 0x88 &&
      (size == 2 || (bytes[2] == 0x56 && bytes[3] == 0xe5 && bytes[4] == 0x00));""")
    start=c.index("static gboolean\nc545d_prefix_timestamp (")
    end=c.index("\n}\n",start)+3
    c=c[:start]+"""/* Compare relative timestamps only; no quantization of input PTS/DTS.
 * A one-nanosecond difference covers rounding of a 48k sample interval. */
static gboolean
c545d_relative_span (guint64 first, guint64 next, guint64 samples)
{
  guint64 delta, want;
  if (next < first || samples > G_MAXUINT32 * G_GUINT64_CONSTANT (1024))
    return FALSE;
  delta = next-first;
  want = gst_util_uint64_scale_round (samples, GST_SECOND, 48000);
  return (delta > want ? delta-want : want-delta) <= 1;
}
static gboolean
c545d_au_time (GstBuffer *b, gboolean terminal, guint64 *pts, guint64 *samples)
{
  guint64 d;
  if (!b || !GST_BUFFER_PTS_IS_VALID (b) || !GST_BUFFER_DTS_IS_VALID (b) ||
      GST_BUFFER_PTS (b) != GST_BUFFER_DTS (b) ||
      !GST_BUFFER_DURATION_IS_VALID (b) ||
      !gst_buffer_get_size (b) || gst_buffer_get_size (b) > 8192)
    return FALSE;
  d = GST_BUFFER_DURATION (b);
  if (d > GST_SECOND) return FALSE;
  *samples = gst_util_uint64_scale_round (d, 48000, GST_SECOND);
  if (!*samples || *samples > 1024 || (!terminal && *samples != 1024) ||
      !c545d_relative_span (0, d, *samples))
    return FALSE;
  *pts = GST_BUFFER_PTS (b);
  return TRUE;
}
static gboolean
c545d_prefix_timestamp (GstBuffer *b, guint64 *pts)
{
  guint64 samples;
  return c545d_au_time (b, FALSE, pts, &samples);
}
"""+c[end:]
    c=once(c,"          start > G_MAXUINT64-1024 || next != start+1024)",
        "          !c545d_relative_span (start, next, 1024))")
    c=once(c,"      pad->c545d_count = 1;","      pad->c545d_count = 1;\n      pad->c545d_last_samples = 1024;")
    c=once(c,"        guint64 sample;\n        if (!c545d_prefix_format","        guint64 pts, samples;\n        if (!c545d_prefix_format")
    c=once(c,"""            !c545d_prefix_timestamp (last_buf, &sample) ||
            pad->c545d_count >= G_MAXUINT32 ||
            sample != pad->c545d_first_sample + pad->c545d_count*1024)
          goto c545d_bad_prefix;
        ++pad->c545d_count;""","""            GST_BUFFER_FLAG_IS_SET (last_buf, GST_BUFFER_FLAG_CORRUPTED) ||
            GST_BUFFER_FLAG_IS_SET (last_buf, GST_BUFFER_FLAG_GAP) ||
            !c545d_au_time (last_buf, buf == NULL, &pts, &samples) ||
            pad->c545d_count >= G_MAXUINT32 ||
            !c545d_relative_span (pad->c545d_first_sample, pts, pad->c545d_count*1024))
          goto c545d_bad_prefix;
        pad->c545d_last_samples = samples;
        ++pad->c545d_count;""")
    c=once(c,"          p <= G_MAXUINT64 - 1024 && n == p + 1024;",
        "          c545d_relative_span (p, n, 1024);")
    c=once(c,"  ticks = (audio->c545d_count - 1)*1024*qtmux->timescale;",
        """  if (!audio->c545d_last_samples || audio->c545d_last_samples > 1024)
    return FALSE;
  ticks = ((audio->c545d_count - 2)*1024 + audio->c545d_last_samples)*qtmux->timescale;""")
    c=once(c,"    if (e->sample_delta != 1024) return FALSE;",
        """    if (e->sample_delta != 1024 &&
        (i+1 != atom_array_get_len (&stbl->stts.entries) ||
         e->sample_count != 1 || e->sample_delta != audio->c545d_last_samples))
      return FALSE;
    if (i+1 == atom_array_get_len (&stbl->stts.entries) &&
        e->sample_delta != audio->c545d_last_samples)
      return FALSE;""")
    c=once(c,"        duration = (guint32) ((qtpad->c545d_count-1)*1024*qtmux->timescale/48000);",
        """        duration = (guint32) (((qtpad->c545d_count-2)*1024 +
            qtpad->c545d_last_samples)*qtmux->timescale/48000);""")
    q.write_bytes(c.encode("utf-8"))
    # Preserve the original failure and predicates. Record only booleans and
    # the fragment index before clear_carry destroys the relevant evidence.
    # Scope to this actual-encoder candidate, not earlier patch consumers.
    split=multifile/"gstsplitmuxsink.c"
    c=split.read_text(encoding="utf-8")
    c=once(c,"""    if (!supported || (!first && !sealed)) {
      c545d_split_clear_carry (muxer);""","""    if (!supported || (!first && !sealed)) {
      g_printerr ("C545D_MUX_HANDOFF_REJECT,fragment=%u,first=%u,supported=%u,sealed=%u,async=%u,reset=%u,start_zero=%u,max_zero=%u,close_token=%u,mux_seal=%u,last_au=%u,publication=0\\n",
          (guint) splitmux->next_fragment_id, (guint) first, (guint) supported,
          (guint) sealed, (guint) !!splitmux->async_finalize,
          (guint) !!splitmux->reset_muxer, (guint) (splitmux->start_index == 0),
          (guint) (splitmux->max_files == 0),
          (guint) !!g_object_get_qdata (G_OBJECT (sink), SENT_FRAGMENT_CLOSED),
          (guint) !!g_object_get_data (G_OBJECT (muxer), "c545d-ci-rollover-sealed"),
          (guint) !!g_object_get_data (G_OBJECT (muxer), "c545d-ci-rollover-last"));
      c545d_split_clear_carry (muxer);""")
    # Bounded first-rollover state observation, only private/refusal hosted arms.
    c=once(c,"static void\nsend_eos (GstSplitMuxSink * splitmux, MqStreamCtx * ctx)","/* CI-only bounded snapshots under existing splitmux lock. Single graph\n * per worker process. No new locks, waits, state changes or media refs. */\nstatic void\nc545d_rollover_observe (GstSplitMuxSink *s, MqStreamCtx *ctx, guint site)\n{\n  static guint counts[10][2];\n  static gint64 last[10][2];\n  const gchar *arm = g_getenv (\"C545D_MUX_ARM\");\n  guint role = ctx->is_reference ? 0 : 1;\n  gint64 now;\n  const InputGop *gop, *next;\n  gint64 in[2] = {GST_CLOCK_STIME_NONE, GST_CLOCK_STIME_NONE};\n  gint64 out[2] = {GST_CLOCK_STIME_NONE, GST_CLOCK_STIME_NONE};\n  guint ie = 0, oe = 0, present = 0;\n  GList *it;\n  if ((g_strcmp0 (arm, \"private\") && g_strcmp0 (arm, \"refusal\") && g_strcmp0 (arm, \"private-off\")) ||\n      s->next_fragment_id < 1 || s->next_fragment_id > 2 ||\n      s->max_in_running_time < (GstClockTimeDiff) (3 * GST_SECOND) ||\n      site >= G_N_ELEMENTS (counts) || counts[site][role] >= 32)\n    return;\n  now = g_get_monotonic_time ();\n  if (counts[site][role] >= 4 && now - last[site][role] < 200000)\n    return;\n  last[site][role] = now;\n  ++counts[site][role];\n  for (it = s->contexts; it; it = it->next) {\n    MqStreamCtx *c = it->data;\n    guint k = c->is_reference ? 0 : 1;\n    if (present & (1u << k)) return;\n    present |= 1u << k;\n    in[k] = c->in_running_time;\n    out[k] = c->out_running_time;\n    if (c->in_eos) ie |= 1u << k;\n    if (c->out_eos) oe |= 1u << k;\n  }\n  gop = g_queue_peek_head (&s->pending_input_gops);\n  next = g_queue_peek_nth (&s->pending_input_gops, 1);\n  g_printerr (\"C545D_MUX_ROLLOVER_STATE,site=%u,role=%u,n=%u,mono_us=%\" G_GINT64_FORMAT\n      \",fragment=%u,input=%u,output=%u,ready=%u,switching=%u,cmd=%u,gops=%u,pads=%u\"\n      \",max_in=%\" G_GINT64_FORMAT \",max_dts=%\" G_GINT64_FORMAT \",max_out=%\" G_GINT64_FORMAT\n      \",gop=%\" G_GINT64_FORMAT \",next_gop=%\" G_GINT64_FORMAT \",next_pts=%\" G_GINT64_FORMAT\n      \",in_v=%\" G_GINT64_FORMAT \",in_a=%\" G_GINT64_FORMAT \",out_v=%\" G_GINT64_FORMAT\n      \",out_a=%\" G_GINT64_FORMAT \",in_eos=%u,out_eos=%u,publication=0\\n\",\n      site, role, counts[site][role], now, s->next_fragment_id,\n      (guint) s->input_state, (guint) s->output_state, (guint) s->ready_for_output,\n      (guint) s->switching_fragment, g_queue_get_length (&s->out_cmd_q),\n      g_queue_get_length (&s->pending_input_gops), present,\n      (gint64) s->max_in_running_time, (gint64) s->max_in_running_time_dts,\n      (gint64) s->max_out_running_time,\n      gop ? (gint64) gop->start_time : (gint64) GST_CLOCK_STIME_NONE,\n      next ? (gint64) next->start_time : (gint64) GST_CLOCK_STIME_NONE,\n      next ? (gint64) next->start_time_pts : (gint64) GST_CLOCK_STIME_NONE,\n      in[0], in[1], out[0], out[1], ie, oe);\n}\n\nstatic void\nsend_eos (GstSplitMuxSink * splitmux, MqStreamCtx * ctx)")
    c=once(c,"  ctx->out_eos = TRUE;\n\n  GST_INFO_OBJECT (splitmux, \"Sending EOS on %\" GST_PTR_FORMAT, pad);","  ctx->out_eos = TRUE;\n  c545d_rollover_observe (splitmux, ctx, 4);\n\n  GST_INFO_OBJECT (splitmux, \"Sending EOS on %\" GST_PTR_FORMAT, pad);")
    c=once(c,"  gst_pad_send_event (pad, eos);\n  GST_SPLITMUX_LOCK (splitmux);\n\n  gst_object_unref (pad);","  gst_pad_send_event (pad, eos);\n  GST_SPLITMUX_LOCK (splitmux);\n  c545d_rollover_observe (splitmux, ctx, 5);\n\n  gst_object_unref (pad);")
    c=once(c,"              GST_SPLITMUX_WAIT_OUTPUT (splitmux);","              c545d_rollover_observe (splitmux, ctx, 0);\n              GST_SPLITMUX_WAIT_OUTPUT (splitmux);")
    c=once(c,"    GST_SPLITMUX_WAIT_OUTPUT (splitmux);\n    GST_INFO_OBJECT (ctx->srcpad,","    c545d_rollover_observe (splitmux, ctx, 1);\n    GST_SPLITMUX_WAIT_OUTPUT (splitmux);\n    GST_INFO_OBJECT (ctx->srcpad,")
    c=once(c,"      GST_SPLITMUX_WAIT_INPUT (splitmux);\n      GST_LOG_OBJECT (splitmux, \"Done waiting for complete GOP (ctx %p)\", ctx);","      c545d_rollover_observe (splitmux, ctx, 2);\n      GST_SPLITMUX_WAIT_INPUT (splitmux);\n      GST_LOG_OBJECT (splitmux, \"Done waiting for complete GOP (ctx %p)\", ctx);")
    c=once(c,"          GST_SPLITMUX_WAIT_INPUT (splitmux);\n          GST_LOG_OBJECT (pad,","          c545d_rollover_observe (splitmux, ctx, 3);\n          GST_SPLITMUX_WAIT_INPUT (splitmux);\n          GST_LOG_OBJECT (pad,")
    c=once(c,"             * have a sample */\n            ret = start_next_fragment (splitmux, ctx);\n            if (ret != GST_FLOW_OK)","             * have a sample */\n            c545d_rollover_observe (splitmux, ctx, 6);\n            ret = start_next_fragment (splitmux, ctx);\n            c545d_rollover_observe (splitmux, ctx, 7);\n            if (ret != GST_FLOW_OK)")
    c=once(c,"          GST_LOG_OBJECT (splitmux,\n              \"No further GOPs finished collecting, waiting until current DTS %\"","          c545d_rollover_observe (splitmux, ctx, 8);\n          GST_LOG_OBJECT (splitmux,\n              \"No further GOPs finished collecting, waiting until current DTS %\"")
    c=once(c,"          GST_LOG_OBJECT (splitmux,\n              \"Context %p sink pad %\" GST_PTR_FORMAT \" not ready. We'll sleep\",","          c545d_rollover_observe (splitmux, ctx, 9);\n          GST_LOG_OBJECT (splitmux,\n              \"Context %p sink pad %\" GST_PTR_FORMAT \" not ready. We'll sleep\",")
    split.write_bytes(c.encode("utf-8"))
    print("C545D_ACTUAL_ENCODER_PATCH_READY,publication=0")
if __name__=="__main__":
    apply(Path(sys.argv[1]),Path(sys.argv[2]))
