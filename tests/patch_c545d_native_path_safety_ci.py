#!/usr/bin/env python3
"""Harden existing disposable native-path candidate; share exact helper with probe."""
import argparse
from pathlib import Path

HELPER=r'''
/* CI candidate only. Same helper in the parser and standalone native probe. */
typedef LONG (WINAPI *C545DPathApi)(PCWSTR, UINT32 *, PWSTR);
typedef void *(*C545DPathAlloc)(size_t, size_t);
typedef void (*C545DPathFree)(void *);

static wchar_t *
c545d_path_fetch (C545DPathApi api, const wchar_t *full_name,
                  C545DPathAlloc allocate, C545DPathFree release)
{
  UINT32 n = 0, capacity, i;
  LONG rc;
  wchar_t *out;
  if (api == NULL || full_name == NULL || full_name[0] == L'\0')
    return NULL;
  rc = api (full_name, &n, NULL);
  if (rc != ERROR_INSUFFICIENT_BUFFER || n < 2 || n > 32768)
    return NULL;
  capacity = n;
  out = (wchar_t *) allocate (capacity, sizeof (wchar_t));
  if (out == NULL)
    return NULL;
  /* Poison the buffer: zero-fill could mask missing termination. */
  for (i = 0; i < capacity; i++)
    out[i] = (wchar_t) 0xffff;
  rc = api (full_name, &n, out);
  if (rc == ERROR_SUCCESS && n >= 2 && n <= capacity &&
      out[n - 1] == L'\0')
    {
      for (i = 0; i < n - 1; i++)
        if (out[i] == L'\0')
          break;
      if (i == n - 1)
        return out;
    }
  release (out);
  return NULL;
}
'''
ENTRY="gboolean\ng_win32_package_parser_enum_packages"
OLD=r'''          UINT32 n = 0;
          LONG rc = GetPackagePathByFullName (wcs_full_name, &n, NULL);
          if (rc == ERROR_INSUFFICIENT_BUFFER && n > 1 && n <= 32768)
            {
              native_path = g_new (wchar_t, n);
              rc = GetPackagePathByFullName (wcs_full_name, &n, native_path);
              if (rc != ERROR_SUCCESS)
                g_clear_pointer (&native_path, g_free);
            }'''
COMPARE=r'''      if (native_compare && native_path && path)
        {
          const wchar_t *original = LoadedWindowsGetStringRawBuffer (path, NULL);
          if (wcscmp (native_path, original) == 0)
            native_match++;
          else
            {
              native_mismatch++;
              /* Strict path match failed: use unmodified original. */
              g_clear_pointer (&native_path, g_free);
            }
        }
      wcs_path = native_path ? native_path : LoadedWindowsGetStringRawBuffer (path, NULL);'''
NEW_COMPARE=r'''      if (native_compare && native_path)
        {
          const wchar_t *original = path ? LoadedWindowsGetStringRawBuffer (path, NULL) : NULL;
          if (original != NULL && original[0] != L'\0' &&
              wcscmp (native_path, original) == 0)
            native_match++;
          else
            native_mismatch++;
          /* Comparison mode always parses the original path, even on match. */
          g_clear_pointer (&native_path, g_free);
        }
      wcs_path = native_path ? native_path : LoadedWindowsGetStringRawBuffer (path, NULL);
      if (native_enabled && (wcs_path == NULL || wcs_path[0] == L'\0'))
        {
          hr = E_FAIL;
          canned_com_error_handler_pkg_named ("C545D native/original path empty", package_cleanup);
        }'''
def one(s,a,b):
    if s.count(a)!=1:raise ValueError("anchor "+a[:80])
    return s.replace(a,b,1)
def patch(s):
    if "c545d_path_fetch (" in s:raise ValueError("duplicate overlay")
    s=one(s,ENTRY,HELPER+"\n"+ENTRY)
    s=one(s,OLD,"          native_path = c545d_path_fetch (GetPackagePathByFullName, wcs_full_name,\n                                         g_try_malloc_n, g_free);")
    s=one(s,COMPARE,NEW_COMPARE)
    return s
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--source",type=Path);p.add_argument("--header",type=Path)
    a=p.parse_args()
    if a.header:
        a.header.write_text("#pragma once\n"+HELPER,encoding="utf-8")
    elif a.source:
        if a.source.name!="gwin32packageparser.c":p.error("disposable source only")
        raw=a.source.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n";s=raw.decode("utf-8").replace("\r\n","\n")
        out=patch(s)
        for bad in [out]+[s.replace(x,"/* missing anchor */",1) for x in (ENTRY,OLD,COMPARE)]:
            if bad==s:raise ValueError("negative unchanged")
            try:patch(bad)
            except ValueError:continue
            raise ValueError("negative accepted")
        a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
        print("C545D_PATH_SOURCE_PASS,positive=1,negative=4,runtime=0,release_HOLD=1")
    else:p.error("mode")
if __name__=="__main__":main()
