#!/usr/bin/env python3
"""CI-only read-only capacity calculation in owning translation units.

No new exports, private-struct layout copies across DLLs or allocation
tracking. The preflight extracts the EXACT private structs and helpers
into a standalone native arithmetic harness, not a live GLib build.
The static helpers are intentionally not wired to public APIs yet.
"""
import argparse
from pathlib import Path

HASH=r'''
static guint64
c545d_hash_capacity_bytes (const GHashTable *table)
{
  guint64 key_width = sizeof (gpointer), value_width = sizeof (gpointer);
#ifdef USE_SMALL_ARRAYS
  key_width = table->have_big_keys ? BIG_ENTRY_SIZE : SMALL_ENTRY_SIZE;
  value_width = table->have_big_values ? BIG_ENTRY_SIZE : SMALL_ENTRY_SIZE;
#endif
  return (guint64) table->size *
         (sizeof (guint) + key_width +
          (table->keys == table->values ? 0 : value_width));
}
'''
ARRAY=r'''
static guint64
c545d_ptr_capacity_bytes (const GRealPtrArray *array)
{
  return (guint64) array->alloc * sizeof (gpointer);
}
'''
def need(ok,why):
    if not ok: raise ValueError(why)
def once(s,a,b):
    need(s.count(a)==1,"anchor")
    return s.replace(a,b,1)
def extract(s,name):
    start="struct "+name+"\n{"
    need(s.count(start)==1,"struct")
    i=s.index(start);j=s.index("\n};",i)+3
    return s[i:j]
def add(s,name,code):
    need("c545d_" not in s,"already_patched")
    struct=extract(s,name)
    return once(s,struct,struct+"\n"+code)
def harness(h,a):
    # Same struct declarations and same capacity helper code from the
    # source owner. Only basic GLib scalar/callback typedefs are provided.
    # This is a formula test, not an ABI/layout validation of an SDK DLL.
    need(h.count(HASH)==1 and a.count(ARRAY)==1,"helper_identity")
    return r'''#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
typedef void *gpointer;
typedef size_t gsize;
typedef int gint;
typedef unsigned int guint;
typedef uint64_t guint64;
typedef unsigned char guint8;
typedef int gatomicrefcount;
typedef guint (*GHashFunc)(const void *);
typedef gint (*GEqualFunc)(const void *,const void *);
typedef void (*GDestroyNotify)(gpointer);
typedef struct _GHashTable GHashTable;
typedef struct _GRealPtrArray GRealPtrArray;
#define BIG_ENTRY_SIZE sizeof(gpointer)
#define SMALL_ENTRY_SIZE sizeof(guint)
''' + extract(h,"_GHashTable")+"\n"+extract(a,"_GRealPtrArray")+"\n"+HASH+ARRAY+r'''
int main(void)
{
  GHashTable h={0};
  GRealPtrArray a={0};
  int k,v;
  guint64 key_width,value_width;
  h.size=32;
  for(k=0;k<2;k++) for(v=0;v<2;v++) {
    h.have_big_keys=(guint)k; h.have_big_values=(guint)v;
    h.keys=&k;h.values=&v;
#ifdef USE_SMALL_ARRAYS
    key_width=k?sizeof(gpointer):sizeof(guint);
    value_width=v?sizeof(gpointer):sizeof(guint);
#else
    key_width=value_width=sizeof(gpointer);
#endif
    if(c545d_hash_capacity_bytes(&h)!=32*(sizeof(guint)+key_width+value_width)) return 1;
    h.values=h.keys;
    if(c545d_hash_capacity_bytes(&h)!=32*(sizeof(guint)+key_width)) return 2;
  }
  h.size=0;
  if(c545d_hash_capacity_bytes(&h)!=0) return 3;
  h.size=UINT32_MAX;
  if(c545d_hash_capacity_bytes(&h)!=(guint64)UINT32_MAX*(sizeof(guint)+sizeof(gpointer))) return 4;
  a.alloc=0;
  if(c545d_ptr_capacity_bytes(&a)!=0) return 5;
  a.alloc=128;a.len=64;
  if(c545d_ptr_capacity_bytes(&a)!=128*sizeof(gpointer)) return 6;
  a.len=0;
  if(c545d_ptr_capacity_bytes(&a)!=128*sizeof(gpointer)) return 7;
  a.alloc=UINT32_MAX;
  if(c545d_ptr_capacity_bytes(&a)!=(guint64)UINT32_MAX*sizeof(gpointer)) return 8;
#ifdef USE_SMALL_ARRAYS
  puts("C545D_CAPACITY_FORMULA_PASS,small_arrays=1,hash_cases=10,ptr_cases=4,live_glib=0");
#else
  puts("C545D_CAPACITY_FORMULA_PASS,small_arrays=0,hash_cases=10,ptr_cases=4,live_glib=0");
#endif
  return 0;
}
'''
def main():
    p=argparse.ArgumentParser()
    p.add_argument("hash",type=Path)
    p.add_argument("array",type=Path)
    p.add_argument("--harness",required=True,type=Path)
    args=p.parse_args()
    inputs=[]
    for path,name,struct,code in ((args.hash,"ghash.c","_GHashTable",HASH),(args.array,"garray.c","_GRealPtrArray",ARRAY)):
        need(path.name==name and path.parent.name=="glib","source_name")
        raw=path.read_bytes()
        nl="\r\n" if b"\r\n" in raw else "\n"
        src=raw.decode("utf-8").replace("\r\n","\n")
        out=add(src,struct,code)
        for bad in (out,src.replace("struct "+struct+"\n{","struct missing\n{",1)):
            try: add(bad,struct,code)
            except ValueError: continue
            raise ValueError("negative_accepted")
        inputs.append((path,nl,out))
    args.harness.write_text(harness(inputs[0][2],inputs[1][2]),encoding="utf-8")
    for path,nl,out in inputs: path.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_CAPACITY_SOURCE_PASS,types=2,negative=4,new_exports=0,live_glib=0")
if __name__=="__main__": main()
