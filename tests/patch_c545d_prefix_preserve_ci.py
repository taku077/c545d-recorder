"""CI-only scoped preservation of a valid original AU at DISCONT prefix refusal.
No production approval; no other failure is converted into a normal flow."""
from pathlib import Path
import sys
from patch_c545d_split_qtmux_handoff_ci import patch, once

def apply(isomp4,multifile):
    patch(isomp4,multifile)
    q=isomp4/"gstqtmux.c"
    c=q.read_text(encoding="utf-8")
    old="""          !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_DISCONT) &&
          !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_CORRUPTED) &&"""
    c=once(c,old,"""          (!GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_DISCONT) ||
           g_object_get_data (G_OBJECT (qtmux), "c545d-ci-preserve-discont")) &&
          !GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_CORRUPTED) &&""")
    anchor="""      if (valid)
        prefix = gst_buffer_copy_deep (prefix);"""
    c=once(c,anchor,"""      /* Only the proven full original AU with otherwise matching format and
       * coordinates may take this route. Never mask a write or alloc error.
       * Finite CI fixture already has an EOS plan; worker cutoff not bound. */
      if (valid && GST_BUFFER_FLAG_IS_SET (buf, GST_BUFFER_FLAG_DISCONT)) {
        GstClockTime original_pts = GST_BUFFER_PTS (buf);
        c545d_clear_carry (qtmux);
        g_object_set_data (G_OBJECT (qtmux), C545D_ENABLED, NULL);
        g_object_set_data (G_OBJECT (qtmux), "c545d-ci-preserve-discont", NULL);
        ret = gst_qt_mux_add_buffer (qtmux, best_pad, buf);
        if (ret == GST_FLOW_OK &&
            !gst_element_post_message (GST_ELEMENT (qtmux),
              gst_message_new_element (GST_OBJECT (qtmux),
                gst_structure_new ("c545d-ci-prefix-refused-original-queued",
                  "pts", G_TYPE_UINT64, original_pts, NULL)))) {
          GST_ELEMENT_ERROR (qtmux, STREAM, MUX, (NULL),
              ("Failed to report unqualified AAC rollover"));
          return GST_FLOW_ERROR;
        }
        /* Not a write/closure proof: add_buffer can retain last_buf. The
         * independent closed-file census is mandatory. No next carry sealed. */
        return ret;
      }
      if (valid)
        prefix = gst_buffer_copy_deep (prefix);""")
    q.write_bytes(c.encode("utf-8"))
    print("C545D_PREFIX_PRESERVE_SOURCE_READY,ci_only=1,publication=0")

if __name__=="__main__":
    apply(Path(sys.argv[1]),Path(sys.argv[2]))
