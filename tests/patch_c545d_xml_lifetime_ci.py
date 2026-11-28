#!/usr/bin/env python3
"""Disposable CI-only XML reader/stream lifecycle census on pinned GLib.
Numeric cumulative counters; no new references, allocations for tracking,
object identity logging, forced releases, or changes to parser results.
"""
import argparse
from pathlib import Path
from patch_c545d_gio_stream_stat_ci import patch as stat_guard

def one(s, old, new):
    if s.count(old)!=1:
        raise ValueError("anchor: "+old[:100])
    return s.replace(old,new,1)

STREAM_MARK="C545D_XML_STREAM,"
PARSER_MARK="C545D_XML_PARSER,"
STREAM_NAMES=("born","final","add","release","close_ok","close_fail","stat_default","stat_noname","stat_other","constructor_fail")
PARSER_NAMES=("attempt","open_ok","open_fail","stream_ok","stream_fail","reader_ok","reader_fail","input_ok","input_fail","reader_release","stream_release","parse_ok","parse_fail","direct_close_ok","direct_close_fail")

def declarations(prefix,names):
    return "".join(f"static gint {prefix}_{n};\n" for n in names)

def report(prefix,names,mark):
    formats=",".join(f"{n}=%d" for n in names)
    values=",\n           ".join(f"g_atomic_int_get (&{prefix}_{n})" for n in names)
    return f'  g_print ("{mark}{formats}\\n",\n           {values});\n'

def inc(prefix,n):
    return f"g_atomic_int_inc (&{prefix}_{n});"

def close_wrapper(prefix,fn,ok,fail):
    return f"""static void
{fn} (HANDLE handle)
{{
  BOOL closed = CloseHandle (handle);
  DWORD saved_error = GetLastError ();
  if (closed)
    {inc(prefix,ok)}
  else
    {inc(prefix,fail)}
  SetLastError (saved_error);
}}

"""

def stream_patch(s):
    if STREAM_MARK in s:
        raise ValueError("duplicate stream overlay")
    # Previously separately qualified safety guard; never run unsafe Stat.
    s=stat_guard(s)
    p="c545d_xml_s"
    helper=declarations(p,STREAM_NAMES)+"\n"+close_wrapper(p,"c545d_xml_owned_close","close_ok","close_fail")
    helper+="void c545d_ci_xml_stream_report (void);\nvoid\nc545d_ci_xml_stream_report (void)\n{\n"+report(p,STREAM_NAMES,STREAM_MARK)+"}\n\n"
    s=one(s,'#include "gwin32file-sync-stream.h"\n','#include "gwin32file-sync-stream.h"\n\n'+helper)
    s=one(s,"  return ++self->ref_count;","  "+inc(p,"add")+"\n  return ++self->ref_count;")
    s=one(s,"  int ref_count = --self->ref_count;","  int ref_count = --self->ref_count;\n\n  "+inc(p,"release"))
    s=one(s,"  if (self->owns_handle)\n    CloseHandle (self->file_handle);\n\n  g_free (self);",
          "  if (self->owns_handle)\n    c545d_xml_owned_close (self->file_handle);\n\n  g_free (self);\n  "+inc(p,"final"))
    s=one(s,"  if (output_stat == NULL)\n    return STG_E_INVALIDPOINTER;",
          "  if (flags == STATFLAG_DEFAULT)\n    "+inc(p,"stat_default")+
          "\n  else if (flags == STATFLAG_NONAME)\n    "+inc(p,"stat_noname")+
          "\n  else\n    "+inc(p,"stat_other")+
          "\n\n  if (output_stat == NULL)\n    return STG_E_INVALIDPOINTER;")
    s=one(s,"      g_free (new_stream);","      g_free (new_stream);\n      "+inc(p,"constructor_fail"))
    s=one(s,"  return result;\n}","  "+inc(p,"born")+"\n  return result;\n}")
    return s

