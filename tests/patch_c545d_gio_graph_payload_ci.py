#!/usr/bin/env python3
"""CI-only AppInfo root-edge payload census under the existing graph mutex.

Counts logical string lengths (including terminators), map entries and verb
edges, not requested allocation sizes or unique memory blocks. Shared objects
are deliberately counted once per traversed edge. No raw strings/addresses,
new object refs, temporary hash tables or per-object tracking allocations.
"""
import argparse
from pathlib import Path

START="GList *\ng_app_info_get_all_impl (void)"
END="GList *\ng_app_info_get_all_for_type_impl"
LOCK="  g_mutex_lock (&gio_win32_appinfo_mutex);"
HELPER=r'''
typedef struct {
  guint64 roots, root_key_bytes, nested_entries, nested_key_bytes;
  guint64 verbs, string_bytes, icon_slots;
} C545DPayload;

static guint64
c545d_payload_u8 (const gchar *s)
{
  return s ? (guint64) strlen (s) + 1 : 0;
}
static guint64
c545d_payload_u16 (const gunichar2 *s)
{
  const gunichar2 *end = s;
  if (!s)
    return 0;
  while (*end)
    end++;
  return ((guint64) (end - s) + 1) * sizeof (*s);
}
static void
c545d_payload_map (GHashTable *table, C545DPayload *p)
{
  GHashTableIter iter;
  gpointer key;
  if (!table)
    return;
  p->nested_entries += g_hash_table_size (table);
  g_hash_table_iter_init (&iter, table);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    p->nested_key_bytes += c545d_payload_u8 (key);
}
static void
c545d_payload_verbs (GPtrArray *verbs, C545DPayload *p)
{
  guint i;
  if (!verbs)
    return;
  p->verbs += verbs->len;
  for (i = 0; i < verbs->len; i++)
    {
      GWin32AppInfoShellVerb *v = g_ptr_array_index (verbs, i);
      if (!v)
        g_error ("C545D graph payload null verb");
      p->string_bytes += c545d_payload_u16 (v->verb_name) +
                         c545d_payload_u8 (v->verb_displayname) +
                         c545d_payload_u16 (v->command) +
                         c545d_payload_u8 (v->command_utf8) +
                         c545d_payload_u8 (v->executable) +
                         c545d_payload_u8 (v->executable_folded) +
                         c545d_payload_u8 (v->dll_function);
      /* executable_basename is an interior alias; app is a graph edge. */
    }
}
static void
c545d_payload_root (GHashTable *table, guint kind, guint64 seq)
{
  GHashTableIter iter;
  gpointer key, value;
  C545DPayload p = {0};
  if (!table)
    g_error ("C545D graph payload missing root");
  g_hash_table_iter_init (&iter, table);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      if (!key || !value)
        g_error ("C545D graph payload null root entry");
      p.roots++;
      p.root_key_bytes += c545d_payload_u8 (key);
      switch (kind)
        {
        case 0:
          {
            GWin32AppInfoFileExtension *v = value;
            p.string_bytes += c545d_payload_u16 (v->extension) +
                              c545d_payload_u8 (v->extension_u8);
            c545d_payload_map (v->handlers, &p);
            break;
          }
        case 1:
          {
            GWin32AppInfoURLSchema *v = value;
            p.string_bytes += c545d_payload_u16 (v->schema) +
                              c545d_payload_u8 (v->schema_u8) +
                              c545d_payload_u8 (v->schema_u8_folded);
            c545d_payload_map (v->handlers, &p);
            break;
          }
        case 5:
          {
            GWin32AppInfoHandler *v = value;
            p.string_bytes += c545d_payload_u16 (v->handler_id) +
                              c545d_payload_u8 (v->handler_id_folded) +
                              c545d_payload_u16 (v->uwp_aumid);
            p.icon_slots += v->icon != NULL;
            c545d_payload_verbs (v->verbs, &p);
            break;
          }
        default:
          {
            GWin32AppInfoApplication *v = value;
            p.string_bytes += c545d_payload_u16 (v->canonical_name) +
                              c545d_payload_u8 (v->canonical_name_u8) +
                              c545d_payload_u8 (v->canonical_name_folded) +
                              c545d_payload_u16 (v->pretty_name) +
                              c545d_payload_u8 (v->pretty_name_u8) +
                              c545d_payload_u16 (v->localized_pretty_name) +
                              c545d_payload_u8 (v->localized_pretty_name_u8) +
                              c545d_payload_u16 (v->description) +
                              c545d_payload_u8 (v->description_u8);
            p.icon_slots += v->icon != NULL;
            c545d_payload_map (v->supported_urls, &p);
            c545d_payload_map (v->supported_exts, &p);
            c545d_payload_verbs (v->verbs, &p);
            break;
          }
        }
    }
  g_print ("C545D_GRAPH_PAYLOAD,seq=%" G_GUINT64_FORMAT ",root=%u,roots=%" G_GUINT64_FORMAT
           ",root_key_bytes=%" G_GUINT64_FORMAT ",nested_entries=%" G_GUINT64_FORMAT
           ",nested_key_bytes=%" G_GUINT64_FORMAT ",verbs=%" G_GUINT64_FORMAT
           ",string_bytes=%" G_GUINT64_FORMAT ",icon_slots=%" G_GUINT64_FORMAT "\n",
           seq, kind, p.roots, p.root_key_bytes, p.nested_entries,
           p.nested_key_bytes, p.verbs, p.string_bytes, p.icon_slots);
}
static void
c545d_payload_report (void)
{
  static guint64 seq;
  GHashTable *tables[] = {extensions, urls, apps_by_id, apps_by_exe, fake_apps, handlers};
  guint i;
  ++seq;
  for (i = 0; i < G_N_ELEMENTS (tables); i++)
    c545d_payload_root (tables[i], i, seq);
}

'''
def patch(s):
    if s.count(START)!=1 or s.count(END)!=1 or "c545d_payload_report" in s:
        raise ValueError("identity")
    a=s.index(START); b=s.index(END,a)
    body=s[a:b]
    if body.count(LOCK)!=1:
        raise ValueError("lock_anchor")
    return s[:a]+HELPER+body.replace(LOCK,LOCK+"\n  c545d_payload_report ();",1)+s[b:]

def main():
    p=argparse.ArgumentParser()
    p.add_argument("source",type=Path)
    a=p.parse_args()
    if a.source.name!="gwin32appinfo.c" or a.source.parent.name!="gio":
        raise ValueError("source_name")
    raw=a.source.read_bytes()
    nl="\r\n" if b"\r\n" in raw else "\n"
    s=raw.decode("utf-8").replace("\r\n","\n")
    out=patch(s)
    for bad in (out,s.replace(START,""),s.replace(LOCK,"",1) if s.index(LOCK)>s.index(START) else s[:s.index(START)]+s[s.index(START):].replace(LOCK,"",1)):
        try: patch(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_GRAPH_PAYLOAD_PATCH_PASS,roots=6,edge_weighted=1,logical_bytes_only=1,extra_refs=0,raw_addresses=0,negative=3")
if __name__=="__main__": main()
