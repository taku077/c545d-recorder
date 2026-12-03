"""Read-only static ABI preflight for frozen dual GLib/GIO on stock 1.28.9.
No DLL loading, no copy to SDK, no installation or host approval."""
import argparse
from collections import Counter
import json
from pathlib import Path
import pefile
from analyze_c545d_gio_sdk_imports import sha

CORE = ("glib-2.0-0.dll", "gio-2.0-0.dll")
BRIDGE = "c545d_dedicated_watch.dll"
DIR = pefile.DIRECTORY_ENTRY
AMD64 = pefile.MACHINE_TYPE["IMAGE_FILE_MACHINE_AMD64"]

def read_pe(path):
    pe = pefile.PE(str(path), fast_load=True)
    try:
        if pe.FILE_HEADER.Machine != AMD64:
            raise ValueError("non x64 PE: " + path.name)
        pe.parse_data_directories(directories=[DIR[k] for k in (
            "IMAGE_DIRECTORY_ENTRY_EXPORT", "IMAGE_DIRECTORY_ENTRY_IMPORT",
            "IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT")])
        names, ords, imports = {}, {}, []
        for sym in getattr(getattr(pe, "DIRECTORY_ENTRY_EXPORT", None), "symbols", ()):
            item = (sym.name, sym.forwarder)
            ordinal = int(sym.ordinal)
            if ordinal in ords or (sym.name is not None and sym.name in names):
                raise ValueError("ambiguous export: " + path.name)
            ords[ordinal] = item
            if sym.name is not None:
                names[sym.name] = sym.forwarder
        for kind in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT"):
            for dll in getattr(pe, kind, ()):
                target = dll.dll.decode("ascii").lower()
                for i in dll.imports:
                    imports.append((target, i.name, i.ordinal))
        return names, ords, imports
    finally:
        pe.close()

def mismatch(name, ordinal, ref, candidate):
    rn, ro, _ = ref
    cn, co, _ = candidate
    if name is not None:
        return name not in rn or name not in cn or rn[name] != cn[name]
    return ordinal not in ro or ordinal not in co or ro[ordinal] != co[ordinal]

def selftest():
    ref = ({b"a":None,b"b":b"X.b"},{1:(b"a",None),2:(b"b",b"X.b")},[])
    good = ({b"a":None,b"b":b"X.b"},{3:(b"a",None),2:(b"b",b"X.b")},[])
    assert not mismatch(b"a",None,ref,good)
    assert not mismatch(b"b",None,ref,good)
    assert not mismatch(None,2,ref,good)
    assert mismatch(None,1,ref,good)
    assert mismatch(b"c",None,ref,good)
    assert mismatch(None,3,ref,good)
    bad = ({b"a":b"Y.a"},{1:(b"a",b"Y.a")},[])
    assert mismatch(b"a",None,ref,bad)
    assert mismatch(None,1,ref,bad)
    print("C545D_DUAL_ABI_SELFTEST_PASS,checks=8")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--sdk", type=Path, required=True)
    p.add_argument("--frozen", type=Path, required=True)
    p.add_argument("--inventory", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    a=p.parse_args()
    selftest()
    inv=json.loads(a.inventory.read_text(encoding="utf-8"))["versions"]["1.28.9"]["dlls"]
    bin_dir=a.sdk/"bin"
    plugins=a.sdk/"lib"/"gstreamer-1.0"
    files=sorted(bin_dir.glob("*.dll"))
    want={x["name"]:x["sha256"].lower() for x in inv}
    if len(want)!=146 or {x.name for x in files}!=set(want):
        raise ValueError("stock bin inventory mismatch")
    if any(sha(x)!=want[x.name] for x in files):
        raise ValueError("stock bin hash mismatch")
    m=json.loads((a.frozen/"INTEGRATION_INPUT_IDENTITY.json").read_text(encoding="utf-8-sig"))
    if m["scope"]!="integration_input_ci_only" or set(m["files"])!=set(CORE+(BRIDGE,)):
        raise ValueError("frozen manifest scope")
    for n in CORE+(BRIDGE,):
        if sha(a.frozen/n)!=m["files"][n].lower():
            raise ValueError("frozen DLL digest")
    ref={n:read_pe(bin_dir/n) for n in CORE}
    candidate={n:read_pe(a.frozen/n) for n in CORE+(BRIDGE,)}
    errors=[]
    counts=Counter()
    for n in CORE:
        rn,ro,ri=ref[n]
        cn,co,ci=candidate[n]
        missing=set(rn)-set(cn)
        extra=set(cn)-set(rn)
        changed=sum(rn[k]!=cn[k] for k in set(rn)&set(cn))
        new_deps={i[0] for i in ci}-{i[0] for i in ri}
        counts[n+"_stock_exports"]=len(rn)
        counts[n+"_candidate_exports"]=len(cn)
        counts[n+"_missing_exports"]=len(missing)
        counts[n+"_extra_exports"]=len(extra)
        counts[n+"_forwarder_changes"]=changed
        counts[n+"_new_dependency_names"]=len(new_deps)
        if missing or extra or changed or new_deps:
            errors.append(n+":export_or_direct_dependency_review")
    # All SDK bin DLLs, plugin DLLs, and gst executables, plus scanner.
    modules=files+sorted(plugins.glob("*.dll"))+sorted(bin_dir.glob("gst-*.exe"))
    modules.append(a.sdk/"libexec"/"gstreamer-1.0"/"gst-plugin-scanner.exe")
    if len(modules)<146 or not plugins.is_dir():
        raise ValueError("incomplete module inventory")
    for path in modules+[a.frozen/n for n in CORE+(BRIDGE,)]:
        _,_,imports=read_pe(path)
        counts["modules_scanned"]+=1
        for target,name,ordinal in imports:
            if target not in CORE:
                continue
            counts[target+"_imports"]+=1
            if mismatch(name,ordinal,ref[target],candidate[target]):
                counts[target+"_unresolved_or_changed"]+=1
                errors.append(path.name+":"+target+":"+(name.decode("ascii",errors="replace") if name is not None else str(ordinal)))
    # Compare candidate's imports into every bundled dependency, not merely
    # names of direct dependency DLLs. OS/CRT/API-set names outside SDK are
    # explicitly not validated by this preflight.
    dep_cache={}
    for n,(_,_,imports) in candidate.items():
        for target,name,ordinal in imports:
            if target in CORE:
                continue
            if target not in want:
                counts["non_sdk_imports_not_checked"]+=1
                continue
            if target not in dep_cache:
                dep_cache[target]=read_pe(bin_dir/target)
            dn,do,_=dep_cache[target]
            counts["sdk_dependency_imports_checked"]+=1
            if (name is not None and name not in dn) or (name is None and ordinal not in do):
                errors.append(n+":"+target+":missing_symbol")
                counts["sdk_dependency_missing"]+=1
    if not all(counts[n+"_imports"]>0 for n in CORE):
        errors.append("no_core_import_evidence")
    result=dict(schema=1,scope="read_only_static_preflight",counts=dict(counts),
                errors=sorted(set(errors)),static_pass=not errors,
                runtime_tested=False,windows10_tapo_tested=False,release_approved=False)
    a.output.write_text(json.dumps(result,indent=2,sort_keys=True)+"\n",encoding="utf-8")
    print("C545D_DUAL_ABI_REPORT,"+json.dumps(result,sort_keys=True))
    if errors:
        raise SystemExit(1)

if __name__=="__main__":
    main()
