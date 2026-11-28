#!/usr/bin/env python3
"""Disposable matched-core/GIO capacity integration. No production exports.
Only the diagnostic executable exports its own process-lifetime TLS index.
Observe explicit root/child container getters under the existing graph lock.
Edge-weighted backing bytes, not unique allocation identity.
"""
import argparse
from pathlib import Path
from patch_c545d_glib_capacity_ci import HASH, ARRAY, add, once, need
from patch_c545d_gio_graph_payload_ci import START, END, LOCK

RESOLVER=r'''
typedef DWORD (__cdecl *C545DCapSlotFn)(void);
static INIT_ONCE c545d_cap_once = INIT_ONCE_STATIC_INIT;
static C545DCapSlotFn c545d_cap_slot_fn;
static BOOL CALLBACK
c545d_cap_resolve (PINIT_ONCE once, PVOID arg, PVOID *context)
{
  HMODULE exe = GetModuleHandleW (NULL);
  FARPROC fn = exe ? GetProcAddress (exe, "c545d_capacity_slot_ci") : NULL;
  (void) once; (void) arg; (void) context;
  if (fn && sizeof (fn) == sizeof (c545d_cap_slot_fn))
    memcpy (&c545d_cap_slot_fn, &fn, sizeof (fn));
  return TRUE;
}
static DWORD
c545d_cap_slot (void)
{
  DWORD error = GetLastError (), slot = TLS_OUT_OF_INDEXES;
  if (InitOnceExecuteOnce (&c545d_cap_once, c545d_cap_resolve, NULL, NULL)
      && c545d_cap_slot_fn)
    slot = c545d_cap_slot_fn ();
  SetLastError (error);
  return slot;
}
static __inline BOOL
c545d_cap_active (DWORD slot)
{
  DWORD error = GetLastError ();
  C545DCapScope *scope = slot == TLS_OUT_OF_INDEXES ? NULL : TlsGetValue (slot);
  BOOL active = scope && scope->magic == C545D_CAP_MAGIC &&
                scope->thread == GetCurrentThreadId ();
  SetLastError (error);
  return active;
}
'''
def core(s,name,code,anchor,body,header):
    s=add(s,name,code)
    # Include protocol only in this Windows-only diagnostic build.
    return once(s,anchor,header+"\n"+RESOLVER+"\n"+anchor+body)
def patch_hash(s,h):
    anchor="guint\ng_hash_table_size (GHashTable *hash_table)\n{\n  g_return_val_if_fail (hash_table != NULL, 0);"
    return core(s,"_GHashTable",HASH,anchor,r'''
  {
    DWORD slot = c545d_cap_slot ();
    if (c545d_cap_active (slot))
      {
        guint64 kw = sizeof (gpointer), vw = sizeof (gpointer);
        C545DCapRow row;
#ifdef USE_SMALL_ARRAYS
        kw = hash_table->have_big_keys ? BIG_ENTRY_SIZE : SMALL_ENTRY_SIZE;
        vw = hash_table->have_big_values ? BIG_ENTRY_SIZE : SMALL_ENTRY_SIZE;
#endif
        row = (C545DCapRow) {1, hash_table->nnodes, hash_table->noccupied,
                            hash_table->size, kw, vw,
                            hash_table->keys == hash_table->values,
                            c545d_hash_capacity_bytes (hash_table)};
        c545d_cap_record (slot, &row);
      }
  }''',h)
def patch_array(s,h):
    anchor="gboolean\ng_ptr_array_is_null_terminated (GPtrArray *array)\n{\n  g_return_val_if_fail (array, FALSE);"
    return core(s,"_GRealPtrArray",ARRAY,anchor,r'''
  {
    DWORD slot = c545d_cap_slot ();
    if (c545d_cap_active (slot))
      {
        const GRealPtrArray *a = (const GRealPtrArray *) array;
        C545DCapRow row = {2, a->len, 0, a->alloc, sizeof (gpointer),
                          0, a->null_terminated, c545d_ptr_capacity_bytes (a)};
        c545d_cap_record (slot, &row);
      }
  }''',h)
