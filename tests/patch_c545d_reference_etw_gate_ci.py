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
p.write_text(s,encoding="utf-8")
print("C545D_REFERENCE_ETW_GATE_OVERLAY,anchors=3,production_changed=0")
