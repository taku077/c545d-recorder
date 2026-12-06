"""CI-only actual AAC encoder compatibility. No timestamp or caps rewriting."""
from pathlib import Path
import sys
from patch_c545d_prefix_preserve_ci import apply as previous
from patch_c545d_qtmux_preroll_ci import once

def apply(isomp4,multifile):
    previous(isomp4,multifile)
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
    split.write_bytes(c.encode("utf-8"))
    print("C545D_ACTUAL_ENCODER_PATCH_READY,publication=0")
if __name__=="__main__":
    apply(Path(sys.argv[1]),Path(sys.argv[2]))
