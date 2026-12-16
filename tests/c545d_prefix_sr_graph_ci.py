"""Local bounded pre-push SR regression. Run from repo root with GStreamer and FFmpeg."""
import array
import hashlib
from pathlib import Path
import subprocess as sp
import sys
import tempfile

from c545d_audio_marker_oracle_ci import audit
from c545d_video_fault_readback_ci import read_video, census

root = Path(__file__).resolve().parent
worker = root / 'c545d_worker_retained_output_ci.h'
baseline = 'acd8b4d8c6b807917a416220691deae8746e9565'


def extract(text, start, stop):
    i = text.index(start)
    return text[i:text.index(stop, i)]


def build(directory, old):
    # Reuse definitions only. No execution of the zero-row comparison.
    common = sp.check_output([sys.executable, root / 'c545d_first_push_sr_extract_ci.py'],
                             text=True).split('static GstSample *sample_at(')[0]
    source = sp.check_output(['git', 'show', baseline + ':tests/' + worker.name],
                             text=True) if old else worker.read_text()
    types = extract(source, '/* Numeric provenance', '/* Finite fixture: rejoin the latest')
    capture = check = ''
    if not old:
        capture = extract(source, '    if(natural&&six_mode&&!prefix_sr_capture', '    postact_abort=FALSE;')
        check = extract(source, '      if(postact_checked&&natural&&six_mode&&first_triplet', '      if(rolling_live)')
    admit = extract(source, '      if(postact_checked&&!sent[0]', '      if(timing){')
    assert admit.count('c545d_retime_admit(') == 1
    body = (root / 'c545d_prefix_sr_graph_ci.c').read_text()
    exe = directory / ('before' if old else 'after')
    c = exe.with_suffix('.c')
    c.write_text(common + types + body.replace('/* CAPTURE */', capture)
                 .replace('/* CHECK */', check).replace('/* ADMIT */', admit))
    flags = sp.check_output(['pkg-config', '--cflags', '--libs', 'gstreamer-app-1.0',
                             'gstreamer-rtp-1.0'], text=True).split()
    sp.run(['gcc', '-O2', '-std=c11', '-I', root, c, *flags, '-lm', '-o', exe], check=True)
    return exe


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(path, ids):
    frames = read_video(path)
    video = census([frames], list(map(len, ids[:2])), actual_ids=ids[:2])
    pcm = array.array('h', sp.check_output(['ffmpeg', '-v', 'error', '-xerror', '-i', path,
                      '-map', '0:a:0', '-f', 's16le', '-'], timeout=15))
    if sys.byteorder != 'little':
        pcm.byteswap()
    audio = audit(pcm, ids[2], 1024)
    print('decoded', frames, 'audio', audio['matched'], '/', len(ids[2]), 'samples', len(pcm))
    return video['admitted_id_coverage_pass'] and audio['sequence_match']


def run(directory):
    binaries = [build(directory, old) for old in (True, False)]
    hashes = {}
    failed = 0
    for cut, fault in [(3, 2), (4, 0), (5, 1), (4, 3)]:
        for new, exe in enumerate(binaries):
            label = f'{exe.name}-{cut}-{fault}'
            path = directory / (label + '.mp4')
            log = sp.check_output([exe, str(cut), str(fault), path], text=True, timeout=25)
            ids = [[], [], []]
            for line in log.splitlines():
                if line.startswith('accepted '):
                    _, track, code = line.split()
                    ids[int(track)].append(int(code))
            denied = int(new and fault != 3)
            n = cut + 1 - denied
            assert ids == [list(range(11, 11 + (n+1)//3)), list(range(11, 11 + n//3)),
                           list(range(41, 41 + (n+2)//3))], (label, ids)
            assert f'denied {denied} released {6-n} fifo_discarded 1 eos 7 null 1' in log
            hashes[path] = digest(path)
            print(label, ids, hashes[path], flush=True)
            try:
                if not verify(path, ids):
                    failed += 1
            except (ValueError, sp.CalledProcessError) as err:
                print('readback failed', err)
                failed += 1
            assert all(digest(p) == h for p, h in hashes.items())
    assert failed == 0, failed


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='prefix-sr-') as work:
        run(Path(work))
