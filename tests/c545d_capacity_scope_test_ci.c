#include "c545d_capacity_scope_ci.h"
#include <stdio.h>
#include <string.h>
typedef void (__cdecl *Emit)(DWORD,uint64_t);
static Emit emit;
static DWORD slot;
static C545DCapScope a,b;
static DWORD WINAPI worker(void *unused)
{
    (void)unused;
    emit(slot,99); /* not in a scope */
    if(!c545d_cap_begin(slot,&b)) return 1;
    emit(slot,2);
    if(!c545d_cap_end(slot,&b) || b.count!=1 || b.rows[0].kind!=2) return 2;
    emit(slot,99);
    return 0;
}
int wmain(int argc,wchar_t **argv)
{
    HMODULE dll;
    FARPROC fn;
    HANDLE t;
    DWORD rc;
    unsigned i;
    if(argc!=2) return 1;
    dll=LoadLibraryW(argv[1]);if(!dll) return 2;
    fn=GetProcAddress(dll,"c545d_test_emit");
    if(!fn || sizeof(fn)!=sizeof(emit)) return 3;
    memcpy(&emit,&fn,sizeof(emit));
    slot=TlsAlloc();if(slot==TLS_OUT_OF_INDEXES) return 4;
    emit(slot,99);
    if(!c545d_cap_begin(slot,&a)) return 5;
    if(c545d_cap_begin(slot,&b)) return 6;
    SetLastError(ERROR_ACCESS_DENIED);
    emit(slot,1);
    if(GetLastError()!=ERROR_ACCESS_DENIED) return 7;
    t=CreateThread(NULL,0,worker,NULL,0,NULL);
    if(!t) return 8;
    if(WaitForSingleObject(t,10000)!=WAIT_OBJECT_0 ||
       !GetExitCodeThread(t,&rc) || rc!=0) return 9;
    CloseHandle(t);
    if(a.count!=1 || a.rows[0].kind!=1 || b.count!=1) return 10;
    if(!c545d_cap_end(slot,&a)) return 11;
    emit(slot,99);
    if(a.count!=1 || b.count!=1) return 12;
    if(!c545d_cap_begin(slot,&a)) return 13;
    for(i=0;i<C545D_CAP_LIMIT+1;i++) emit(slot,3);
    if(c545d_cap_end(slot,&a) || a.count!=C545D_CAP_LIMIT || !a.overflow) return 14;
    if(!c545d_cap_begin(slot,&a)) return 15;
    emit(slot,4);
    if(!c545d_cap_end(slot,&a) || a.count!=1 || a.rows[0].kind!=4) return 16;
    if(!TlsFree(slot) || !FreeLibrary(dll)) return 17;
    puts("C545D_CAP_SCOPE_PASS,cross_dll=1,thread_isolation=1,off_scope=1,nested_rejected=1,overflow_rejected=1,reset=1,last_error_preserved=1,live_glib=0");
    return 0;
}
