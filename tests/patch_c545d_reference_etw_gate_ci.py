"""CI-only trace handshake after exact heap overlay."""
import sys
from pathlib import Path
p=Path(sys.argv[1])
if p.name!="c545d_reference_rtsp_heap_exact_generated.c":
    raise SystemExit("wrong disposable source")
s=p.read_text(encoding="utf-8")
for a,b in [
  [
    "int main(void){",
    "static gboolean etw_gate(const gchar *ready,const gchar *go){\n  if(!ready||!go||g_file_test(ready,G_FILE_TEST_EXISTS)||g_file_test(go,G_FILE_TEST_EXISTS))return FALSE;\n  if(!g_file_set_contents(ready,\"CI_OWNED\",8,NULL))return FALSE;\n  for(unsigned i=0;i<1200;i++){\n    if(g_file_test(go,G_FILE_TEST_IS_REGULAR))return TRUE;\n    Sleep(100);\n  }\n  return FALSE;\n}\nint main(void){"
  ],
  [
    "  gst_init(NULL,NULL);if(!sr_selftest()",
    "  if(!etw_gate(g_getenv(\"C545D_ETW_PRE\"),g_getenv(\"C545D_ETW_GO\")))return 3;\n  gst_init(NULL,NULL);if(!sr_selftest()"
  ],
  [
    "      guint64 begin=gst_util_get_timestamp();\n      while(!g_file_test(ready",
    "      if(i==5&&!etw_gate(g_getenv(\"C545D_ETW_POST\"),g_getenv(\"C545D_ETW_ACK\"))){g_free(ready);return 3;}\n      guint64 begin=gst_util_get_timestamp();\n      while(!g_file_test(ready"
  ]
]:
    if s.count(a)!=1:
        raise SystemExit("ETW gate anchor mismatch")
    s=s.replace(a,b,1)
for a,b in [
  [
    "static gboolean heap_snapshot(guint64 generation,const gchar *phase){",
    "/* Private CI address sets: write after unlocking, never print pointers. */\nstatic guint64 private_addresses[4096];\nstatic gboolean write_private_ids(guint64 generation,HANDLE heap,guint64 count){\n  wchar_t root[32768],path[32768];\n  DWORD n=GetEnvironmentVariableW(L\"C545D_ETW_PRIVATE\",root,G_N_ELEMENTS(root));\n  if(!n||n>=G_N_ELEMENTS(root)||count>G_N_ELEMENTS(private_addresses))return FALSE;\n  if(swprintf_s(path,G_N_ELEMENTS(path),L\"%ls\\\\ids-%llu.bin\",root,(unsigned long long)generation)<0)return FALSE;\n  HANDLE f=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);\n  if(f==INVALID_HANDLE_VALUE)return FALSE;\n  guint64 header[3]={generation,(guint64)(guintptr)heap,count};\n  DWORD written=0,bytes=(DWORD)(count*sizeof(guint64));\n  gboolean ok=WriteFile(f,header,sizeof(header),&written,NULL)&&written==sizeof(header);\n  if(ok)ok=WriteFile(f,private_addresses,bytes,&written,NULL)&&written==bytes;\n  return CloseHandle(f)&&ok;\n}\nstatic gboolean heap_snapshot(guint64 generation,const gchar *phase){"
  ],
  [
    "  guint64 exact[192]={0};",
    "  guint64 exact[192]={0};\n  gboolean private_ids=generation<=5&&!g_strcmp0(phase,\"settle_2s\");\n  HANDLE def=GetProcessHeap();guint64 id_count=0;"
  ],
  [
    "        if(size>=65&&size<=256)exact[size-65]++;",
    "        if(size>=65&&size<=256)exact[size-65]++;\n        if(private_ids&&heaps[i]==def&&size==256){\n          if(id_count>=G_N_ELEMENTS(private_addresses)){errors++;break;}\n          private_addresses[id_count++]=(guint64)(guintptr)e.lpData;\n        }"
  ],
  [
    "  printf(\"C545D_HEAP_SNAPSHOT,",
    "  if(private_ids&&(!def||!write_private_ids(generation,def,id_count)))return FALSE;\n  printf(\"C545D_HEAP_SNAPSHOT,"
  ]
]:
    if s.count(a)!=1:
        raise SystemExit("private identity anchor mismatch")
    s=s.replace(a,b,1)
p.write_text(s,encoding="utf-8")
print("C545D_REFERENCE_ETW_GATE_OVERLAY,anchors=7,production_changed=0")
