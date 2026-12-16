"""Bounded real-output test. Run from repo root on Linux with GStreamer dev packages."""
from pathlib import Path
import subprocess as sp
import sys
import tempfile

from c545d_prefix_sr_graph_ci import root, worker, digest, extract, verify
from c545d_video_fault_readback_ci import read_video


def build(directory):
    common = sp.check_output([sys.executable, root / 'c545d_first_push_sr_extract_ci.py'],
                             text=True).split('static GstSample *sample_at(')[0]
    source = worker.read_text()
    types = extract(source, '/* Numeric provenance', '/* Finite fixture: rejoin the latest')
    old = extract(source, '      if(postact_checked&&!sent[0]', '      if(timing){')
    prefix = (root / 'c545d_prefix_sr_graph_ci.c').read_text()
    make_row = prefix.split('int main(')[0]
    setup = extract(prefix, '  SrState states[2]', '  PartialSrWitness prefix_keys').replace('argv[3]', 'argv[2]')
    drain = extract(prefix, '  guint released=0;', '  printf("denied')
    body = (root / 'c545d_triplet_graph_ci.c').read_text()
    proof = (root / 'c545d_native_start_proof_ci.h').read_text()
    adapter = ('#include <gst/video/video.h>\n'
               'static gboolean retained_stop(C545dSession *s,const gchar *p){return c545d_session_stopped(s);}\n'
               'static gboolean retained_input_ok(GstBus *b,GstElement **s,gboolean h){return TRUE;}\n'
               + extract(source, 'typedef struct {\n  C545dSession *session;\n  const gchar *path;', '/* Actual new audio SR')
               + extract(source, 'static gint retained_audio_id(', '/* One serialized synthetic')
               + extract(proof, 'static gboolean barcode(', 'static guint marker_join')
               + extract(source, 'typedef struct {\n  guint attempts,full,accepted;', 'static void retained_first_timing_report')
               + extract(source, 'typedef struct {\n  guint k,phase;', 'static void retained_identity_flush'))
    block = extract(source, '    if(postact_checked&&natural&&six_mode&&!first_triplet)', '    for(guint slot=')
    body = body.replace('/* ADAPTER */', adapter).replace('/* WORKER */', block)
    exe = directory / 'triplet'
    c = exe.with_suffix('.c')
    c.write_text(common + types + make_row + body.replace('/* SETUP */', setup)
                 .replace('/* DRAIN */', drain).replace('/* OLD */', old))
    flags = sp.check_output(['pkg-config', '--cflags', '--libs', 'gstreamer-app-1.0',
                             'gstreamer-rtp-1.0', 'gio-2.0', 'gstreamer-video-1.0'], text=True).split()
    sp.run(['gcc', '-std=c11', '-O2', '-I', root, c, *flags, '-lm', '-o', exe], check=True)
    return exe


def run(directory, modes, previous):
    exe = build(directory)
    hashes = {p: digest(p) for p in previous}
    for mode in modes:
        path = directory / f'case-{mode}.mp4'
        assert not path.exists()
        sp.run([exe, str(mode), path], check=True, timeout=20)
        if mode >= 10:
            hashes[path] = digest(path)
            ids = [11, 12] if mode == 13 else [11]
            assert read_video(path) == list(zip(ids, ids))
            assert verify(path, [ids, ids, [i + 30 for i in ids]])
            print(path.name, hashes[path], flush=True)
        elif mode:
            assert not path.exists(), path
        assert all(digest(p) == h for p, h in hashes.items())


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='triplet-') as tmp:
        run(Path(tmp), range(14), [Path(p) for p in sys.argv[1:]])
