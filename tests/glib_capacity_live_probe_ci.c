/* Standalone synthetic probe; no GIO, camera or private struct casts. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef void *(*NewHash)(void *,void *);
typedef int (*HashAdd)(void *,void *);
typedef int (*HashInsert)(void *,void *,void *);
typedef unsigned (*HashSize)(void *);
typedef void (*OneVoid)(void *);
typedef void *(*NewArray)(unsigned,void *,int);
typedef void (*ArrayAdd)(void *,void *);
typedef void (*ArrayResize)(void *,int);
typedef int (*ArrayTerm)(void *);
#define LOAD(var,name) do { FARPROC p=GetProcAddress(dll,name); if(!p || sizeof(p)!=sizeof(var)) return 3; memcpy(&var,&p,sizeof(var)); } while(0)
static void begin(unsigned n) {printf("C545D_CAP_LIVE_BEGIN,index=%u\n",n);fflush(stdout);}
static void end(unsigned n) {printf("C545D_CAP_LIVE_END,index=%u\n",n);fflush(stdout);}
int wmain(int argc,wchar_t **argv)
{
  HMODULE dll;
  wchar_t actual[32768],expected[32768];
  DWORD n,m;
  NewHash new_hash;
  HashAdd add_hash;
  HashInsert insert_hash;
  HashSize size_hash;
  OneVoid clear_hash,unref_hash,unref_array;
  NewArray new_array;
  ArrayAdd add_array;
  ArrayResize resize_array;
  ArrayTerm term_array;
  void *h,*a;
  unsigned i;
  static int keys[512],values[512];
  if(argc!=2) return 1;
  n=GetFullPathNameW(argv[1],32768,expected,NULL);
  if(!n || n>=32768) return 2;
  dll=LoadLibraryExW(expected,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
  if(!dll) return 2;
  m=GetModuleFileNameW(dll,actual,32768);
  if(!m || m>=32768 || _wcsicmp(expected,actual)!=0) return 2;
  LOAD(new_hash,"g_hash_table_new");
  LOAD(add_hash,"g_hash_table_add");
  LOAD(insert_hash,"g_hash_table_insert");
  LOAD(size_hash,"g_hash_table_size");
  LOAD(clear_hash,"g_hash_table_remove_all");
  LOAD(unref_hash,"g_hash_table_unref");
  LOAD(new_array,"g_ptr_array_new_null_terminated");
  LOAD(add_array,"g_ptr_array_add");
  LOAD(resize_array,"g_ptr_array_set_size");
  LOAD(term_array,"g_ptr_array_is_null_terminated");
  LOAD(unref_array,"g_ptr_array_unref");
  h=new_hash(NULL,NULL);
  if(!h) return 4;
  begin(0); if(size_hash(h)!=0) return 5; end(0);
  for(i=1;i<=256;i++) if(!add_hash(h,(void *)(uintptr_t)i)) return 6;
  begin(1); if(size_hash(h)!=256) return 7; end(1);
  for(i=1;i<=256;i++) if(insert_hash(h,(void *)(uintptr_t)i,&values[i])) return 8;
  begin(2); if(size_hash(h)!=256) return 9; end(2);
  for(i=0;i<256;i++) if(!insert_hash(h,&keys[i],&values[i])) return 10;
  begin(3); if(size_hash(h)!=512) return 11; end(3);
  clear_hash(h);
  begin(4); if(size_hash(h)!=0) return 12; end(4);
  unref_hash(h);
  a=new_array(0,NULL,1);
  if(!a) return 13;
  begin(5); if(!term_array(a)) return 14; end(5);
  for(i=0;i<256;i++) add_array(a,&keys[i]);
  begin(6); if(!term_array(a)) return 15; end(6);
  resize_array(a,1);
  begin(7); if(!term_array(a)) return 16; end(7);
  unref_array(a);
  puts("C545D_CAP_LIVE_PROBE_PASS,hash_points=5,ptr_points=3,exact_module=1,private_casts=0");
  return 0;
}
