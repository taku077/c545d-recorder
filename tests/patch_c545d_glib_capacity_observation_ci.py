#!/usr/bin/env python3
"""Standalone CI-only core build: numeric observations at existing getters.
No new exported symbol or cross-DLL private struct inspection.
Do not use this diagnostic core in production or the GIO workload yet.
"""
import argparse
from pathlib import Path
from patch_c545d_glib_capacity_ci import HASH, ARRAY, add, once, need

def patch_hash(s):
    s=add(s,"_GHashTable",HASH)
    s=once(s,'#include <string.h>  /* memset */','#include <string.h>  /* memset */\n#include <stdio.h>\n#include <stdlib.h>')
    anchor="g_hash_table_size (GHashTable *hash_table)\n{\n  g_return_val_if_fail (hash_table != NULL, 0);"
    return once(s,anchor,anchor+r'''
  if (getenv ("C545D_CI_CAPACITY_STANDALONE") != NULL)
    {
      guint64 kw = sizeof (gpointer), vw = sizeof (gpointer);
#ifdef USE_SMALL_ARRAYS
      kw = hash_table->have_big_keys ? BIG_ENTRY_SIZE : SMALL_ENTRY_SIZE;
      vw = hash_table->have_big_values ? BIG_ENTRY_SIZE : SMALL_ENTRY_SIZE;
#endif
      fprintf (stdout, "C545D_CAP_HASH,nodes=%u,occupied=%u,slots=%llu,key_width=%llu,value_width=%llu,alias=%u,bytes=%llu\n",
               hash_table->nnodes, hash_table->noccupied,
               (unsigned long long) hash_table->size,
               (unsigned long long) kw, (unsigned long long) vw,
               (unsigned) (hash_table->keys == hash_table->values),
               (unsigned long long) c545d_hash_capacity_bytes (hash_table));
      fflush (stdout);
    }''')

def patch_array(s):
    s=add(s,"_GRealPtrArray",ARRAY)
    s=once(s,'#include <stdlib.h>','#include <stdlib.h>\n#include <stdio.h>')
    anchor="g_ptr_array_is_null_terminated (GPtrArray *array)\n{\n  g_return_val_if_fail (array, FALSE);"
    return once(s,anchor,anchor+r'''
  if (getenv ("C545D_CI_CAPACITY_STANDALONE") != NULL)
    {
      const GRealPtrArray *a = (const GRealPtrArray *) array;
      fprintf (stdout, "C545D_CAP_PTR,len=%u,slots=%u,terminated=%u,bytes=%llu\n",
               a->len, a->alloc, (unsigned) a->null_terminated,
               (unsigned long long) c545d_ptr_capacity_bytes (a));
      fflush (stdout);
    }''')

def main():
    p=argparse.ArgumentParser()
    p.add_argument("hash",type=Path)
    p.add_argument("array",type=Path)
    a=p.parse_args()
    outputs=[]
    for path,name,fn in ((a.hash,"ghash.c",patch_hash),(a.array,"garray.c",patch_array)):
        need(path.name==name and path.parent.name=="glib","source_name")
        raw=path.read_bytes()
        nl="\r\n" if b"\r\n" in raw else "\n"
        src=raw.decode("utf-8").replace("\r\n","\n")
        out=fn(src)
        try: fn(out)
        except ValueError: pass
        else: raise ValueError("repatch_accepted")
        outputs.append((path,out.replace("\n",nl).encode("utf-8")))
    for path,data in outputs: path.write_bytes(data)
    print("C545D_CAP_OBSERVATION_SOURCE_PASS,types=2,new_exports=0,standalone_only=1")
if __name__=="__main__": main()