def parser_patch(s):
    if PARSER_MARK in s:
        raise ValueError("duplicate parser overlay")
    p="c545d_xml_p"
    entry="gboolean\ng_win32_package_parser_enum_packages"
    helper=declarations(p,PARSER_NAMES)+"\n"+close_wrapper(p,"c545d_xml_direct_close","direct_close_ok","direct_close_fail")
    helper+="void c545d_ci_xml_stream_report (void);\n\n"
    s=one(s,entry,helper+entry)
    tail="  return c545d_ci_package_scan_finished (result, error);"
    s=one(s,tail,report(p,PARSER_NAMES,PARSER_MARK)+"  c545d_ci_xml_stream_report ();\n"+tail)
    start="static gboolean\nparse_manifest_file (struct _xml_sax_state *sax)\n{"
    end="\nstatic gboolean\nxml_parser_get_current_state"
    if s.count(start)!=1 or s.count(end)!=1:
        raise ValueError("parser scope")
    i=s.index(start);j=s.index(end,i)
    b=s[i:j]
    b=one(b,"  file_handle = CreateFileW", "  "+inc(p,"attempt")+"\n  file_handle = CreateFileW")
    b=one(b,"  if (file_handle == INVALID_HANDLE_VALUE)\n    {","  if (file_handle == INVALID_HANDLE_VALUE)\n    {\n      "+inc(p,"open_fail"))
    b=one(b,"  file_stream = g_win32_file_sync_stream_new","  "+inc(p,"open_ok")+"\n  file_stream = g_win32_file_sync_stream_new")
    b=one(b,"  if (file_stream == NULL)\n    {","  if (file_stream == NULL)\n    {\n      "+inc(p,"stream_fail"))
    b=one(b,"      CloseHandle (file_handle);","      c545d_xml_direct_close (file_handle);")
    b=one(b,"  /* file_stream owns it now */","  "+inc(p,"stream_ok")+"\n  /* file_stream owns it now */")
    b=one(b,"  IXmlReader *xml_reader;","  IXmlReader *xml_reader = NULL;")
    b=one(b,'  if (FAILED (hr))\n    {\n      g_warning ("CreateXmlReader()', '  if (FAILED (hr))\n    {\n      '+inc(p,"reader_fail")+'\n      g_warning ("CreateXmlReader()')
    b=one(b,"  hr = IXmlReader_SetInput","  "+inc(p,"reader_ok")+"\n  hr = IXmlReader_SetInput")
    b=one(b,'  if (FAILED (hr))\n    {\n      g_warning ("IXmlReader_SetInput()', '  if (FAILED (hr))\n    {\n      '+inc(p,"input_fail")+'\n      g_warning ("IXmlReader_SetInput()')
    b=one(b,"  sax->supported_extensions = g_ptr_array_new_full","  "+inc(p,"input_ok")+"\n  sax->supported_extensions = g_ptr_array_new_full")
    # Preserve all release calls, including failure exits.
    for call,name,count in (("IXmlReader_Release (xml_reader)","reader_release",2),("IStream_Release (file_stream)","stream_release",3)):
        lines=b.splitlines(keepends=True)
        needle="(void) "+call+";"
        if sum(l.strip()==needle for l in lines)!=count:
            raise ValueError("release coverage "+name)
        b="".join(l+(" "*(len(l)-len(l.lstrip()))+inc(p,name)+"\n" if l.strip()==needle else "") for l in lines)
    b=one(b,"  return result;","  if (result)\n    "+inc(p,"parse_ok")+"\n  else\n    "+inc(p,"parse_fail")+"\n  return result;")
    return s[:i]+b+s[j:]

def main():
    p=argparse.ArgumentParser()
    p.add_argument("src",type=Path)
    a=p.parse_args()
    paths=[a.src/"gio/gwin32file-sync-stream.c",a.src/"gio/gwin32packageparser.c"]
    raw=[x.read_bytes() for x in paths]
    ss,ps=(x.decode("utf-8").replace("\r\n","\n") for x in raw)
    out=[stream_patch(ss),parser_patch(ps)]
    bad=((stream_patch,out[0]),(stream_patch,ss.replace("  return ++self->ref_count;","  return self->ref_count;")),
         (stream_patch,ss.replace("  g_free (self);","  unexpected_free (self);")),
         (parser_patch,out[1]),(parser_patch,ps.replace("  return c545d_ci_package_scan_finished (result, error);","  return result;")),
         (parser_patch,ps.replace("(void) IStream_Release (file_stream);","unexpected_release ();",1)))
    for fn,s in bad:
        try: fn(s)
        except ValueError: continue
        raise ValueError("negative source accepted")
    for path,data,original in zip(paths,out,raw):
        nl="\r\n" if b"\r\n" in original else "\n"
        path.write_bytes(data.replace("\n",nl).encode("utf-8"))
    print("C545D_XML_LIFETIME_SOURCE_PASS,stream_metrics=10,parser_metrics=15,positive=2,negative=6,native_runtime=0")
if __name__=="__main__": main()
