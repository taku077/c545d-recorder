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
    exe = directory / 'triplet'
    c = exe.with_suffix('.c')
    c.write_text(common + types + make_row + body.replace('/* SETUP */', setup)
                 .replace('/* DRAIN */', drain).replace('/* OLD */', old))
    flags = sp.check_output(['pkg-config', '--cflags', '--libs', 'gstreamer-app-1.0',
                             'gstreamer-rtp-1.0', 'gio-2.0'], text=True).split()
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
            assert read_video(path) == [(11, 11)]
            assert verify(path, [[11], [11], [41]])
            print(path.name, hashes[path], flush=True)
        elif mode:
            assert not path.exists(), path
        assert all(digest(p) == h for p, h in hashes.items())


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='triplet-') as tmp:
        run(Path(tmp), range(13), [Path(p) for p in sys.argv[1:]])
