#!/usr/bin/env python3
"""CI-only first three AppInfo rebuilds: default heap phase snapshots.
Stack-local numeric samples, delayed printing, no heap walking or trim.
Apply after qualified AppInfo phase and QPC overlays.
"""
import argparse
from pathlib import Path

MARK="C545D_REBUILD_HEAP,"
ENTRY="static void\nupdate_registry_data (void)\n{"
END="\nstatic void\nwatch_keys (void);"
# Each marker records the state AFTER the named operation.
ANCHORS=(
    ("entry","  GError *error = NULL;"),
    ("clear","  g_clear_pointer (&handlers, g_hash_table_destroy);"),
    ("collect","  collect_end = GetTickCount ();"),
    ("tables","  alloc_end = GetTickCount ();"),
    ("capable","  capable_end = GetTickCount ();"),
    ("urls","  url_end = GetTickCount ();"),
    ("exts","  ext_end = GetTickCount ();"),
    ("exeapps","  exeapp_end = GetTickCount ();"),
    ("classes","  classes_end = GetTickCount ();"),
    ("parser",'  c545d_ci_appinfo_trace ("parser_end",\n                          g_atomic_int_get (&c545d_ci_trace_active_worker));'),
    ("uwp","  uwp_end = GetTickCount ();"),
    ("post","  postproc_end = GetTickCount ();"),
    ("cleanup","  g_hash_table_unref (uwp_handler_table);"),
)
HELPER=r'''
/* Disposable CI diagnostic. HeapSummary resolved dynamically; no new import. */
typedef struct {
  DWORD cbSize;
  SIZE_T allocated, committed, reserved, max_reserve;
} C545DRebuildHeap;
typedef BOOL (WINAPI *C545DRebuildSummaryFn)(HANDLE,DWORD,C545DRebuildHeap *);
typedef struct {
  C545DRebuildHeap heap;
  gboolean ok;
} C545DRebuildPoint;

static void
c545d_rebuild_point (C545DRebuildSummaryFn fn, C545DRebuildPoint *p)
{
  DWORD saved = GetLastError ();
  p->heap.cbSize = sizeof (p->heap);
  p->ok = fn != NULL && fn (GetProcessHeap (), 0, &p->heap);
  SetLastError (saved);
}

'''

def one(s,a,b):
    if s.count(a)!=1: raise ValueError("anchor "+a[:90])
    return s.replace(a,b,1)

def patch(s):
    if MARK in s or s.count(ENTRY)!=1 or s.count(END)!=1:
        raise ValueError("scope")
    i=s.index(ENTRY);j=s.index(END,i)
    b=s[i:j]
    decl=r'''
  gint c545d_ord = g_atomic_int_get (&c545d_ci_trace_active_worker);
  gboolean c545d_measure = c545d_ord >= 1 && c545d_ord <= 3;
  C545DRebuildPoint c545d_points[13] = { 0 };
  C545DRebuildSummaryFn c545d_summary = NULL;
  if (c545d_measure)
    {
      DWORD saved = GetLastError ();
      HMODULE kernel = GetModuleHandleW (L"kernel32.dll");
      if (kernel != NULL)
        c545d_summary = (C545DRebuildSummaryFn) GetProcAddress (kernel, "HeapSummary");
      SetLastError (saved);
    }'''
    for k,(name,anchor) in enumerate(ANCHORS):
        extra=decl if k==0 else ""
        extra+=f"\n  if (c545d_measure)\n    c545d_rebuild_point (c545d_summary, &c545d_points[{k}]);"
        b=one(b,anchor,anchor+extra)
    report=r'''  if (c545d_measure)
    for (guint c545d_i = 0; c545d_i < 13; c545d_i++)
      {
        C545DRebuildPoint *p = &c545d_points[c545d_i];
        g_print ("C545D_REBUILD_HEAP,ordinal=%d,point=%u,ok=%d,allocated=%" G_GSIZE_FORMAT
                 ",committed=%" G_GSIZE_FORMAT ",reserved=%" G_GSIZE_FORMAT "\n",
                 c545d_ord, c545d_i, p->ok, p->heap.allocated,
                 p->heap.committed, p->heap.reserved);
      }

'''
    b=one(b,"  return;\n}",report+"  return;\n}")
    return s[:i]+HELPER+b+s[j:]

def main():
    p=argparse.ArgumentParser()
    p.add_argument("source",type=Path)
    a=p.parse_args()
    raw=a.source.read_bytes()
    nl="\r\n" if b"\r\n" in raw else "\n"
    s=raw.decode("utf-8").replace("\r\n","\n")
    out=patch(s)
    negatives=[out]+[s.replace(anchor,"/* missing */",1) for _,anchor in ANCHORS]
    for bad in negatives:
        try: patch(bad)
        except ValueError: continue
        raise ValueError("negative source accepted")
    a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_REBUILD_HEAP_SOURCE_PASS,points=13,ordinals=3,positive=1,negative=14,native_runtime=0")
if __name__=="__main__": main()
