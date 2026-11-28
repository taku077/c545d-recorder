// CI-only standalone WinRT vs Win32 package path test, no private paths emitted.
#include <windows.h>
#include <appmodel.h>
#include <cstdlib>
#include <cstdio>
#include <cwchar>
#include <string_view>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Management.Deployment.h>
#include "c545d_path_helper.h"

static unsigned mode, calls, allocs, frees;
static void *tracked_alloc(size_t n,size_t size){
    if(mode==5)return nullptr;
    void *p=std::malloc(n*size);if(p)++allocs;return p;
}
static void tracked_free(void *p){if(p)++frees;std::free(p);}
static LONG WINAPI mock_api(PCWSTR,UINT32 *n,PWSTR out){
    ++calls;
    if(!out){
        *n=mode==2?0:mode==3?1:mode==4?32769:5;
        return mode==1?ERROR_ACCESS_DENIED:ERROR_INSUFFICIENT_BUFFER;
    }
    if(*n!=5)return ERROR_INVALID_PARAMETER;
    switch(mode){
        case 6: return ERROR_INSUFFICIENT_BUFFER;
        case 7: *n=6;return ERROR_SUCCESS;
        case 8: *n=1;return ERROR_SUCCESS;
        case 9: return ERROR_SUCCESS; // no terminator
        case 10: out[0]=L'\0';out[4]=L'\0';return ERROR_SUCCESS;
        case 11: return ERROR_ACCESS_DENIED;
        default: out[0]=L'C';out[1]=L':';out[2]=L'\\';out[3]=L'x';out[4]=L'\0';return ERROR_SUCCESS;
    }
}
static int selftest(){
    for(mode=0;mode<=11;++mode){
        calls=allocs=frees=0;
        wchar_t *p=c545d_path_fetch(mock_api,L"package",tracked_alloc,tracked_free);
        const bool ok=mode==0?p&&std::wcscmp(p,L"C:\\x")==0:p==nullptr;
        if(p)tracked_free(p);
        unsigned expected_calls=mode>=1&&mode<=5?1:2;
        unsigned expected_allocs=mode>=1&&mode<=5?0:1;
        if(!ok||allocs!=frees||calls!=expected_calls||allocs!=expected_allocs){
            std::printf("C545D_PATH_FIXTURE_FAIL,case=%u,calls=%u,allocs=%u,frees=%u\n",mode,calls,allocs,frees);
            return 1;
        }
    }
    mode=0;calls=allocs=frees=0;
    if(c545d_path_fetch(nullptr,L"package",tracked_alloc,tracked_free)||
       c545d_path_fetch(mock_api,nullptr,tracked_alloc,tracked_free)||
       c545d_path_fetch(mock_api,L"",tracked_alloc,tracked_free)||
       calls||allocs||frees)return 2;
    std::puts("C545D_PATH_FIXTURE_PASS,positive=1,negative=14,balanced=1");
    return 0;
}
int main(){
    if(int rc=selftest())return rc;
    unsigned seen=0,match=0,mismatch=0,native_fail=0,original_fail=0,enumeration_fail=0;
    try{
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        {
            winrt::Windows::Management::Deployment::PackageManager manager;
            for(const auto& pkg:manager.FindPackagesForUser(L"")){
                if(++seen>512){++enumeration_fail;break;}
                try{
                    auto name=pkg.Id().FullName();
                    wchar_t *native=c545d_path_fetch(GetPackagePathByFullName,name.c_str(),std::calloc,std::free);
                    if(!native){++native_fail;continue;}
                    // Unique owner ensures buffer release even if WinRT throws.
                    struct Owner{wchar_t *p;~Owner(){std::free(p);}} owner{native};
                    try{
                        auto original=pkg.InstalledLocation().Path();
                        if(original.empty()){++original_fail;continue;}
                        if(std::wstring_view(native)==std::wstring_view(original.c_str(),original.size()))++match;
                        else ++mismatch;
                    }catch(...){++original_fail;}
                }catch(...){++original_fail;}
            }
        }
        winrt::uninit_apartment();
    }catch(...){++enumeration_fail;}
    std::printf("C545D_PATH_PARITY,seen=%u,match=%u,mismatch=%u,native_fail=%u,original_fail=%u,enumeration_fail=%u\n",
        seen,match,mismatch,native_fail,original_fail,enumeration_fail);
    if(seen==0||match!=seen||mismatch||native_fail||original_fail||enumeration_fail)return 3;
    std::puts("C545D_PATH_PARITY_PASS,exact=1,graph_proven=0,memory_proven=0,release_HOLD=1");
    return 0;
}
