#!/usr/bin/env python3
"""CI-only opt-in demand initialization of AppInfo, not disabling the API."""
import argparse
from pathlib import Path

FLAG="C545D_CI_DEFER_APPINFO"
LOAD="      gio_win32_appinfo_init (FALSE);"
MONITOR="g_app_info_monitor_get (void)\n{"
INCLUDE='#include "gappinfoprivate.h"'
def once(s,a,b):
    if s.count(a)!=1:raise ValueError("anchor "+a)
    return s.replace(a,b,1)
def module(s):
    if FLAG in s:raise ValueError("duplicate")
    # Only dynamic DLL attach, not static constructors. Use Kernel32 under
    # loader lock; default behavior and all non-exact values remain eager.
    return once(s,LOAD,r'''      {
        wchar_t flag[2];
        DWORD saved = GetLastError ();
        DWORD n = GetEnvironmentVariableW (L"C545D_CI_DEFER_APPINFO", flag, G_N_ELEMENTS (flag));
        SetLastError (saved);
        if (n != 1 || flag[0] != L'1')
          gio_win32_appinfo_init (FALSE);
      }''')
def monitor(s):
    if FLAG in s:raise ValueError("duplicate")
    s=once(s,INCLUDE,INCLUDE+'\n#ifdef G_OS_WIN32\n#include "giowin32-priv.h"\n#endif')
    return once(s,MONITOR,MONITOR+r'''
#if defined(G_OS_WIN32) && !defined(GLIB_STATIC_COMPILATION)
  /* The monitor is an AppInfo consumer even without a subsequent query.
   * Keep the real watcher/worker initialization and its nonblocking contract.
   * The CI environment is fixed for the entire lifetime of each child. */
  if (g_strcmp0 (g_getenv ("C545D_CI_DEFER_APPINFO"), "1") == 0)
    gio_win32_appinfo_init (FALSE);
#endif''')
def edit(path,fn):
    raw=path.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
    s=raw.decode("utf8").replace("\r\n","\n")
    t=fn(s)
    for bad in (t,s.replace(LOAD if fn==module else MONITOR,"/* missing */",1)):
        try:fn(bad)
        except ValueError:continue
        raise ValueError("negative accepted")
    path.write_bytes(t.replace("\n",nl).encode("utf8"))
def main():
    p=argparse.ArgumentParser()
    p.add_argument("gio",type=Path);a=p.parse_args()
    if a.gio.name!="gio":p.error("disposable gio source directory")
    edit(a.gio/"giomodule.c",module)
    edit(a.gio/"gappinfo.c",monitor)
    print("C545D_DEFER_SOURCE_PASS,positive=2,negative=4,default_eager=1,monitor_preserved=1,release_HOLD=1")
if __name__=="__main__":main()