GIO=r'''
static C545DCapScope c545d_capacity_buffer;
static void
c545d_capacity_map (GHashTable *table, guint *expected)
{
  if (table)
    {
      (void) g_hash_table_size (table);
      ++*expected;
    }
}
static void
c545d_capacity_array (GPtrArray *array, guint *expected)
{
  if (array)
    {
      (void) g_ptr_array_is_null_terminated (array);
      ++*expected;
    }
}
static void
c545d_capacity_report (void)
{
  static guint seq;
  GHashTable *tables[] = {extensions, urls, apps_by_id, apps_by_exe, fake_apps, handlers};
  DWORD slot = c545d_cap_slot ();
  guint root;
  static gboolean prepared;
  if (!prepared)
    {
      volatile unsigned char *p = (volatile unsigned char *) &c545d_capacity_buffer;
      gsize i;
      for (i = 0; i < sizeof (c545d_capacity_buffer); i++)
        p[i] = 0;
      prepared = TRUE;
    }
  if (slot == TLS_OUT_OF_INDEXES)
    return;
  ++seq;
  for (root = 0; root < G_N_ELEMENTS (tables); root++)
    {
      GHashTableIter it;
      gpointer value;
      guint expected = 0, i;
      guint64 hashes = 0, arrays = 0, hash_bytes = 0, array_bytes = 0;
      guint64 hash_nodes = 0, ptr_len = 0;
      if (!tables[root] || !c545d_cap_begin (slot, &c545d_capacity_buffer))
        g_error ("C545D capacity scope begin failed");
      c545d_capacity_map (tables[root], &expected);
      g_hash_table_iter_init (&it, tables[root]);
      while (g_hash_table_iter_next (&it, NULL, &value))
        {
          if (!value)
            g_error ("C545D capacity null root value");
          if (root == 0)
            c545d_capacity_map (((GWin32AppInfoFileExtension *) value)->handlers, &expected);
          else if (root == 1)
            c545d_capacity_map (((GWin32AppInfoURLSchema *) value)->handlers, &expected);
          else if (root == 5)
            c545d_capacity_array (((GWin32AppInfoHandler *) value)->verbs, &expected);
          else
            {
              GWin32AppInfoApplication *app = value;
              c545d_capacity_map (app->supported_urls, &expected);
              c545d_capacity_map (app->supported_exts, &expected);
              c545d_capacity_array (app->verbs, &expected);
            }
        }
      if (!c545d_cap_end (slot, &c545d_capacity_buffer) ||
          c545d_capacity_buffer.count != expected)
        g_error ("C545D capacity scope coverage failed");
      for (i = 0; i < expected; i++)
        {
          const C545DCapRow *r = &c545d_capacity_buffer.rows[i];
          if (r->kind == 1)
            {
              if (r->nodes > r->occupied || r->occupied > r->slots ||
                  r->slots == 0 || (r->slots & (r->slots - 1)) ||
                  (r->key_width != 4 && r->key_width != 8) ||
                  (r->value_width != 4 && r->value_width != 8) || r->alias > 1 ||
                  r->bytes != r->slots * (4 + r->key_width + (r->alias ? 0 : r->value_width)))
                g_error ("C545D capacity hash arithmetic failed");
              ++hashes; hash_bytes += r->bytes; hash_nodes += r->nodes;
            }
          else if (r->kind == 2)
            {
              if (r->alias > 1 || r->nodes > r->slots ||
                  r->bytes != r->slots * sizeof (gpointer) ||
                  (r->alias && r->slots && r->nodes >= r->slots))
                g_error ("C545D capacity array arithmetic failed");
              ++arrays; array_bytes += r->bytes; ptr_len += r->nodes;
            }
          else
            g_error ("C545D capacity unexpected row");
        }
      g_print ("C545D_CAP_GRAPH,seq=%u,root=%u,hashes=%llu,arrays=%llu,hash_bytes=%llu,array_bytes=%llu,hash_nodes=%llu,ptr_len=%llu\n",
               seq, root, (unsigned long long) hashes, (unsigned long long) arrays,
               (unsigned long long) hash_bytes, (unsigned long long) array_bytes,
               (unsigned long long) hash_nodes, (unsigned long long) ptr_len);
    }
}
'''
def patch_gio(s,h):
    need(s.count(START)==1 and s.count(END)==1 and "c545d_capacity_report" not in s,"gio_identity")
    a=s.index(START);b=s.index(END,a)
    return s[:a]+h+"\n"+RESOLVER+GIO+once(s[a:b],LOCK,LOCK+"\n  c545d_capacity_report ();")+s[b:]
