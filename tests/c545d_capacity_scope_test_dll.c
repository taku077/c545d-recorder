/* Test DLL only; these exports are NOT added to GLib. */
#include "c545d_capacity_scope_ci.h"
__declspec(dllexport) void __cdecl c545d_test_emit(DWORD slot,uint64_t tag)
{
    const C545DCapRow row={tag,1,1,8,4,4,1,64};
    c545d_cap_record(slot,&row);
}
