#!/usr/bin/env python3
"""CI-only metadata-only heap boundary census, first three scans.
Current WinRT path only; native-path branches must remain disabled.
No allocations for tracking, added references, changed HRESULTs, or API bypass.
"""
import argparse
from pathlib import Path
from patch_c545d_uwp_heap_phase_ci import one

NAMES=("entry","current","package_qi","package2_qi","id","full_name","name",
       "display_and_buffers","installed_location","storage_qi","family","path","manifest_filename")
ANCHORS=(
    '      canned_com_error_handler_pkg ("IIterator_get_Current()", package_cleanup);',
    '      canned_com_error_handler_pkg ("IUnknown_QueryInterface(IID_IPackage)", package_cleanup);',
    '      canned_com_error_handler_pkg ("IUnknown_QueryInterface(IID_IPackage2)", package_cleanup);',
    '      canned_com_error_handler_pkg ("IPackage_get_Id()", package_cleanup);',
    '      canned_com_error_handler_pkg ("IPackageId_get_FullName()", package_cleanup);',
    '      canned_com_error_handler_pkg ("IPackageId_get_Name()", package_cleanup);',
    '        : LoadedWindowsGetStringRawBuffer (display_name, NULL);',
    '          canned_com_error_handler_pkg_named ("IPackage_get_InstalledLocation()", package_cleanup);',
    '          canned_com_error_handler_pkg_named ("IUnknown_QueryInterface(IID_IStorageItem)", package_cleanup);',
    '      canned_com_error_handler_pkg_named ("IPackageId_get_FamilyName()", package_cleanup);',
    '          canned_com_error_handler_pkg_named ("IStorageItem_get_Path()", package_cleanup);',
    '      memcpy (&manifest_filename[wcslen (wcs_path)], bslash_appmanifest, (wcslen (bslash_appmanifest) + 1) * sizeof (wchar_t));',
)
HELPER=r'''
typedef struct {
  DWORD cb;
  SIZE_T allocated, committed, reserved, max_reserve;
} C545DMetaHeap;
typedef BOOL (WINAPI *C545DMetaSummary)(HANDLE,DWORD,C545DMetaHeap *);
typedef struct {
  C545DMetaHeap h;
  gint ok;
} C545DMetaPoint;
typedef struct { C545DMetaPoint p[13]; } C545DMetaPackage;
static gint c545d_meta_scans;

static void
c545d_meta_sample (C545DMetaSummary fn, C545DMetaPoint *p)
{
  DWORD saved = GetLastError ();
  p->h.cb = sizeof (p->h);
  p->ok = fn != NULL && fn (GetProcessHeap (), 0, &p->h);
  SetLastError (saved);
}

static void
c545d_meta_pkg_sample (C545DMetaSummary fn, C545DMetaPackage *p, guint n)
{
  if (p != NULL)
    c545d_meta_sample (fn, &p->p[n]);
}

'''
ENTRY="gboolean\ng_win32_package_parser_enum_packages"
END="\nstatic gboolean\nparse_manifest_file (struct _xml_sax_state *sax)\n{"
DECL="  HSTRING packagemanager_name = NULL;"
FIRST="      wchar_t *manifest_filename = NULL;"
TAIL="  return c545d_ci_package_scan_finished (result, error);"
MARK="C545D_META_END,"

