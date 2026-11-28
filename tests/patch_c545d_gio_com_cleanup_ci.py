#!/usr/bin/env python3
"""CI-only source-specific COM initialization ownership hardening.

The stock package parser reaches cleanup on DLL-load/CoInitializeEx failure,
yet unconditionally calls CoUninitialize. Only balance initialization owned
by this invocation. No successful-path or cache behavior changes intended.
This is failure-path hardening, not a demonstrated memory leak repair.
"""
import argparse
from pathlib import Path

START = "gboolean\ng_win32_package_parser_enum_packages ("
END = "\nstatic gboolean\nparse_manifest_file ("
DECL = "  gboolean result = TRUE;\n  HRESULT hr;"
INIT = """  hr = CoInitializeEx (NULL, COINIT_APARTMENTTHREADED);
  /* Can return S_FALSE if COM is already initialized,
   * which is not an error, and we still need to uninitialize after that.
   */
  if (hr != S_OK && hr != S_FALSE)
    {
      result = FALSE;
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_INITIALIZED,
                   "CoInitializeEx(COINIT_APARTMENTTHREADED) failed with code 0x%lx", hr);
      goto cleanup;
    }"""
FREE = "  CoUninitialize ();"
NEW_DECL = DECL + "\n  gboolean c545d_com_initialized = FALSE;"
NEW_INIT = INIT + "\n  c545d_com_initialized = TRUE;"
NEW_FREE = "  if (c545d_com_initialized)\n    CoUninitialize ();"

def once(s,a,b):
    if s.count(a)!=1: raise ValueError("com_cleanup_anchor")
    return s.replace(a,b,1)

def patch(s):
    if s.count(START)!=1 or "c545d_com_initialized" in s:
        raise ValueError("parser_identity")
    start=s.index(START)
    end=s.index(END,start)
    body=s[start:end]
    if not body.index(DECL)<body.index(INIT)<body.index("  cleanup:")<body.index(FREE):
        raise ValueError("cleanup_order")
    body=once(body,DECL,NEW_DECL)
    body=once(body,INIT,NEW_INIT)
    body=once(body,FREE,NEW_FREE)
    return s[:start]+body+s[end:]

def selftest():
    fixture=START+"void)\n{\n"+DECL+"\n  if (1) goto cleanup;\n"+INIT+"\n  cleanup:\n"+FREE+"\n  return result;\n}\n"+END+"void);\n"
    out=patch(fixture)
    if out.count(NEW_DECL)!=1 or out.count(NEW_INIT)!=1 or out.count(NEW_FREE)!=1:
        raise ValueError("positive")
    for bad in (out,fixture.replace(INIT,""),fixture.replace(FREE,FREE+"\n"+FREE)):
        try: patch(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_COM_CLEANUP_SELFTEST_PASS,positive=1,negative=3")

def harness(patched):
    # Extract the EXACT new declaration, call/branch and cleanup from the
    # patched parser. Real COM API calls, stub only GLib error construction.
    for token in (NEW_DECL,NEW_INIT,NEW_FREE):
        if patched.count(token)!=1: raise ValueError("harness_anchor")
    return r'''#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
typedef int gboolean;
#define g_set_error(...) ((void)0)
static gboolean parser_fragment(int fail_before_init)
{
''' + NEW_DECL + r'''
  if (fail_before_init) { result=FALSE; goto cleanup; }
''' + NEW_INIT + r'''
cleanup:
''' + NEW_FREE + r'''
  return result;
}
static int apartment_is(APTTYPE wanted)
{
  APTTYPE type;
  APTTYPEQUALIFIER qualifier;
  return CoGetApartmentType(&type,&qualifier)==S_OK && type==wanted;
}
static int uninitialized(void)
{
  APTTYPE type;
  APTTYPEQUALIFIER qualifier;
  return CoGetApartmentType(&type,&qualifier)==CO_E_NOTINITIALIZED;
}
int main(void)
{
  HRESULT hr;
  int ok;
  if (!uninitialized()) return 1;
  if (parser_fragment(1) || !uninitialized()) return 2;
  if (!parser_fragment(0) || !uninitialized()) return 3;
  hr=CoInitializeEx(NULL,COINIT_APARTMENTTHREADED);
  if (hr!=S_OK) return 4;
  ok=!parser_fragment(1) && (apartment_is(APTTYPE_MAINSTA) || apartment_is(APTTYPE_STA));
  if (!ok) { CoUninitialize(); return 5; }
  ok=parser_fragment(0) && (apartment_is(APTTYPE_MAINSTA) || apartment_is(APTTYPE_STA));
  CoUninitialize();
  if (!ok || !uninitialized()) return 6;
  hr=CoInitializeEx(NULL,COINIT_MULTITHREADED);
  if (hr!=S_OK) return 7;
  ok=!parser_fragment(0) && apartment_is(APTTYPE_MTA);
  CoUninitialize();
  if (!ok || !uninitialized()) return 8;
  puts("C545D_COM_CLEANUP_NATIVE_PASS,fresh_sta=1,caller_sta=1,caller_mta=1,preinit_failure=2,parser_full_runtime=0");
  return 0;
}
'''

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--patch",type=Path)
    p.add_argument("--harness",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.patch:
        if a.patch.name!="gwin32packageparser.c" or a.patch.parent.name!="gio":
            raise ValueError("source_name")
        raw=a.patch.read_bytes()
        nl="\r\n" if b"\r\n" in raw else "\n"
        patched=patch(raw.decode("utf-8").replace("\r\n","\n"))
        a.patch.write_bytes(patched.replace("\n",nl).encode("utf-8"))
        if a.harness: a.harness.write_text(harness(patched),encoding="utf-8")
        print("C545D_COM_CLEANUP_SOURCE_PASS,success_balanced=1,early_failure_guard=1")
    else: p.error("mode required")
if __name__=="__main__": main()