CHILD=r'''
static volatile LONG c545d_slot_ci = -1;
/* Export in the disposable EXE only. No SDK DLL export change. */
__declspec(dllexport) DWORD __cdecl c545d_capacity_slot_ci(void)
{
    return (DWORD)InterlockedCompareExchange(&c545d_slot_ci,0,0);
}
static int c545d_capacity_init(void)
{
    DWORD slot;
    wchar_t ci[8],mode[8];
    if(GetEnvironmentVariableW(L"GITHUB_ACTIONS",ci,8)!=4 || wcscmp(ci,L"true")!=0) return 0;
    if(GetEnvironmentVariableW(L"C545D_CAPACITY_MODE",mode,8)!=1) return 0;
    if(mode[0]==L'0') return 1;
    if(mode[0]!=L'1') return 0;
    slot=TlsAlloc();
    if(slot==TLS_OUT_OF_INDEXES) return 0;
    InterlockedExchange(&c545d_slot_ci,(LONG)slot);
    return 1; /* intentionally process-lifetime; no reuse while DLLs active */
}
static int c545d_capacity_verify_core(void)
{
    wchar_t expected[32768],actual[32768];
    HMODULE m=GetModuleHandleW(L"glib-2.0-0.dll");
    DWORD n=GetEnvironmentVariableW(L"C545D_EXPECTED_GLIB_DLL",expected,32768);
    DWORD k=m?GetModuleFileNameW(m,actual,32768):0;
    int ok=n>0 && n<32768 && k>0 && k<32768 && _wcsicmp(expected,actual)==0;
    printf("C545D_CAP_CORE_PATH,match=%d\n",ok);fflush(stdout);
    return ok;
}
'''
def patch_child(s):
    anchor="int main(int argc, char **argv)\n{"
    s=once(s,anchor,CHILD+"\n"+anchor+"\n    if (!c545d_capacity_init() || !c545d_capacity_verify_core()) return 44;")
    return s
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--src",type=Path)
    p.add_argument("--child",type=Path)
    a=p.parse_args()
    if a.src:
        h=Path(__file__).with_name("c545d_capacity_scope_ci.h").read_text(encoding="utf-8")
        out=[]
        for name,fn in (("glib/ghash.c",patch_hash),("glib/garray.c",patch_array),("gio/gwin32appinfo.c",patch_gio)):
            path=a.src/name
            raw=path.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
            patched=fn(raw.decode("utf-8").replace("\r\n","\n"),h)
            out.append((path,patched.replace("\n",nl).encode("utf-8")))
        for path,data in out: path.write_bytes(data)
        print("C545D_CAP_INTEGRATION_SOURCE_PASS,files=3,new_dll_exports=0,edge_weighted=1")
    elif a.child:
        need(a.child.name=="c545d_gio_preinit_probe.c","disposable")
        raw=a.child.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
        a.child.write_bytes(patch_child(raw.decode("utf-8").replace("\r\n","\n")).replace("\n",nl).encode("utf-8"))
        print("C545D_CAP_INTEGRATION_CHILD_PASS,exe_export=1,process_lifetime_slot=1")
    else: p.error("mode")
if __name__=="__main__": main()
