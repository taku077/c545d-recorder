/* Disposable runner only. No AppInfo until explicit query/monitor marker. */
#include <windows.h>
#include <psapi.h>
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static void marker(const char *s){puts(s);fflush(stdout);}
static gboolean identity(const wchar_t *name,const wchar_t *env){
    wchar_t actual[32768],expected[32768];
    HMODULE m=GetModuleHandleW(name);
    DWORD n=GetEnvironmentVariableW(env,expected,G_N_ELEMENTS(expected));
    DWORD k=m?GetModuleFileNameW(m,actual,G_N_ELEMENTS(actual)):0;
    return n>0 && n<G_N_ELEMENTS(expected)&&k>0&&k<G_N_ELEMENTS(actual)&&_wcsicmp(expected,actual)==0;
}
static gboolean report(unsigned index){
    PROCESS_MEMORY_COUNTERS_EX m={0}; DWORD h=0;
    m.cb=sizeof(m);
    if(!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&m,sizeof(m))||
       !GetProcessHandleCount(GetCurrentProcess(),&h))return FALSE;
    printf("C545D_DEFER_RESOURCE,index=%u,private=%llu,handles=%lu\n",index,(unsigned long long)m.PrivateUsage,(unsigned long)h);fflush(stdout);
    return TRUE;
}
static gboolean file_work(unsigned i){
    GError *err=NULL;gchar *readback=NULL;gsize len=0;
    char name[96],payload[32];
    g_snprintf(name,sizeof name,"demand-probe-%lu.tmp",(unsigned long)GetCurrentProcessId());
    g_snprintf(payload,sizeof payload,"probe-%u",i);
    GFile *file=g_file_new_for_path(name);
    gboolean ok=g_file_replace_contents(file,payload,strlen(payload),NULL,FALSE,G_FILE_CREATE_PRIVATE,NULL,NULL,&err);
    if(ok)ok=g_file_load_contents(file,NULL,&readback,&len,NULL,&err);
    if(ok)ok=len==strlen(payload)&&memcmp(readback,payload,len)==0;
    if(!g_file_delete(file,NULL,NULL))ok=FALSE;
    g_free(readback);g_clear_error(&err);g_object_unref(file);return ok;
}
static gint cmp(gconstpointer a,gconstpointer b){return g_strcmp0(*(char*const*)a,*(char*const*)b);}
static gboolean graph(void){
    GList *apps=g_app_info_get_all();
    GPtrArray *ids=g_ptr_array_new_with_free_func(g_free);GChecksum *c=g_checksum_new(G_CHECKSUM_SHA256);
    for(GList *p=apps;p;p=p->next){
        const char *id=g_app_info_get_id(G_APP_INFO(p->data));
        g_ptr_array_add(ids,g_strdup(id?id:""));
    }
    g_ptr_array_sort(ids,cmp);
    for(guint i=0;i<ids->len;i++){
        const char *id=g_ptr_array_index(ids,i);
        g_checksum_update(c,(const guchar*)id,strlen(id)+1);
    }
    printf("C545D_DEFER_GRAPH,count=%u,sha256=%s\n",ids->len,g_checksum_get_string(c));fflush(stdout);
    gboolean ok=ids->len>0;
    g_checksum_free(c);g_ptr_array_unref(ids);g_list_free_full(apps,g_object_unref);return ok;
}
int main(int argc,char **argv){
    if(argc!=2 || (strcmp(argv[1],"none")&&strcmp(argv[1],"query")&&strcmp(argv[1],"monitor")))return 2;
    if(!identity(L"gio-2.0-0.dll",L"C545D_EXPECTED_GIO_DLL")||
       !identity(L"glib-2.0-0.dll",L"C545D_EXPECTED_GLIB_DLL"))return 3;
    marker("C545D_DEFER_IDENTITY,gio=1,glib=1");
    HKEY key=NULL;wchar_t name[96],value[128];
    _snwprintf_s(name,G_N_ELEMENTS(name),_TRUNCATE,L"C545D_DemandProbe_%lu",(unsigned long)GetCurrentProcessId());
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\RegisteredApplications",0,KEY_SET_VALUE,&key)!=ERROR_SUCCESS)return 4;
    int rc=0;GAppInfoMonitor *monitor=NULL;
    Sleep(1500);
    if(!report(0)){rc=5;goto cleanup;}
    marker("C545D_DEFER_WORK_BEGIN");
    for(unsigned i=1;i<=8;i++){
        _snwprintf_s(value,G_N_ELEMENTS(value),_TRUNCATE,L"Software\\C545D_NoSuchCapabilities\\%u",i);
        if(RegSetValueExW(key,name,0,REG_SZ,(const BYTE*)value,(DWORD)((wcslen(value)+1)*sizeof(wchar_t)))!=ERROR_SUCCESS||!file_work(i)){rc=6;goto cleanup;}
        Sleep(900);
        while(g_main_context_iteration(NULL,FALSE)){}
        if(!report(i)){rc=7;goto cleanup;}
    }
    marker("C545D_DEFER_PRE_CONSUMER");
    if(!strcmp(argv[1],"query")){if(!graph()){rc=8;goto cleanup;}}
    if(!strcmp(argv[1],"monitor")){
        monitor=g_app_info_monitor_get();
        if(!monitor){rc=9;goto cleanup;}
        Sleep(1500);while(g_main_context_iteration(NULL,FALSE)){}
        marker("C545D_DEFER_MONITOR_READY");
        /* This first graph query is deliberately after monitor-only window. */
        if(!graph()){rc=10;goto cleanup;}
    }
cleanup:
    if(RegDeleteValueW(key,name)!=ERROR_SUCCESS)rc=11;
    RegCloseKey(key);
    if(monitor)g_object_unref(monitor);
    Sleep(1500);
    if(!report(9))rc=12;
    if(!rc)marker("C545D_DEFER_DONE,files=8,cleanup=1");
    return rc;
}
