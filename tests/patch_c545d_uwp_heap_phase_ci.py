#!/usr/bin/env python3
"""CI-only per-package heap phases, bounded first three full scans.

No change to COM/XML/graph ownership or parser results. No in-sample output.
Default heap snapshots are process-wide, not owner attribution.
"""
import argparse
from pathlib import Path

MARK="C545D_UWP_HEAP,"
SLOTS=("entry","metadata","manifest_before","reader_created","input_set","xml_before","xml_after","xml_cleanup","manifest_after","advance","package_cleanup")
HELPER=r'''
typedef struct {
  DWORD cb;
  SIZE_T allocated, committed, reserved, max_reserve;
} C545DUwpHeap;
typedef BOOL (WINAPI *C545DUwpSummary)(HANDLE,DWORD,C545DUwpHeap *);
typedef struct {
  C545DUwpHeap h;
  gint ok;
} C545DUwpPoint;
typedef struct {
  C545DUwpPoint p[11];
  guint callbacks;
  gint callback_bad;
  gint64 callback_allocated_delta, callback_committed_delta;
} C545DUwpPackage;

static gint c545d_uwp_heap_scan;

static void
c545d_uwp_sample (C545DUwpSummary fn, C545DUwpPoint *p)
{
  DWORD saved = GetLastError ();
  p->h.cb = sizeof (p->h);
  p->ok = fn != NULL && fn (GetProcessHeap (), 0, &p->h);
  SetLastError (saved);
}

static void
c545d_uwp_pkg_sample (C545DUwpSummary fn, C545DUwpPackage *p, guint n)
{
  if (p != NULL)
    c545d_uwp_sample (fn, &p->p[n]);
}

'''
def one(s,a,b):
    if s.count(a)!=1:raise ValueError("anchor "+a[:100])
    return s.replace(a,b,1)

