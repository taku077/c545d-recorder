#!/usr/bin/env python3
"""Disposable post-settle LFH reclaimability challenge, not a production fix.

Use a sham wait and one documented HeapOptimizeResources call only AFTER
the ordinary 256-cycle and cleanup measurements. No working-set trim,
forced handle closure, or subsequent GIO work. Snapshot is non-atomic.
"""
import argparse
import re
from pathlib import Path

MAIN = "int main(int argc, char **argv)\n{"
CALL = '    c545d_stage("main_done",cycle_count);'
HELPER = r'''
static int c545d_reclaim_snapshot(int index)
{
    HANDLE heaps[4096], primary=GetProcessHeap();
    DWORD n=GetProcessHeaps(0,NULL), i, j, primary_count=0, compatibility=0;
    SIZE_T returned=0;
    unsigned long long allocated=0, committed=0, reserved=0;
    PROCESS_MEMORY_COUNTERS_EX memory;
    DWORD handles;
    HMODULE k=GetModuleHandleW(L"kernel32.dll");
    C545DHeapSummaryFn summary=k ? (C545DHeapSummaryFn)GetProcAddress(k,"HeapSummary") : NULL;
    if(!summary || !primary || !n || n>4096 || GetProcessHeaps(n,heaps)!=n) return 0;
    for(i=0;i<n;i++){
        C545DHeapSummary h={0};
        for(j=0;j<i;j++) if(heaps[j]==heaps[i]) return 0;
        if(heaps[i]==primary) primary_count++;
        h.cb=sizeof(h);
        if(!summary(heaps[i],0,&h) || h.allocated>h.committed || h.committed>h.reserved) return 0;
        allocated+=h.allocated; committed+=h.committed; reserved+=h.reserved;
    }
    if(primary_count!=1 || GetProcessHeaps(0,NULL)!=n) return 0;
    if(!HeapQueryInformation(primary,HeapCompatibilityInformation,&compatibility,sizeof(compatibility),&returned)) return 0;
    ZeroMemory(&memory,sizeof(memory)); memory.cb=sizeof(memory);
    if(!GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS *)&memory,sizeof(memory)) ||
       !GetProcessHandleCount(GetCurrentProcess(),&handles)) return 0;
    printf("C545D_RECLAIM_POINT,index=%d,private=%llu,allocated=%llu,committed=%llu,reserved=%llu,heaps=%lu,handles=%lu,heap_mode=%lu\n",
           index,(unsigned long long)memory.PrivateUsage,allocated,committed,reserved,
           (unsigned long)n,(unsigned long)handles,(unsigned long)compatibility);
    fflush(stdout);
    return 1;
}
static int c545d_reclaim_challenge(void)
{
    HEAP_OPTIMIZE_RESOURCES_INFORMATION info={0};
    wchar_t ci[16];
    if(GetEnvironmentVariableW(L"GITHUB_ACTIONS",ci,16)!=4 || wcscmp(ci,L"true")!=0) return 0;
    info.Version=HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION;
    if(!c545d_reclaim_snapshot(0)) return 0;
    Sleep(1000);
    if(!c545d_reclaim_snapshot(1)) return 0;
    if(!HeapSetInformation(NULL,HeapOptimizeResources,&info,sizeof(info))){
        printf("C545D_RECLAIM_API,ok=0,error=%lu\n",(unsigned long)GetLastError());
        fflush(stdout); return 0;
    }
    puts("C545D_RECLAIM_API,ok=1,error=0"); fflush(stdout);
    if(!c545d_reclaim_snapshot(2)) return 0;
    Sleep(1000);
    return c545d_reclaim_snapshot(3);
}
'''

POINT=re.compile(r"C545D_RECLAIM_POINT,index=(\d+),private=(\d+),allocated=(\d+),committed=(\d+),reserved=(\d+),heaps=(\d+),handles=(\d+),heap_mode=(\d+)")
API="C545D_RECLAIM_API,ok=1,error=0"
NAMES=("private","allocated","committed","reserved","heaps","handles","heap_mode")

def need(ok,reason):
    if not ok: raise ValueError(reason)

def patch(s):
    need(s.count(MAIN)==1 and s.count(CALL)==1 and "c545d_reclaim_challenge" not in s,"anchor")
    need("C545DHeapSummaryFn" in s and s.index(MAIN)<s.index(CALL),"dependency")
    return s.replace(MAIN,HELPER+"\n"+MAIN,1).replace(CALL,"    if (!c545d_reclaim_challenge()) return 41;\n"+CALL,1)

def audit(raw):
    points=[]
    api=0
    for line in raw.splitlines():
        if line.startswith("C545D_RECLAIM_POINT,"):
            m=POINT.fullmatch(line)
            need(m is not None,"format")
            i,*v=map(int,m.groups())
            need(i==len(points) and i<4 and api==int(i>=2),"order")
            need(v[1]<=v[2]<=v[3] and 0<v[4]<=4096 and v[5]>0 and v[6] in (0,1,2),"range")
            points.append(v)
        elif line.startswith("C545D_RECLAIM_API,"):
            need(line==API and len(points)==2 and not api,"api")
            api=1
    need(len(points)==4 and api==1,"coverage")
    for i,v in enumerate(points):
        yield f"C545D_RECLAIM_POINT,index={i},"+",".join(f"{k}={x}" for k,x in zip(NAMES,v))
    yield API
    for a,b in ((0,1),(1,2),(2,3),(1,3)):
        yield f"C545D_RECLAIM_WINDOW,start={a},end={b},"+",".join(f"{k}_delta={y-x}" for k,x,y in zip(NAMES,points[a],points[b]))
    yield "C545D_RECLAIM_AUDIT_PASS,points=4,api_calls=1,atomic_snapshot=0,ownership_proven=0,production_trim=0"

def selftest():
    rows=[]
    for i,v in enumerate((2000,2000,1000,1000)):
        if i==2: rows.append(API)
        rows.append(f"C545D_RECLAIM_POINT,index={i},private={v},allocated=100,committed={v},reserved=4000,heaps=2,handles=20,heap_mode=2")
    raw="\n".join(rows)
    need(len(list(audit(raw)))==10,"rows")
    for bad in (raw.replace("index=2","index=1"),raw.replace(API,""),raw.replace("allocated=100","allocated=5000",1),raw.replace(API,"C545D_RECLAIM_API,ok=0,error=1")):
        try: list(audit(bad))
        except ValueError: continue
        raise ValueError("negative_accepted")
    print("C545D_RECLAIM_SELFTEST_PASS,positive=1,negative=4")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--patch",type=Path)
    p.add_argument("--input",type=Path)
    a=p.parse_args()
    if a.selftest: selftest()
    elif a.patch:
        need(a.patch.name=="c545d_gio_preinit_probe.c","disposable")
        raw=a.patch.read_bytes()
        nl="\r\n" if b"\r\n" in raw else "\n"
        a.patch.write_bytes(patch(raw.decode("utf-8").replace("\r\n","\n")).replace("\n",nl).encode("utf-8"))
        print("C545D_RECLAIM_PATCH_PASS,post_settle_only=1,production_trim=0")
    elif a.input:
        need(a.input.stat().st_size<=1_000_000,"size")
        for line in audit(a.input.read_text(encoding="utf-8-sig")): print(line)
    else: p.error("mode required")
if __name__=="__main__": main()
