#!/usr/bin/env python3
"""CI-only parser ownership census; owned non-null outputs, not COM global refs.
No pointer values, strings, allocations, new references or changes to return values.
Apply after the pinned Combo parser overlays, including the DisplayName frame.
"""
import argparse
import re
from pathlib import Path

ENTRY = "gboolean\ng_win32_package_parser_enum_packages"
END = "\n}\n\nstatic gboolean\nparse_manifest_file"
SLOTS = (
    ("ii_pm", "LoadedRoActivateInstance", "IInspectable_Release"),
    ("pm", "IInspectable_QueryInterface", "IPackageManager_Release"),
    ("packages_iterable", "IPackageManager_FindPackagesByUserSecurityId", "IIterable_Release"),
    ("packages_iterator", "IIterable_First", "IIterator_Release"),
    ("item", "IIterator_get_Current", "IUnknown_Release"),
    ("ipackage", "IUnknown_QueryInterface", "IPackage_Release"),
    ("ipackage2", "IUnknown_QueryInterface", "IPackage2_Release"),
    ("ipackageid", "IPackage_get_Id", "IPackageId_Release"),
    ("package_install_location", "IPackage_get_InstalledLocation", "IUnknown_Release"),
    ("storage_item", "IUnknown_QueryInterface", "IStorageItem_Release"),
    ("full_name", "IPackageId_get_FullName", "LoadedWindowsDeleteString"),
    ("name", "IPackageId_get_Name", "LoadedWindowsDeleteString"),
    ("display_name", "c545d_ci_displayname_getter_scope", "LoadedWindowsDeleteString"),
    ("package_family", "IPackageId_get_FamilyName", "LoadedWindowsDeleteString"),
    ("path", "IStorageItem_get_Path", "LoadedWindowsDeleteString"),
)
def one(s, old, new):
    if s.count(old) != 1:
        raise ValueError("anchor count: " + old[:80])
    return s.replace(old, new, 1)

def sub_one(s, pattern, callback, label):
    result, n = re.subn(pattern, callback, s, flags=re.M)
    if n != 1:
        raise ValueError(f"{label}: {n} anchors")
    return result

def patch(s):
    if "C545D_PARSER_OWNERSHIP" in s or s.count(ENTRY) != 1:
        raise ValueError("duplicate or missing entry")
    start = s.index(ENTRY)
    stop = s.index(END, start)
    body = s[start:stop]
    body = one(body, "  HRESULT hr;",
        "  HRESULT hr;\n"
        "  guint64 c545d_own_acq[15] = { 0 };\n"
        "  guint64 c545d_own_rel[15] = { 0 };\n"
        "  guint64 c545d_own_failed_output[15] = { 0 };")
    for i, (slot, api, release) in enumerate(SLOTS):
        pattern = (r"^([ ]*)hr = " + re.escape(api) +
                   r" \([^\n;]*&" + re.escape(slot) + r"\);$")
        def acquired(m):
            indent = m[1]
            return (m[0] + "\n" + indent + f"if ({slot} != NULL)\n"
                    + indent + "  {\n" + indent + "    if (SUCCEEDED (hr))\n"
                    + indent + f"      c545d_own_acq[{i}]++;\n"
                    + indent + "    else\n"
                    + indent + f"      c545d_own_failed_output[{i}]++;\n"
                    + indent + "  }")
        body = sub_one(body, pattern, acquired, "acquire " + slot)
        # Only the final cleanup site has an if(slot) guard with the exact indentation.
        pattern = (r"^([ ]*)if \(" + re.escape(slot) + r"\)\n"
                   r"\1  ((?:\(void\) )?" + re.escape(release) +
                   r" \(" + re.escape(slot) + r"\);)$")
        def released(m):
            indent = m[1]
            return (indent + f"if ({slot})\n" + indent + "  {\n"
                    + indent + "    " + m[2] + "\n"
                    + indent + f"    c545d_own_rel[{i}]++;\n"
                    + indent + "  }")
        body = sub_one(body, pattern, released, "release " + slot)
    # Diagnostic discard also releases DisplayName before the final cleanup.
    anchor = """#ifndef G_WINAPI_ONLY_APP
          LoadedWindowsDeleteString (display_name);
#else
          WindowsDeleteString (display_name);
#endif
          display_name = NULL;"""
    body = one(body, anchor, anchor.replace("          display_name = NULL;",
               "          c545d_own_rel[12]++;\n          display_name = NULL;"))
    report = """  for (guint c545d_i = 0; c545d_i < 15; c545d_i++)
    g_print ("C545D_PARSER_OWNERSHIP,slot=%u,acquired=%" G_GUINT64_FORMAT
             ",released=%" G_GUINT64_FORMAT ",failed_output=%" G_GUINT64_FORMAT
             ",raw_result=%d\\n", c545d_i, c545d_own_acq[c545d_i],
             c545d_own_rel[c545d_i], c545d_own_failed_output[c545d_i], result);
"""
    tail = "  return c545d_ci_package_scan_finished (result, error);"
    body = one(body, tail, report + tail)
    return s[:start] + body + s[stop:]

def main():
    p = argparse.ArgumentParser()
    p.add_argument("source", type=Path)
    p.add_argument("--preflight", action="store_true")
    args = p.parse_args()
    raw = args.source.read_bytes()
    nl = "\r\n" if b"\r\n" in raw else "\n"
    s = raw.decode("utf-8").replace("\r\n", "\n")
    out = patch(s)
    if args.preflight:
        negatives = (
            out,
            s.replace("hr = LoadedRoActivateInstance", "hr = unexpected_ActivateInstance", 1),
            s.replace("(void) IPackageId_Release (ipackageid);", "(void) unexpected_Release (ipackageid);", 1),
            s.replace("          display_name = NULL;", "          unexpected = NULL;", 1),
        )
        for bad in negatives:
            try:
                patch(bad)
            except ValueError:
                continue
            raise ValueError("negative source accepted")
        print("C545D_PARSER_OWNERSHIP_SOURCE_PASS,slots=15,positive=1,negative=4,native_runtime=0")
    args.source.write_bytes(out.replace("\n", nl).encode("utf-8"))

if __name__ == "__main__":
    main()
