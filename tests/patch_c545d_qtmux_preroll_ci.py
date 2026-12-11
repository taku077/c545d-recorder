"""Apply opt-in AAC preroll candidate to EXACT GStreamer 1.28.9 source, CI only."""
import hashlib
from pathlib import Path
import sys

PIN = {
    "gstqtmux.c": "868c47f32894c8b47a633bd0250b61cdbc8f597a",
    "gstqtmux.h": "424a6ed673361083b0c64bc5f8ad3cf244653ce9",
    "atoms.c": "a3fa51567a380b97462c1ccd29582518d0861355",
    "atoms.h": "ae573161627d8fcd5734e2e4fd22f8e823f4e7dc",
    "isomp4-plugin.c": "c401c5a8c7ba3afe94dcfc5128042b1b4ffe07e1",
}
def once(s, old, new):
    if s.count(old)!=1:
        raise ValueError("nonunique anchor: "+old[:100])
    return s.replace(old,new,1)

def apply(root, source_version="1.28.9"):
    # 1.28.10 is source-preflight only until the official Windows SDK is qualified.
    if source_version == "1.28.9":
        pins = PIN
    elif source_version == "1.28.10":
        pins = dict(PIN, **{"gstqtmux.c": "9edbba9fe9a83346cb5579c83586945c3d85bdd6"})
    else:
        raise ValueError("unsupported source version")
    files={}
    for name, expected in pins.items():
        b=(root/name).read_bytes()
        digest=hashlib.sha1(b"blob "+str(len(b)).encode()+b"\0"+b).hexdigest()
        if digest!=expected:
            raise ValueError("source blob "+name)
        files[name]=b.decode("utf-8")
    s=files["gstqtmux.h"]
    s=once(s,"  GstClockTime earliest_pts;\n","  GstClockTime earliest_pts;\n  gboolean c545d_prefix;\n  guint64 c545d_first_sample, c545d_count;\n")
    files["gstqtmux.h"]=s
    s=files["atoms.h"]
    s=once(s,"  AtomSTCO64 stco64;\n} AtomSTBL;","  AtomSTCO64 stco64;\n  gboolean c545d_roll;\n} AtomSTBL;")
    files["atoms.h"]=s
    s=files["atoms.c"]
    s=once(s,"  stbl->svmi = NULL;\n\n  atom_co64_init","  stbl->svmi = NULL;\n  stbl->c545d_roll = FALSE;\n\n  atom_co64_init")
    anchor="  if (!atom_stco64_copy_data (&stbl->stco64, buffer, size, offset)) {"
    s=once(s,anchor,"""  /* CI-only, qualified full-frame AAC-LC decoder dependency. */
  if (stbl->c545d_roll) {
    prop_copy_uint32 (26, buffer, size, offset);
    prop_copy_fourcc (GST_MAKE_FOURCC ('s','g','p','d'), buffer, size, offset);
    prop_copy_uint32 (0x01000000, buffer, size, offset);
    prop_copy_fourcc (GST_MAKE_FOURCC ('r','o','l','l'), buffer, size, offset);
    prop_copy_uint32 (2, buffer, size, offset);
    prop_copy_uint32 (1, buffer, size, offset);
    prop_copy_uint16 (0xffff, buffer, size, offset);
    prop_copy_uint32 (28, buffer, size, offset);
    prop_copy_fourcc (GST_MAKE_FOURCC ('s','b','g','p'), buffer, size, offset);
    prop_copy_uint32 (0, buffer, size, offset);
    prop_copy_fourcc (GST_MAKE_FOURCC ('r','o','l','l'), buffer, size, offset);
    prop_copy_uint32 (1, buffer, size, offset);
    prop_copy_uint32 (stbl->stsz.table_size, buffer, size, offset);
    prop_copy_uint32 (1, buffer, size, offset);
  }
"""+anchor)
    files["atoms.c"]=s
    s=files["gstqtmux.c"]
    s=once(s,"  qtpad->earliest_pts = GST_CLOCK_TIME_NONE;\n  qtpad->first_dts","  qtpad->earliest_pts = GST_CLOCK_TIME_NONE;\n  qtpad->c545d_prefix = FALSE;\n  qtpad->c545d_count = qtpad->c545d_first_sample = 0;\n  qtpad->first_dts")
    anchor="static GstFlowReturn\ngst_qt_mux_add_buffer (GstQTMux * qtmux, GstQTMuxPad * pad, GstBuffer * buf)"
    helper="""/* CI candidate: explicit caller-marked, complete AAC-LC mono 48k AU.
 * Never infer preroll from ordinary encoder clipping metadata alone. */
static gboolean
c545d_prefix_format (GstQTMux *qtmux, GstQTMuxPad *pad)
{
  const GstStructure *cs;
  const GValue *v;
  GstBuffer *asc;
  guint8 bytes[2];
  gint rate = 0, channels = 0, version = 0;
  if (qtmux->mux_mode != GST_QT_MUX_MODE_MOOV_AT_END ||
      ((GstQTMuxClass *) G_OBJECT_GET_CLASS (qtmux))->format != GST_QT_MUX_FORMAT_MP4 ||
      pad->fourcc != FOURCC_mp4a || !pad->configured_caps ||
      atom_trak_get_timescale (pad->trak) != 48000 ||
      (qtmux->timescale != 3000 && qtmux->timescale != 48000) ||
      qtmux->start_gap_threshold != 0)
    return FALSE;
  cs = gst_caps_get_structure (pad->configured_caps, 0);
  if (!gst_structure_has_name (cs, "audio/mpeg") ||
      !gst_structure_get_int (cs, "mpegversion", &version) || version != 4 ||
      !gst_structure_get_int (cs, "rate", &rate) || rate != 48000 ||
      !gst_structure_get_int (cs, "channels", &channels) || channels != 1 ||
      g_strcmp0 (gst_structure_get_string (cs, "stream-format"), "raw"))
    return FALSE;
  v = gst_structure_get_value (cs, "codec_data");
  if (!v || !GST_VALUE_HOLDS_BUFFER (v))
    return FALSE;
  asc = gst_value_get_buffer (v);
  return asc && gst_buffer_get_size (asc) == 2 &&
      gst_buffer_extract (asc, 0, bytes, 2) == 2 &&
      bytes[0] == 0x11 && bytes[1] == 0x88;
}

static gboolean
c545d_prefix_timestamp (GstBuffer *b, guint64 *sample)
{
  GstClockTime pts, back;
  if (!b || !GST_BUFFER_PTS_IS_VALID (b) || !GST_BUFFER_DTS_IS_VALID (b) ||
      GST_BUFFER_PTS (b) != GST_BUFFER_DTS (b) ||
      !GST_BUFFER_DURATION_IS_VALID (b) ||
      gst_util_uint64_scale_round (GST_BUFFER_DURATION (b), 48000, GST_SECOND) != 1024 ||
      !gst_buffer_get_size (b) || gst_buffer_get_size (b) > 8192)
    return FALSE;
  pts = GST_BUFFER_PTS (b);
  *sample = gst_util_uint64_scale_round (pts, 48000, GST_SECOND);
  back = gst_util_uint64_scale_round (*sample, GST_SECOND, 48000);
  return (back > pts ? back - pts : pts - back) <= 1;
}

"""
    s=once(s,anchor,helper+anchor)
    anchor="""  if (!GST_CLOCK_TIME_IS_VALID (pad->earliest_pts) ||
      GST_BUFFER_PTS (last_buf) < pad->earliest_pts)
    pad->earliest_pts = GST_BUFFER_PTS (last_buf);"""
    s=once(s,anchor,"""  {
    gboolean marked = gst_meta_get_info ("C545dAACPrerollMeta") != NULL &&
        gst_buffer_get_custom_meta (last_buf, "C545dAACPrerollMeta") != NULL;
    if (marked) {
      GstAudioClippingMeta *clip = gst_buffer_get_audio_clipping_meta (last_buf);
      guint64 start, next;
      if (pad->first_ts != GST_CLOCK_TIME_NONE || pad->c545d_prefix ||
          !c545d_prefix_format (qtmux, pad) || !clip ||
          clip->format != GST_FORMAT_DEFAULT || clip->start != 1024 || clip->end != 0 ||
          !c545d_prefix_timestamp (last_buf, &start) ||
          !c545d_prefix_timestamp (buf, &next) ||
          start > G_MAXUINT64-1024 || next != start+1024)
        goto c545d_bad_prefix;
      pad->c545d_prefix = TRUE;
      pad->c545d_first_sample = start;
      pad->c545d_count = 1;
      /* Preserve real media timestamp/DTS, but don't make it presented. */
    } else {
      if (pad->c545d_prefix) {
        guint64 sample;
        if (!c545d_prefix_format (qtmux, pad) ||
            gst_buffer_get_audio_clipping_meta (last_buf) ||
            GST_BUFFER_FLAG_IS_SET (last_buf, GST_BUFFER_FLAG_DISCONT) ||
            !c545d_prefix_timestamp (last_buf, &sample) ||
            pad->c545d_count >= G_MAXUINT32 ||
            sample != pad->c545d_first_sample + pad->c545d_count*1024)
          goto c545d_bad_prefix;
        ++pad->c545d_count;
      }
      if (!GST_CLOCK_TIME_IS_VALID (pad->earliest_pts) ||
          GST_BUFFER_PTS (last_buf) < pad->earliest_pts)
        pad->earliest_pts = GST_BUFFER_PTS (last_buf);
    }
  }""")
    s=once(s,"  /* ERRORS */\nbail:\n  {\n    gst_buffer_unref (last_buf);","""  /* ERRORS */
c545d_bad_prefix:
  GST_ELEMENT_ERROR (qtmux, STREAM, MUX, (NULL),
      ("Invalid explicit AAC preroll candidate"));
  goto bail;
bail:
  {
    gst_buffer_unref (last_buf);""")
    # Validate actual sample table before finalization. Function is inserted
    # before stop_file, without depending on the later buffer helper.
    anchor="static GstFlowReturn\ngst_qt_mux_stop_file (GstQTMux * qtmux)"
    helper="""static gboolean
c545d_validate_preroll (GstQTMux *qtmux)
{
  GList *l;
  GstQTMuxPad *audio = NULL, *video = NULL;
  guint pads = 0, i;
  guint64 n = 0, ticks, gap_ns, gap_samples;
  AtomSTBL *stbl;
  for (l = GST_ELEMENT_CAST (qtmux)->sinkpads; l; l = l->next) {
    GstQTMuxPad *p = (GstQTMuxPad *) l->data;
    ++pads;
    if (p->c545d_prefix) {
      if (audio) return FALSE;
      audio = p;
    } else if (p->configured_caps &&
        gst_structure_has_name (gst_caps_get_structure (p->configured_caps, 0),
            "video/x-h264"))
      video = p;
  }
  if (!audio) return TRUE;
  if (pads != 2 || !video || audio->tc_trak || video->tc_trak ||
      audio->dts_adjustment != 0 ||
      !GST_CLOCK_TIME_IS_VALID (video->earliest_pts) ||
      !GST_CLOCK_TIME_IS_VALID (audio->earliest_pts) ||
      !GST_CLOCK_TIME_IS_VALID (qtmux->first_ts) ||
      audio->earliest_pts < qtmux->first_ts ||
      audio->earliest_pts < audio->first_dts ||
      gst_util_uint64_scale_round (audio->earliest_pts - audio->first_dts,
          48000, GST_SECOND) != 1024 ||
      audio->c545d_count < 2)
    return FALSE;
  gap_ns = audio->earliest_pts - qtmux->first_ts;
  gap_samples = gst_util_uint64_scale_round (gap_ns, 48000, GST_SECOND);
  if (gap_samples > 1024 || gap_samples*qtmux->timescale % 48000 ||
      audio->c545d_count > G_MAXUINT32)
    return FALSE;
  ticks = (audio->c545d_count - 1)*1024*qtmux->timescale;
  if (ticks % 48000 || ticks/48000 + gap_samples*qtmux->timescale/48000 > G_MAXUINT32)
    return FALSE;
  stbl = &audio->trak->mdia.minf.stbl;
  for (i = 0; i < atom_array_get_len (&stbl->stts.entries); ++i) {
    STTSEntry *e = &atom_array_index (&stbl->stts.entries, i);
    if (e->sample_delta != 1024) return FALSE;
    n += e->sample_count;
  }
  if (n != audio->c545d_count || n != stbl->stsz.table_size)
    return FALSE;
  stbl->c545d_roll = TRUE;
  return TRUE;
}

"""
    s=once(s,anchor,helper+anchor)
    s=once(s,"  gst_qt_mux_update_global_statistics (qtmux);\n\n  GST_OBJECT_LOCK (qtmux);\n  sinkpads = g_list_copy_deep", """  gst_qt_mux_update_global_statistics (qtmux);
  if (!c545d_validate_preroll (qtmux)) {
    GST_ELEMENT_ERROR (qtmux, STREAM, MUX, (NULL),
        ("Unqualified AAC preroll sample table or timeline"));
    return GST_FLOW_ERROR;
  }

  GST_OBJECT_LOCK (qtmux);
  sinkpads = g_list_copy_deep""")
    # Recalculate movie presentation duration when any marked track is present.
    s=once(s,"  /* add/update EDTSs for late streams. configure_moov will have", """  /* add/update EDTSs for late streams. configure_moov will have""")
    s=once(s,"  for (l = GST_ELEMENT_CAST (qtmux)->sinkpads; l; l = l->next) {\n    GstQTMuxPad *qtpad = (GstQTMuxPad *) l->data;\n\n    atom_trak_edts_clear (qtpad->trak);", """  for (l = GST_ELEMENT_CAST (qtmux)->sinkpads; l; l = l->next) {
    GstQTMuxPad *p = (GstQTMuxPad *) l->data;
    if (p->c545d_prefix) {
      qtmux->moov->mvhd.time_info.duration = 0;
      qtmux->moov->mvex.mehd.fragment_duration = 0;
      break;
    }
  }
  for (l = GST_ELEMENT_CAST (qtmux)->sinkpads; l; l = l->next) {
    GstQTMuxPad *qtpad = (GstQTMuxPad *) l->data;

    atom_trak_edts_clear (qtpad->trak);""")
    s=once(s,"      gboolean has_gap;\n\n      has_gap =", """      gboolean has_gap;

      if (qtpad->c545d_prefix)
        duration = (guint32) ((qtpad->c545d_count-1)*1024*qtmux->timescale/48000);

      has_gap =""")
    files["gstqtmux.c"]=s
    # Private mux-only plugin, NOT a drop-in release DLL; stock demuxer is
    # intentionally absent from this isolated test process.
    s=files["isomp4-plugin.c"]
    for name in ("qtdemux","rtpxqtdepay","qtmoovrecover"):
        s=once(s,f"  ret |= GST_ELEMENT_REGISTER ({name}, plugin);\n","")
    files["isomp4-plugin.c"]=s
    for name,s in files.items():
        (root/name).write_bytes(s.encode("utf-8"))
    print("C545D_QTMUX_PREROLL_SOURCE_READY,exact_anchors=1,publication=0")

if __name__=="__main__":
    apply(Path(sys.argv[1]))
