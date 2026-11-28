#!/usr/bin/env python3
"""Disposable exact GLib stream + actual Windows XmlLite call-path probe.
Use the already qualified Stat guard; never execute original undersized buffer.
Only GLib allocation macros/header are substituted; no full parser or recorder.
"""
import argparse
from pathlib import Path
from patch_c545d_gio_stream_stat_ci import patch

def once(s,a,b):
    if s.count(a)!=1: raise ValueError("stream_probe_anchor")
    return s.replace(a,b,1)

def build(source):
    s=patch(source)
    s=once(s,'#include "config.h"',"")
    s=once(s,'#include "gwin32file-sync-stream.h"',r'''
#include <objbase.h>
#include <xmllite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
typedef int gboolean;
typedef struct {
  IStream self;
  ULONG ref_count;
  HANDLE file_handle;
  gboolean owns_handle;
  DWORD stgm_mode;
} GWin32FileSyncStream;
#define g_new0(T,N) ((T *)calloc((N),sizeof(T)))
#define g_free free
static unsigned births, deaths, stat_name, stat_noname, stat_other, reads;
''')
    a='  if (get_name)\n    {'
    s=once(s,a,'  if (get_name) ++stat_name;\n  else ++stat_noname;\n'+a)
    a='    default:\n      return STG_E_INVALIDFLAG;'
    s=once(s,a,'    default:\n      ++stat_other;\n      return STG_E_INVALIDFLAG;')
    a='  if (!ReadFile (self->file_handle, output_data, bytes_to_read, &bytes_read, NULL))'
    s=once(s,a,'  ++reads;\n'+a)
    a='  g_free (self);'
    s=once(s,a,'  ++deaths;\n'+a)
    a='  new_stream->owns_handle = owns_handle;'
    s=once(s,a,a+'\n  ++births;')
    return s+r'''
static int run_case(const wchar_t *path, int malformed)
{
  HANDLE h;
  IStream *stream;
  IXmlReader *reader=NULL;
  HRESULT hr;
  XmlNodeType node;
  unsigned nodes=0;
  int ok=0;
  h=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
  if(h==INVALID_HANDLE_VALUE) return 0;
  stream=g_win32_file_sync_stream_new(h,TRUE,STGM_READ|STGM_SHARE_DENY_WRITE,&hr);
  if(!stream) { CloseHandle(h); return 0; }
  hr=CreateXmlReader(&IID_IXmlReader,(void **)&reader,NULL);
  if(FAILED(hr)) goto cleanup;
  hr=IXmlReader_SetInput(reader,(IUnknown *)stream);
  if(FAILED(hr)) goto cleanup;
  while((hr=IXmlReader_Read(reader,&node))==S_OK) {
    if(++nodes>256) goto cleanup;
  }
  ok=nodes>0 && (malformed ? FAILED(hr) : hr==S_FALSE);
cleanup:
  if(reader) IXmlReader_Release(reader);
  IStream_Release(stream);
  return ok;
}
int main(void)
{
  static const char *xml[2]={
    "<?xml version=\"1.0\"?><Package><Applications><Application Id=\"App\"/></Applications></Package>",
    "<?xml version=\"1.0\"?><Package><Applications></Package>"
  };
  wchar_t dir[MAX_PATH],path[MAX_PATH];
  DWORD n,written,len;
  HANDLE h;
  unsigned i,j;
  HRESULT hr=CoInitializeEx(NULL,COINIT_APARTMENTTHREADED);
  if(FAILED(hr)) return 1;
  n=GetTempPathW(MAX_PATH,dir);
  if(!n || n>=MAX_PATH) return 2;
  for(i=0;i<2;i++) {
    unsigned b=births,d=deaths,sn=stat_name,snn=stat_noname,so=stat_other,r=reads;
    if(!GetTempFileNameW(dir,L"c54",0,path)) return 3;
    h=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(h==INVALID_HANDLE_VALUE) return 4;
    len=(DWORD)strlen(xml[i]);
    if(!WriteFile(h,xml[i],len,&written,NULL) || written!=len) { CloseHandle(h); return 5; }
    CloseHandle(h);
    for(j=0;j<64;j++) if(!run_case(path,(int)i)) return 6;
    if(!DeleteFileW(path)) return 7;
    if(births-b!=64 || deaths-d!=64 || reads-r==0) return 8;
    printf("C545D_XML_STREAM_CASE,malformed=%u,cycles=64,birth=%u,death=%u,read=%u,stat_name=%u,stat_noname=%u,stat_other=%u\n",
      i,births-b,deaths-d,reads-r,stat_name-sn,stat_noname-snn,stat_other-so);
  }
  CoUninitialize();
  printf("C545D_XML_STREAM_PASS,cycles=128,birth=%u,death=%u,stat_name=%u,stat_noname=%u,stat_other=%u,full_parser_runtime=0\n",
    births,deaths,stat_name,stat_noname,stat_other);
  return 0;
}
'''

def main():
    p=argparse.ArgumentParser()
    p.add_argument("source",type=Path)
    p.add_argument("output",type=Path)
    a=p.parse_args()
    if a.source.name!="gwin32file-sync-stream.c" or a.source.parent.name!="gio": raise ValueError("source_name")
    a.output.write_text(build(a.source.read_text(encoding="utf-8")),encoding="utf-8")
    print("C545D_XML_STREAM_SOURCE_PASS,stat_guard=1,real_xmllite=1,glib_allocator_stub=1")
if __name__=="__main__": main()
