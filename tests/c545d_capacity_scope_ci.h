/* Disposable Windows CI protocol; not a public GLib ABI.
 * The child owns one TLS slot for its entire lifetime. A synchronous
 * observation scope owns a fixed buffer on the calling thread.
 * Only controlled CI children may use this protocol.
 */
#ifndef C545D_CAPACITY_SCOPE_CI_H
#define C545D_CAPACITY_SCOPE_CI_H
#include <windows.h>
#include <stdint.h>
#define C545D_CAP_LIMIT 4096u
#define C545D_CAP_MAGIC UINT64_C(0x4335343544434150)
typedef struct {
    uint64_t kind, nodes, occupied, slots, key_width, value_width, alias, bytes;
} C545DCapRow;
typedef struct {
    uint64_t magic;
    DWORD thread;
    unsigned count, overflow;
    C545DCapRow rows[C545D_CAP_LIMIT];
} C545DCapScope;

static __inline void c545d_cap_record(DWORD slot, const C545DCapRow *row)
{
    DWORD error=GetLastError();
    C545DCapScope *scope=NULL;
    if(slot!=TLS_OUT_OF_INDEXES) scope=(C545DCapScope *)TlsGetValue(slot);
    if(scope && scope->magic==C545D_CAP_MAGIC && scope->thread==GetCurrentThreadId()) {
        if(scope->count<C545D_CAP_LIMIT) scope->rows[scope->count++]=*row;
        else scope->overflow=1;
    }
    SetLastError(error);
}
static __inline BOOL c545d_cap_begin(DWORD slot,C545DCapScope *scope)
{
    if(slot==TLS_OUT_OF_INDEXES || !scope || TlsGetValue(slot)!=NULL ||
       GetLastError()!=ERROR_SUCCESS) return FALSE;
    scope->magic=C545D_CAP_MAGIC;scope->thread=GetCurrentThreadId();
    scope->count=0;scope->overflow=0;
    if(!TlsSetValue(slot,scope)){scope->magic=0;return FALSE;}
    return TRUE;
}
static __inline BOOL c545d_cap_end(DWORD slot,C545DCapScope *scope)
{
    if(slot==TLS_OUT_OF_INDEXES || !scope || TlsGetValue(slot)!=scope ||
       scope->magic!=C545D_CAP_MAGIC || scope->thread!=GetCurrentThreadId()) return FALSE;
    if(!TlsSetValue(slot,NULL)) return FALSE;
    scope->magic=0;
    return scope->overflow==0;
}
#endif
