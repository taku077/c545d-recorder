#!/usr/bin/env python3
"""CI-only registry owner census, after owned-path and watch overlays.
Counters cover registry GObject init/finalize, stack iterator init/clear,
heap iterator copy/free, and watch status block alloc/free. No extra refs.
Report before current public enumeration creates wrappers; no public exports.
"""
import argparse
from pathlib import Path

TYPES=("key","subkey_iter","value_iter","subkey_copy","value_copy","watch_block")

def once(s,a,b):
    if s.count(a)!=1: raise ValueError("registry_census_anchor")
    return s.replace(a,b,1)

def insert(s,start,end,anchor,after):
    if s.count(start)!=1: raise ValueError("function_anchor")
    a=s.index(start)
    b=s.index(end,a+len(start))
    return s[:a]+once(s[a:b],anchor,after)+s[b:]

def inc(which,i): return f"  g_atomic_int_inc (&c545d_reg_{which}[{i}]);"

def patch_registry(s):
    if "c545d_reg_birth" in s: raise ValueError("already_patched")
    anchor="GWin32RegistrySubkeyIter *\ng_win32_registry_subkey_iter_copy ("
    helper=r'''/* CI-only, no additional object refs or tracking allocations. */
static gint c545d_reg_birth[6], c545d_reg_final[6], c545d_reg_seq;
void c545d_ci_registry_census_report (void);
void
c545d_ci_registry_census_report (void)
{
  gint b[6], f[6], i;
  for (i=0; i<6; i++)
    {
      b[i]=g_atomic_int_get (&c545d_reg_birth[i]);
      f[i]=g_atomic_int_get (&c545d_reg_final[i]);
    }
  g_print ("C545D_REG_CENSUS,seq=%d,birth=%d:%d:%d:%d:%d:%d,final=%d:%d:%d:%d:%d:%d\n",
           g_atomic_int_add (&c545d_reg_seq, 1)+1,
           b[0],b[1],b[2],b[3],b[4],b[5],f[0],f[1],f[2],f[3],f[4],f[5]);
}
'''
    s=once(s,anchor,helper+"\n"+anchor)
    init="g_win32_registry_key_init (GWin32RegistryKey *key)\n{"
    s=once(s,init,init+"\n"+inc("birth",0))
    mark="static void\ng_win32_registry_key_class_init (GWin32RegistryKeyClass *klass)"
    final="static void\nc545d_registry_key_finalize (GObject *object)\n{\n"+inc("final",0)+"\n  G_OBJECT_CLASS (g_win32_registry_key_parent_class)->finalize (object);\n}\n\n"
    s=once(s,mark,final+mark)
    a="  gobject_class->dispose = g_win32_registry_key_dispose;"
    s=once(s,a,a+"\n  gobject_class->finalize = c545d_registry_key_finalize;")
    for i,kind in enumerate(("subkey","value"),1):
        prefix="g_win32_registry_"+kind+"_iter_"
        s=insert(s,prefix+"init (GWin32Registry", "/**", "  return TRUE;",inc("birth",i)+"\n  return TRUE;")
        s=insert(s,prefix+"clear (GWin32Registry", "/**","  g_clear_object (&iter->key);","  g_clear_object (&iter->key);\n"+inc("final",i))
        s=insert(s,prefix+"copy (const GWin32Registry", "/**","  return new_iter;",inc("birth",i+2)+"\n  return new_iter;")
        s=insert(s,prefix+"free (GWin32Registry", "/**","  g_free (iter);","  g_free (iter);\n"+inc("final",i+2))
    a="  status_block = g_malloc (sizeof (IO_STATUS_BLOCK));"
    s=once(s,a,a+"\n"+inc("birth",5))
    a="  g_free (status_block);"
    if s.count(a)!=2: raise ValueError("watch_release_coverage")
    s=s.replace(a,a+"\n"+inc("final",5))
    # Check all increments are exactly where expected, including both watch exits.
    for i in range(6):
        if s.count(inc("birth",i))!=1 or s.count(inc("final",i))!=(2 if i==5 else 1):
            raise ValueError("counter_coverage")
    return s

def patch_appinfo(s):
    if "c545d_ci_registry_census_report" in s: raise ValueError("already_patched")
    a="GList *\ng_app_info_get_all_impl (void)"
    s=once(s,a,"void c545d_ci_registry_census_report (void);\n\n"+a)
    lock="  g_mutex_lock (&gio_win32_appinfo_mutex);"
    return insert(s,a,"GList *\ng_app_info_get_all_for_type_impl",lock,lock+"\n  c545d_ci_registry_census_report ();")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("registry",type=Path)
    p.add_argument("appinfo",type=Path)
    a=p.parse_args()
    files=((a.registry,"gwin32registrykey.c",patch_registry),(a.appinfo,"gwin32appinfo.c",patch_appinfo))
    results=[]
    for path,name,fn in files:
        if path.name!=name or path.parent.name!="gio": raise ValueError("source_name")
        raw=path.read_bytes()
        nl="\r\n" if b"\r\n" in raw else "\n"
        results.append((path,fn(raw.decode("utf-8").replace("\r\n","\n")).replace("\n",nl).encode("utf-8")))
    for path,data in results: path.write_bytes(data)
    print("C545D_REG_CENSUS_PATCH_PASS,types=6,extra_refs=0,watch_release_paths=2,raw_addresses=0")
if __name__=="__main__": main()
