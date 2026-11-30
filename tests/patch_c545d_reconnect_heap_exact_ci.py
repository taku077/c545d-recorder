"""CI-only copied bridge overlay: exact cbData counts, no addresses or extra heap walks."""
import sys
from pathlib import Path

PAIRS = [
    [
        "  guint64 bins[6]={0},bin_bytes[6]={0};",
        "  guint64 bins[6]={0},bin_bytes[6]={0};\n  guint64 exact[192]={0};"
    ],
    [
        "        busy+=size;blocks++;overhead+=e.cbOverhead;bins[k]++;bin_bytes[k]+=size;",
        "        busy+=size;blocks++;overhead+=e.cbOverhead;bins[k]++;bin_bytes[k]+=size;\n        if(size>=65&&size<=256)exact[size-65]++;"
    ],
    [
        "  return !errors&&stable&&!vm_errors;",
        "  for(guint k=0;k<192;k++)printf(\"C545D_HEAP_EXACT,generation=%llu,phase=%s,size=%u,blocks=%llu\\n\",\n    (unsigned long long)generation,phase,k+65,(unsigned long long)exact[k]);\n  return !errors&&stable&&!vm_errors;"
    ]
]
PAIRS += [
    [
        "static gboolean resource_sample(guint64 generation,const gchar *phase){",
        "/* CI only: separate bounded 256B census at teardown checkpoints.\n * No pointers or heap contents logged. Do not allocate or print under lock.\n * Cross-heap observations are sequential, not atomic. */\nstatic gboolean heap256_phase(guint64 generation,const gchar *phase){\n#ifdef _WIN32\n  HANDLE heaps[256],after[256],def=GetProcessHeap();\n  DWORD n=GetProcessHeaps(G_N_ELEMENTS(heaps),heaps),errors=0;\n  guint64 entries=0,primary=0,other=0;\n  guint64 begin=gst_util_get_timestamp();\n  if(!n||n>G_N_ELEMENTS(heaps)||!def)return FALSE;\n  gboolean default_seen=FALSE;\n  for(DWORD i=0;i<n;i++){\n    if(heaps[i]==def)default_seen=TRUE;\n    PROCESS_HEAP_ENTRY e={0};\n    if(!HeapLock(heaps[i])){errors++;continue;}\n    for(;;){\n      if(!HeapWalk(heaps[i],&e)){if(GetLastError()!=ERROR_NO_MORE_ITEMS)errors++;break;}\n      if(++entries>2000000){errors++;break;}\n      if((e.wFlags&PROCESS_HEAP_ENTRY_BUSY)&&e.cbData==256){\n        if(heaps[i]==def)primary++;else other++;\n      }\n    }\n    if(!HeapUnlock(heaps[i]))errors++;\n    if(entries>2000000)break;\n  }\n  DWORD n2=GetProcessHeaps(G_N_ELEMENTS(after),after);\n  gboolean stable=n2==n;\n  if(stable)for(DWORD i=0;i<n;i++){\n    gboolean found=FALSE;\n    for(DWORD j=0;j<n2;j++)if(heaps[i]==after[j])found=TRUE;\n    if(!found)stable=FALSE;\n  }\n  gboolean valid=!errors&&stable&&default_seen;\n  printf(\"C545D_HEAP256_PHASE,generation=%llu,phase=%s,valid=%d,default_blocks=%llu,other_blocks=%llu,elapsed_ns=%llu\\n\",\n    (unsigned long long)generation,phase,valid,(unsigned long long)primary,(unsigned long long)other,\n    (unsigned long long)(gst_util_get_timestamp()-begin));\n  return valid;\n#else\n  (void)generation;(void)phase;return FALSE;\n#endif\n}\nstatic gboolean resource_sample(guint64 generation,const gchar *phase){"
    ],
    [
        "    gboolean valid=TRUE,eos=FALSE;\n    if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)valid=FALSE;",
        "    gboolean valid=TRUE,eos=FALSE;\n    if(!heap256_phase(generation,\"fault_entry\"))life_valid=FALSE;\n    if(gst_element_set_state(in,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)valid=FALSE;\n    if(!heap256_phase(generation,\"input_null\"))life_valid=FALSE;"
    ],
    [
        "    if(gst_element_set_state(out,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)valid=FALSE;\n    if(valid)partial_ok=mp4_roundtrip(mp4_path,census,FALSE,TRUE);",
        "    if(gst_element_set_state(out,GST_STATE_NULL)==GST_STATE_CHANGE_FAILURE)valid=FALSE;\n    if(!heap256_phase(generation,\"output_null\"))life_valid=FALSE;\n    if(valid)partial_ok=mp4_roundtrip(mp4_path,census,FALSE,TRUE);\n    if(!heap256_phase(generation,\"after_decode\"))life_valid=FALSE;"
    ],
    [
        "  g_mutex_clear(&sr.lock);\n  if(lifecycle){",
        "  g_mutex_clear(&sr.lock);\n  if(expect_fault&&mp4_path&&armed&&active&&!draining&&failed_stage==5)\n    if(!heap256_phase(generation,\"after_unref\"))life_valid=FALSE;\n  if(lifecycle){"
    ]
]
PAIRS += [
    [
        "  if(!choose_continuous(prev,&group,row.lo,row.hi,&selected))return RES_CONTINUITY;",
        "  if(!choose_continuous(prev,&group,row.lo,row.hi,&selected)){\n    /* Numeric predicates only: never export absolute clocks or identifiers.\n     * Do not change the original rejection or timestamp selection policy. */\n    guint64 expected=0;\n    WireSR prior={prev->ssrc,prev->stamp,prev->ref,0};\n    gboolean predicted=prev->valid&&sr_predict(&prior,group.stamp,&expected);\n    guint64 low_error=predicted?rt_distance(row.lo,expected):0;\n    guint64 high_error=predicted?rt_distance(row.hi,expected):0;\n    printf(\"C545D_RTSP_CONTINUITY_EVIDENCE,prev_valid=%d,ssrc_match=%d,rtp_step=%u,span_ns=%llu,predicted=%d,low_error_ns=%llu,high_error_ns=%llu\\n\",\n      prev->valid,prev->ssrc==group.ssrc,group.stamp-prev->stamp,\n      (unsigned long long)(row.hi-row.lo),predicted,(unsigned long long)low_error,(unsigned long long)high_error);\n    fflush(stdout);\n    return RES_CONTINUITY;\n  }"
    ]
]
PAIRS += [
    [
        "  guint64 exact[192]={0};",
        "  guint64 exact[192]={0};\n  LARGE_INTEGER q0,q1,qfreq;\n  if(!QueryPerformanceFrequency(&qfreq)||qfreq.QuadPart<=0||!QueryPerformanceCounter(&q0))return FALSE;"
    ],
    [
        "  printf(\"C545D_HEAP_SNAPSHOT,",
        "  if(!QueryPerformanceCounter(&q1)||q1.QuadPart<q0.QuadPart)return FALSE;\n  printf(\"C545D_HEAP_QPC,generation=%llu,phase=%s,begin=%llu,end=%llu,freq=%llu\\n\",\n    (unsigned long long)generation,phase,(unsigned long long)q0.QuadPart,(unsigned long long)q1.QuadPart,(unsigned long long)qfreq.QuadPart);\n  printf(\"C545D_HEAP_SNAPSHOT,"
    ],
    [
        "  guint64 entries=0,primary=0,other=0;",
        "  guint64 entries=0,primary=0,other=0;\n  LARGE_INTEGER q0,q1,qfreq;\n  if(!QueryPerformanceFrequency(&qfreq)||qfreq.QuadPart<=0||!QueryPerformanceCounter(&q0))return FALSE;"
    ],
    [
        "  printf(\"C545D_HEAP256_PHASE,",
        "  if(!QueryPerformanceCounter(&q1)||q1.QuadPart<q0.QuadPart)return FALSE;\n  printf(\"C545D_HEAP_QPC,generation=%llu,phase=%s,begin=%llu,end=%llu,freq=%llu\\n\",\n    (unsigned long long)generation,phase,(unsigned long long)q0.QuadPart,(unsigned long long)q1.QuadPart,(unsigned long long)qfreq.QuadPart);\n  printf(\"C545D_HEAP256_PHASE,"
    ],
    [
        "static ResolveResult resolve_conflict(",
        "static gboolean continuity_live_scope=FALSE;\nstatic ResolveResult resolve_conflict("
    ],
    [
        "C545D_RTSP_CONTINUITY_EVIDENCE,prev_valid=%d",
        "C545D_RTSP_CONTINUITY_EVIDENCE,live=%d,prev_valid=%d"
    ],
    [
        "      prev->valid,prev->ssrc==group.ssrc,group.stamp-prev->stamp,",
        "      continuity_live_scope,prev->valid,prev->ssrc==group.ssrc,group.stamp-prev->stamp,"
    ],
    [
        "  if(!tracer_positive_control())return 3;",
        "  if(!tracer_positive_control())return 3;\n  continuity_live_scope=TRUE;"
    ]
]
source, target = map(Path, sys.argv[1:3])
if source.resolve() == target.resolve() or target.exists():
    raise SystemExit("refuse overwrite")
text = source.read_text(encoding="utf-8")
for old, new in PAIRS:
    if text.count(old) != 1:
        raise SystemExit("exact source anchor mismatch")
    text = text.replace(old, new, 1)
target.write_text(text, encoding="utf-8")
print("C545D_HEAP_EXACT_OVERLAY,anchors=16,source_unchanged=1")
