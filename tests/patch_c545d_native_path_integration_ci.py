#!/usr/bin/env python3
"""CI-only integrated path route counts and manifest/callback coverage.
No production exports, forced cleanup or changed callback return values.
"""
import argparse
from pathlib import Path
from patch_c545d_native_path_safety_ci import patch as safety, one
from audit_c545d_gio_16_cycle_ci import patch as patch16

CALL=r'''          if (sax->application_usermodelid != NULL)
            sax->exit_early = !sax->callback (sax->user_data, sax->wcs_full_name, sax->wcs_name,
                                              sax->wcs_display_name, sax->application_usermodelid,
                                              sax->applist, sax->supported_extgroups, sax->supported_protocols);'''
def parser(s):
    s=safety(s)
    s=one(s,"struct _xml_sax_state\n{","struct _xml_sax_state\n{\n  guint *c545d_route_callbacks;")
    s=one(s,"  guint native_match = 0, native_mismatch = 0;","  guint native_match = 0, native_mismatch = 0;\n  guint c545d_seen = 0, c545d_original = 0, c545d_parse_ok = 0, c545d_parse_fail = 0, c545d_callbacks = 0;\n  gboolean c545d_force = g_getenv (\"C545D_CI_NATIVE_PATH_FORCE_FAIL\") != NULL;")
    a='      canned_com_error_handler_pkg ("IIterator_get_Current()", package_cleanup);'
    s=one(s,a,a+"\n      c545d_seen++;")
    a="          native_path = c545d_path_fetch (GetPackagePathByFullName, wcs_full_name,\n                                         g_try_malloc_n, g_free);"
    s=one(s,a,"          native_path = c545d_path_fetch (c545d_force ? NULL : GetPackagePathByFullName, wcs_full_name,\n                                         g_try_malloc_n, g_free);")
    a="          hr = IPackage_get_InstalledLocation (ipackage, &package_install_location);"
    s=one(s,a,"          c545d_original++;\n"+a)
    s=one(s,"      sax->callback = callback;","      sax->c545d_route_callbacks = &c545d_callbacks;\n      sax->callback = callback;")
    a='      if (g_getenv ("C545D_DIAG_UWP_SKIP_MANIFEST") == NULL)\n        parse_manifest_file (sax);'
    s=one(s,a,'      if (g_getenv ("C545D_DIAG_UWP_SKIP_MANIFEST") == NULL)\n        {\n          if (parse_manifest_file (sax))\n            c545d_parse_ok++;\n          else\n            c545d_parse_fail++;\n        }')
    s=one(s,CALL,CALL.replace("            sax->exit_early", "            {\n              if (sax->c545d_route_callbacks != NULL)\n                ++*sax->c545d_route_callbacks;\n              sax->exit_early")+"\n            }")
    a="  return c545d_ci_package_scan_finished (result, error);"
    s=one(s,a,r'''  g_print ("C545D_ROUTE_SCAN,seen=%u,original=%u,success=%u,fallback=%u,match=%u,mismatch=%u,parse_ok=%u,parse_fail=%u,callbacks=%u,result=%d\n",
           c545d_seen, c545d_original, native_success, native_fallback, native_match, native_mismatch,
           c545d_parse_ok, c545d_parse_fail, c545d_callbacks, result);
'''+a)
    return s

# Snapshot public AppInfo fields after the final resource sample. Only digest
# emitted; not proof of private graph identity or all associations.
GRAPH=r'''
static gint c545d_graph_cmp(gconstpointer a, gconstpointer b)
{
    return g_strcmp0(*(char * const *)a, *(char * const *)b);
}
static void c545d_graph_field(GChecksum *sum, const char *s)
{
    const guchar marker = s != NULL;
    guint64 n = GUINT64_TO_LE(s ? (guint64)strlen(s) : 0);
    g_checksum_update(sum, &marker, 1);
    g_checksum_update(sum, (const guchar *)&n, sizeof(n));
    if(s) g_checksum_update(sum, (const guchar *)s, strlen(s));
}
static void c545d_public_graph(void)
{
    GList *apps = g_app_info_get_all(), *l;
    GPtrArray *rows = g_ptr_array_new_with_free_func(g_free);
    GChecksum *all = g_checksum_new(G_CHECKSUM_SHA256);
    for(l=apps;l;l=l->next){
        GAppInfo *a=G_APP_INFO(l->data);
        GChecksum *c=g_checksum_new(G_CHECKSUM_SHA256);
        GPtrArray *types=g_ptr_array_new();
        const char * const *t=g_app_info_get_supported_types(a);
        const char *flags=g_app_info_should_show(a) ? "1" : "0";
        c545d_graph_field(c,g_app_info_get_id(a));
        c545d_graph_field(c,g_app_info_get_name(a));
        c545d_graph_field(c,g_app_info_get_display_name(a));
        c545d_graph_field(c,g_app_info_get_executable(a));
        c545d_graph_field(c,g_app_info_get_commandline(a));
        c545d_graph_field(c,flags);
        if(t) for(;*t;t++) g_ptr_array_add(types,(gpointer)*t);
        g_ptr_array_sort(types,c545d_graph_cmp);
        for(guint i=0;i<types->len;i++) c545d_graph_field(c,g_ptr_array_index(types,i));
        g_ptr_array_unref(types);
        g_ptr_array_add(rows,g_strdup(g_checksum_get_string(c)));
        g_checksum_free(c);
    }
    g_ptr_array_sort(rows,c545d_graph_cmp);
    for(guint i=0;i<rows->len;i++) c545d_graph_field(all,g_ptr_array_index(rows,i));
    printf("C545D_ROUTE_GRAPH,count=%u,sha256=%s\n",rows->len,g_checksum_get_string(all));
    g_checksum_free(all);
    g_ptr_array_unref(rows);
    g_list_free_full(apps,g_object_unref);
    fflush(stdout);
}
'''
def child(s):
    s=patch16(s)
    a="int main(int argc, char **argv)\n{"
    s=one(s,a,GRAPH+"\n"+a)
    a='    printf("GIO_PROBE_DONE,cycles=%d,notifications=%ld,reg_changes=%d\\n",'
    return one(s,a,"    c545d_public_graph();\n"+a)

def main():
    p=argparse.ArgumentParser();p.add_argument("--parser",type=Path);p.add_argument("--child",type=Path);a=p.parse_args()
    path=a.parser or a.child
    if path is None or path.name!=("gwin32packageparser.c" if a.parser else "c545d_gio_preinit_probe.c"):p.error("disposable source only")
    raw=path.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n";s=raw.decode("utf-8").replace("\r\n","\n")
    fn=parser if a.parser else child
    out=fn(s)
    try:fn(out)
    except ValueError:pass
    else:raise ValueError("duplicate accepted")
    path.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_ROUTE_SOURCE_PASS,parser=%d,child=%d,release_HOLD=1"%(bool(a.parser),bool(a.child)))
if __name__=="__main__":main()
