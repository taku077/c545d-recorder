#!/usr/bin/env python3
"""Disposable 256-cycle child with same public graph and sparse HeapSummary."""
import argparse
from pathlib import Path
from patch_c545d_native_path_integration_ci import child
from audit_c545d_gio_256_commit_ci import REPLACEMENT
def patch(s):
    s=child(s)
    if s.count("cycle_count == 16")!=3:raise ValueError("checkpoint anchor")
    s=s.replace("cycle_count == 16","cycle_count == 256")
    a="static void report_heaps(const char *label, int cycle)"
    b="static void report_types(const char *label, int cycle)"
    if s.count(a)!=1 or s.count(b)!=1 or s.index(a)>=s.index(b):raise ValueError("heap anchor")
    return s[:s.index(a)]+REPLACEMENT+"\n"+s[s.index(b):]
def main():
    p=argparse.ArgumentParser();p.add_argument("source",type=Path);a=p.parse_args()
    if a.source.name!="c545d_gio_preinit_probe.c":p.error("disposable child only")
    raw=a.source.read_bytes();nl="\r\n" if b"\r\n" in raw else "\n"
    s=raw.decode("utf-8").replace("\r\n","\n");out=patch(s)
    try:patch(out)
    except ValueError:pass
    else:raise ValueError("duplicate")
    a.source.write_bytes(out.replace("\n",nl).encode("utf-8"))
    print("C545D_ROUTE256_CHILD_PASS,cycles=256,heap_points=11,heapwalk=0,release_HOLD=1")
if __name__=="__main__":main()
