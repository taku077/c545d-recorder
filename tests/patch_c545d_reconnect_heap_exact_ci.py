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
source, target = map(Path, sys.argv[1:3])
if source.resolve() == target.resolve() or target.exists():
    raise SystemExit("refuse overwrite")
text = source.read_text(encoding="utf-8")
for old, new in PAIRS:
    if text.count(old) != 1:
        raise SystemExit("exact source anchor mismatch")
    text = text.replace(old, new, 1)
target.write_text(text, encoding="utf-8")
print("C545D_HEAP_EXACT_OVERLAY,anchors=3,source_unchanged=1")