def patch(s):
    if "C545D_UWP_HEAP_END," in s:raise ValueError("duplicate")
    s=one(s,"struct _xml_sax_state\n{",HELPER+"struct _xml_sax_state\n{\n  C545DUwpSummary c545d_heap_fn;\n  C545DUwpPackage *c545d_heap_pkg;")
    a="  winrt = LoadLibraryW (L\"api-ms-win-core-winrt-l1-1-0.dll\");"
    # Declarations outside the desktop-only preprocessor block, before any goto.
    # Keep entry measurement inside desktop path; Windows CI only.
    decl=r'''
  gint c545d_scan = g_atomic_int_add (&c545d_uwp_heap_scan, 1) + 1;
  gboolean c545d_measure = c545d_scan <= 3;
  C545DUwpPackage c545d_packages[64] = { 0 };
  C545DUwpPoint c545d_scan_points[3] = { 0 };
  C545DUwpSummary c545d_fn = NULL;
  guint c545d_seen = 0;
'''
    anchor="  HRESULT hr;\n  HSTRING packagemanager_name = NULL;"
    s=one(s,anchor,"  HRESULT hr;\n"+decl+"  HSTRING packagemanager_name = NULL;")
    s=one(s,a,r'''  if (c545d_measure)
    {
      DWORD saved = GetLastError ();
      HMODULE kernel = GetModuleHandleW (L"kernel32.dll");
      if (kernel != NULL)
        c545d_fn = (C545DUwpSummary) GetProcAddress (kernel, "HeapSummary");
      SetLastError (saved);
      c545d_uwp_sample (c545d_fn, &c545d_scan_points[0]);
    }
'''+a)
    a='  canned_com_error_handler ("IIterator_get_HasCurrent()", cleanup);'
    s=one(s,a,a+"\n  if (c545d_measure)\n    c545d_uwp_sample (c545d_fn, &c545d_scan_points[1]);")
    a="      wchar_t *manifest_filename = NULL;"
    s=one(s,a,a+r'''
      C545DUwpPackage *c545d_pkg = NULL;
      if (c545d_measure)
        {
          c545d_seen++;
          if (package_index < G_N_ELEMENTS (c545d_packages))
            c545d_pkg = &c545d_packages[package_index];
          c545d_uwp_pkg_sample (c545d_fn, c545d_pkg, 0);
        }
''')
    a="      sax->callback = callback;"
    s=one(s,a,"      sax->c545d_heap_fn = c545d_fn;\n      sax->c545d_heap_pkg = c545d_pkg;\n"+a)
    a='      if (g_getenv ("C545D_DIAG_UWP_SKIP_MANIFEST") == NULL)\n        parse_manifest_file (sax);'
    s=one(s,"      memset (sax, 0, sizeof (*sax));","      c545d_uwp_pkg_sample (c545d_fn, c545d_pkg, 1);\n      memset (sax, 0, sizeof (*sax));")
    s=one(s,a,"      c545d_uwp_pkg_sample (c545d_fn, c545d_pkg, 2);\n"+a+"\n      c545d_uwp_pkg_sample (c545d_fn, c545d_pkg, 8);")
    a='      canned_com_error_handler_pkg_named ("IIterator_MoveNext()", package_cleanup);'
    s=one(s,a,a+"\n      c545d_uwp_pkg_sample (c545d_fn, c545d_pkg, 9);")
    a="      if (sax->exit_early)\n        break;"
    s=one(s,a,"      c545d_uwp_pkg_sample (c545d_fn, c545d_pkg, 10);\n"+a)
    a="  return c545d_ci_package_scan_finished (result, error);"
    report=r'''  if (c545d_measure)
    {
      c545d_uwp_sample (c545d_fn, &c545d_scan_points[2]);
      for (guint i = 0; i < 3; i++)
        {
          C545DUwpPoint *p = &c545d_scan_points[i];
          g_print ("C545D_UWP_HEAP_SCAN,scan=%d,point=%u,ok=%d,allocated=%" G_GSIZE_FORMAT
                   ",committed=%" G_GSIZE_FORMAT ",reserved=%" G_GSIZE_FORMAT "\n",
                   c545d_scan, i, p->ok, p->h.allocated, p->h.committed, p->h.reserved);
        }
      for (guint i = 0; i < MIN (c545d_seen, G_N_ELEMENTS (c545d_packages)); i++)
        {
          C545DUwpPackage *pkg = &c545d_packages[i];
          for (guint j = 0; j < 11; j++)
            {
              C545DUwpPoint *p = &pkg->p[j];
              g_print ("C545D_UWP_HEAP,scan=%d,package=%u,point=%u,ok=%d,allocated=%" G_GSIZE_FORMAT
                       ",committed=%" G_GSIZE_FORMAT ",reserved=%" G_GSIZE_FORMAT "\n",
                       c545d_scan, i, j, p->ok, p->h.allocated, p->h.committed, p->h.reserved);
            }
          g_print ("C545D_UWP_HEAP_CALLBACK,scan=%d,package=%u,count=%u,bad=%d,allocated_delta=%" G_GINT64_FORMAT
                   ",committed_delta=%" G_GINT64_FORMAT "\n", c545d_scan, i, pkg->callbacks,
                   pkg->callback_bad, pkg->callback_allocated_delta, pkg->callback_committed_delta);
        }
      g_print ("C545D_UWP_HEAP_END,scan=%d,seen=%u,overflow=%d,raw_result=%d\n",
               c545d_scan, c545d_seen, c545d_seen > G_N_ELEMENTS (c545d_packages), result);
    }

'''
    s=one(s,a,report+a)
    start="static gboolean\nparse_manifest_file (struct _xml_sax_state *sax)\n{"
    stop="\nstatic gboolean\nxml_parser_get_current_state"
    i=s.index(start);j=s.index(stop,i);b=s[i:j]
    def point(n):return f"  c545d_uwp_pkg_sample (sax->c545d_heap_fn, sax->c545d_heap_pkg, {n});\n"
    a="  hr = IXmlReader_SetInput (xml_reader, (IUnknown *) file_stream);"
    b=one(b,a,point(3)+a)
    a="  sax->supported_extensions = g_ptr_array_new_full (0, (GDestroyNotify) g_free);"
    b=one(b,a,point(4)+a)
    a="  while (!sax->exit_early && result && !IXmlReader_IsEOF (xml_reader))\n    result = xml_parser_iteration (sax, xml_reader);"
    b=one(b,a,point(5)+a+"\n"+point(6).rstrip())
    a="  (void) IStream_Release (file_stream);\n\n  return result;"
    b=one(b,a,"  (void) IStream_Release (file_stream);\n"+point(7)+"\n  return result;")
    s=s[:i]+b+s[j:]
    a="""          if (sax->application_usermodelid != NULL)
            sax->exit_early = !sax->callback (sax->user_data, sax->wcs_full_name, sax->wcs_name,
                                              sax->wcs_display_name, sax->application_usermodelid,
                                              sax->applist, sax->supported_extgroups, sax->supported_protocols);"""
    b=r'''          if (sax->application_usermodelid != NULL)
            {
              C545DUwpPoint before = { 0 }, after = { 0 };
              C545DUwpPackage *pkg = sax->c545d_heap_pkg;
              if (pkg != NULL)
                c545d_uwp_sample (sax->c545d_heap_fn, &before);
              sax->exit_early = !sax->callback (sax->user_data, sax->wcs_full_name, sax->wcs_name,
                                                sax->wcs_display_name, sax->application_usermodelid,
                                                sax->applist, sax->supported_extgroups, sax->supported_protocols);
              if (pkg != NULL)
                {
                  c545d_uwp_sample (sax->c545d_heap_fn, &after);
                  pkg->callbacks++;
                  if (before.ok && after.ok)
                    {
                      pkg->callback_allocated_delta += (gint64) after.h.allocated - (gint64) before.h.allocated;
                      pkg->callback_committed_delta += (gint64) after.h.committed - (gint64) before.h.committed;
                    }
                  else
                    pkg->callback_bad++;
                }
            }'''
    s=one(s,a,b)
    return s

def main():
    p=argparse.ArgumentParser();p.add_argument("source",type=Path);a=p.parse_args()
    raw=a.source.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
    s=raw.decode("utf-8").replace("\r\n","\n")
    out=patch(s)
    negatives=(out,s.replace("      sax->callback = callback;","      unexpected_callback ();",1),
               s.replace("        parse_manifest_file (sax);","        unexpected_parse ();",1),
               s.replace("  hr = IXmlReader_SetInput (xml_reader, (IUnknown *) file_stream);","  hr = E_FAIL;",1),
               s.replace("  return c545d_ci_package_scan_finished (result, error);","  return result;",1),
               s.replace("sax->exit_early = !sax->callback","sax->exit_early = !unexpected_callback",1))
    for bad in negatives:
        if bad==s:raise ValueError("negative unchanged")
        try:patch(bad)
        except ValueError:continue
        raise ValueError("negative accepted")
    a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_UWP_HEAP_SOURCE_PASS,scans=3,packages_max=64,points=11,positive=1,negative=6,native_runtime=0")
if __name__=="__main__":main()
