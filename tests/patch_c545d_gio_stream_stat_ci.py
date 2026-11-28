#!/usr/bin/env python3
"""CI-only pinned IStream::Stat path-buffer safety guard and native fragment.
No change to the active resource census; no claim that XmlLite calls this path.
"""
import argparse
from pathlib import Path

OLD = """          buffer = CoTaskMemAlloc (buffer_size);
          buffer[buffer_size - 1] = 0;
          buffer_size2 = GetFinalPathNameByHandleW (self->file_handle, buffer, buffer_size, 0);

          if (buffer_size2 < buffer_size)
            break;

          error = GetLastError ();
          CoTaskMemFree (buffer);
          if (buffer_size2 == 0)
            return __HRESULT_FROM_WIN32 (error);"""
NEW = """          if ((SIZE_T) buffer_size > ((SIZE_T) -1) / sizeof (*buffer))
            return E_OUTOFMEMORY;
          buffer = CoTaskMemAlloc ((SIZE_T) buffer_size * sizeof (*buffer));
          if (buffer == NULL)
            return E_OUTOFMEMORY;
          buffer[buffer_size - 1] = 0;
          buffer_size2 = GetFinalPathNameByHandleW (self->file_handle, buffer, buffer_size, 0);

          if (buffer_size2 != 0 && buffer_size2 < buffer_size)
            break;

          error = GetLastError ();
          CoTaskMemFree (buffer);
          if (buffer_size2 == 0)
            return __HRESULT_FROM_WIN32 (error);"""
START = "static HRESULT STDMETHODCALLTYPE\n_file_sync_stream_stat ("
END = "\nstatic HRESULT STDMETHODCALLTYPE\n_file_sync_stream_clone ("

def patch(s):
    if s.count(START)!=1 or s.count(END)!=1:
        raise ValueError("stat_scope")
    i=s.index(START); j=s.index(END,i)
    body=s[i:j]
    if body.count(OLD)!=1: raise ValueError("stat_anchor")
    return s[:i]+body.replace(OLD,NEW,1)+s[j:]

def harness(s):
    body=s[s.index(START):s.index(END,s.index(START))]
    if body.count(NEW)!=1: raise ValueError("patched_fragment")
    return r'''#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <wchar.h>
#include <string.h>
typedef struct {
  IStream self;
  ULONG ref_count;
  HANDLE file_handle;
  BOOL owns_handle;
  DWORD stgm_mode;
} GWin32FileSyncStream;
static int mode, allocations, frees, writes, wrong_size;
static DWORD requested;
static void *test_alloc(SIZE_T n) {
  ++allocations;
  if (n != (SIZE_T)requested*sizeof(wchar_t)) ++wrong_size;
  return mode==1 ? NULL : CoTaskMemAlloc(n);
}
static void test_free(void *p) { ++frees; CoTaskMemFree(p); }
static DWORD test_path(HANDLE h, LPWSTR buf, DWORD n, DWORD flags) {
  if (!buf) { requested=GetFinalPathNameByHandleW(h,NULL,0,flags); return requested; }
  ++writes;
  if (mode==2) { SetLastError(ERROR_ACCESS_DENIED); return 0; }
  if (mode==3 && writes==1) return n+1;
  return GetFinalPathNameByHandleW(h,buf,n,flags);
}
#define CoTaskMemAlloc test_alloc
#define CoTaskMemFree test_free
#define GetFinalPathNameByHandleW test_path
''' + body + r'''
#undef CoTaskMemAlloc
#undef CoTaskMemFree
#undef GetFinalPathNameByHandleW
int main(void) {
  wchar_t path[MAX_PATH], dir[MAX_PATH], actual[MAX_PATH];
  GWin32FileSyncStream self={0};
  STATSTG stat;
  HRESULT hr;
  int i;
  DWORD n=GetTempPathW(MAX_PATH,dir);
  if (!n || n>=MAX_PATH || !GetTempFileNameW(dir,L"c54",0,path)) return 1;
  self.file_handle=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_DELETE_ON_CLOSE,NULL);
  if (self.file_handle==INVALID_HANDLE_VALUE) { DeleteFileW(path); return 2; }
  self.stgm_mode=STGM_READ;
  n=GetFinalPathNameByHandleW(self.file_handle,actual,MAX_PATH,0);
  if (!n || n>=MAX_PATH) return 3;
  for(i=0;i<4;i++) {
    mode=i; allocations=frees=writes=wrong_size=0; memset(&stat,0,sizeof(stat));
    hr=_file_sync_stream_stat(&self.self,&stat,STATFLAG_DEFAULT);
    if(wrong_size) return 4;
    if(i==0 || i==3) {
      if(hr!=S_OK || !stat.pwcsName || wcscmp(stat.pwcsName,actual)!=0) return 5;
      CoTaskMemFree(stat.pwcsName);
      if(allocations!=(i==3?2:1) || frees!=(i==3?1:0)) return 6;
    } else if(i==1) {
      if(hr!=E_OUTOFMEMORY || allocations!=1 || writes!=0 || frees!=0 || stat.pwcsName) return 7;
    } else {
      if(hr!=HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || allocations!=1 || writes!=1 || frees!=1 || stat.pwcsName) return 8;
    }
  }
  mode=0; allocations=frees=writes=0; memset(&stat,0,sizeof(stat));
  if(_file_sync_stream_stat(&self.self,&stat,STATFLAG_NONAME)!=S_OK || stat.pwcsName || allocations || writes) return 9;
  CloseHandle(self.file_handle);
  puts("C545D_STREAM_STAT_NATIVE_PASS,real_path=1,allocation_failure=1,path_failure=1,retry=1,noname=1,full_parser_runtime=0");
  return 0;
}
'''

def main():
    p=argparse.ArgumentParser()
    p.add_argument("source",type=Path)
    p.add_argument("--harness",type=Path,required=True)
    a=p.parse_args()
    if a.source.name!="gwin32file-sync-stream.c" or a.source.parent.name!="gio":
        raise ValueError("source_name")
    raw=a.source.read_bytes()
    nl="\r\n" if b"\r\n" in raw else "\n"
    src=raw.decode("utf-8").replace("\r\n","\n")
    out=patch(src)
    for bad in (out,src.replace(OLD,""),src.replace(OLD,OLD+"\n"+OLD)):
        try: patch(bad)
        except ValueError: continue
        raise ValueError("negative_accepted")
    a.harness.write_text(harness(out),encoding="utf-8")
    a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_STREAM_STAT_SOURCE_PASS,positive=1,negative=3,byte_capacity=1,null_guard=1,failed_path_guard=1")
if __name__=="__main__": main()