def patch(s):
    if MARK in s or s.count(ENTRY)!=1 or s.count(END)!=1:
        raise ValueError("scope")
    i=s.index(ENTRY);j=s.index(END,i);b=s[i:j]
    decl=r'''
  gint c545d_meta_scan = g_atomic_int_add (&c545d_meta_scans, 1) + 1;
  gboolean c545d_meta_on = c545d_meta_scan <= 3;
  C545DMetaPackage c545d_meta_packages[64] = { 0 };
  C545DMetaPoint c545d_meta_outer[3] = { 0 };
  C545DMetaSummary c545d_meta_fn = NULL;
  guint c545d_meta_seen = 0;
'''
    b=one(b,DECL,decl+DECL)
    a='  winrt = LoadLibraryW (L"api-ms-win-core-winrt-l1-1-0.dll");'
    b=one(b,a,r'''  if (c545d_meta_on)
    {
      DWORD saved = GetLastError ();
      HMODULE kernel = GetModuleHandleW (L"kernel32.dll");
      if (kernel != NULL)
        c545d_meta_fn = (C545DMetaSummary) GetProcAddress (kernel, "HeapSummary");
      SetLastError (saved);
      c545d_meta_sample (c545d_meta_fn, &c545d_meta_outer[0]);
    }
'''+a)
    a='  canned_com_error_handler ("IIterator_get_HasCurrent()", cleanup);'
    b=one(b,a,a+"\n  if (c545d_meta_on)\n    c545d_meta_sample (c545d_meta_fn, &c545d_meta_outer[1]);")
    b=one(b,FIRST,FIRST+r'''
      C545DMetaPackage *c545d_meta_pkg = NULL;
      if (c545d_meta_on)
        {
          c545d_meta_seen++;
          if (package_index < G_N_ELEMENTS (c545d_meta_packages))
            c545d_meta_pkg = &c545d_meta_packages[package_index];
          c545d_meta_pkg_sample (c545d_meta_fn, c545d_meta_pkg, 0);
        }
''')
    positions=[b.index(a) for a in ANCHORS]
    if positions!=sorted(positions) or len(set(positions))!=len(ANCHORS):
        raise ValueError("metadata anchor order")
    for k,a in enumerate(ANCHORS,1):
        indent="          " if k in (8,9,11) else "      "
        b=one(b,a,a+"\n"+indent+f"c545d_meta_pkg_sample (c545d_meta_fn, c545d_meta_pkg, {k});")
    report=r'''  if (c545d_meta_on)
    {
      c545d_meta_sample (c545d_meta_fn, &c545d_meta_outer[2]);
      for (guint k = 0; k < 3; k++)
        {
          C545DMetaPoint *p = &c545d_meta_outer[k];
          g_print ("C545D_META_SCAN,scan=%d,point=%u,ok=%d,allocated=%" G_GSIZE_FORMAT
                   ",committed=%" G_GSIZE_FORMAT ",reserved=%" G_GSIZE_FORMAT "\n",
                   c545d_meta_scan, k, p->ok, p->h.allocated, p->h.committed, p->h.reserved);
        }
      for (guint n = 0; n < MIN (c545d_meta_seen, G_N_ELEMENTS (c545d_meta_packages)); n++)
        for (guint k = 0; k < 13; k++)
          {
            C545DMetaPoint *p = &c545d_meta_packages[n].p[k];
            g_print ("C545D_META_POINT,scan=%d,package=%u,point=%u,ok=%d,allocated=%" G_GSIZE_FORMAT
                     ",committed=%" G_GSIZE_FORMAT ",reserved=%" G_GSIZE_FORMAT "\n",
                     c545d_meta_scan, n, k, p->ok, p->h.allocated, p->h.committed, p->h.reserved);
          }
      g_print ("C545D_META_END,scan=%d,seen=%u,overflow=%d,raw_result=%d\n",
               c545d_meta_scan, c545d_meta_seen, c545d_meta_seen > G_N_ELEMENTS (c545d_meta_packages), result);
    }

'''
    b=one(b,TAIL,report+TAIL)
    return s[:i]+HELPER+b+s[j:]

def main():
    p=argparse.ArgumentParser();p.add_argument("source",type=Path);a=p.parse_args()
    if a.source.name!="gwin32packageparser.c":p.error("disposable parser only")
    raw=a.source.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
    s=raw.decode("utf-8").replace("\r\n","\n")
    out=patch(s)
    bad=[out]+[s.replace(x,"/* removed anchor */",1) for x in ANCHORS]
    for v in bad:
        if v==s:raise ValueError("negative unchanged")
        try:patch(v)
        except (ValueError,IndexError):continue
        raise ValueError("negative accepted")
    a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_META_SOURCE_PASS,scans=3,packages_max=64,points=13,positive=1,negative=13,native_runtime=0")
if __name__=="__main__":main()
