"""Read-only finite hosted phase9 fault-tail evidence; no publication authorization."""
import argparse
import hashlib
import json
import pathlib
import subprocess
from c545d_audio_admitted_readback_ci import evidence, require
from c545d_video_fault_readback_ci import evidence as video_evidence

LIMIT = 64 * 1024 * 1024

def classify(offset, duration, packets, frames, last_audio_end, earlier_audio):
    require(0 <= offset < 30_000_000_000 and 0 < duration <= 30_000_000_000, 'fragment bounds')
    require(packets >= 0 and frames >= 0 and (packets == 0) == (frames == 0), 'audio inventory')
    if frames:
        return 'av_present_unqualified'
    if earlier_audio and last_audio_end <= offset:
        return 'empty_audio_after_last_admitted_end'
    return 'empty_audio_unresolved'

def inspect(root, ffprobe, ffmpeg):
    def log(name):
        p = root / name
        require(p.stat().st_size <= 8*1024*1024, 'log bounds')
        return p.read_text(encoding='utf-8-sig').splitlines()
    worker = log('worker.stderr')
    source = log('server.stdout')
    require(worker.count('C545D_NATIVE_TRACK_STALL_DRAIN,mask=4,eos_and_queues_ok=1,recoverable=0,publication=0') == 1, 'safe drain')
    _, admitted, fragments = evidence(source, worker, generation=3)
    expected, video_fragments, ids = video_evidence(worker, exact=True, generation=3)
    require(len(fragments) == len(video_fragments), 'fragment census')
    require(worker.count(f'C545D_NATIVE_STALL_FIXTURE,track=2,mask=4,closed={len(fragments)},pass=1') == 1, 'fault classification')
    require(2 <= len(fragments) <= 4, 'accelerated split coverage')
    end = admitted[-1][4] + admitted[-1][5]
    files = sorted(root.glob('segment-*.mp4'))
    require([p.name for p in files] == [f'segment-{i:010d}.mp4' for i in range(len(fragments))], 'file census')
    out = []
    earlier_audio = False
    previous_end = 0
    for p, (_, i, offset, duration, _), (vi, vo, vd) in zip(files, fragments, video_fragments):
        require((i, offset, duration) == (vi, vo, vd) and offset == previous_end, 'fragment identity/timing')
        previous_end = offset + duration
        require(0 < p.stat().st_size <= LIMIT, 'file bounds')
        digest = hashlib.sha256(p.read_bytes()).hexdigest()
        m = json.loads(subprocess.check_output([ffprobe, '-v', 'error', '-count_packets', '-count_frames',
            '-show_entries', 'stream=index,codec_type,codec_name,nb_read_packets,nb_read_frames', '-of', 'json', str(p)], timeout=30))
        streams = m.get('streams', [])
        require(len(streams) == 2, 'stream census')
        vs = [s for s in streams if s.get('codec_type') == 'video' and s.get('codec_name') == 'h264']
        aus = [s for s in streams if s.get('codec_type') == 'audio' and s.get('codec_name') == 'aac']
        require(len(vs) == len(aus) == 1, 'stream codecs')
        def count(s, k):
            v = s.get(k)
            if v is None or v == 'N/A':
                return 0
            require(isinstance(v, str) and v.isdecimal(), 'stream count')
            return int(v)
        vp, vf = (count(vs[0], k) for k in ('nb_read_packets', 'nb_read_frames'))
        ap, af = (count(aus[0], k) for k in ('nb_read_packets', 'nb_read_frames'))
        require(vp > 0 and vf > 0, 'video inventory')
        status = classify(offset, duration, ap, af, end, earlier_audio)
        for s in [vs[0]] + ([aus[0]] if af else []):
            subprocess.run([ffmpeg, '-nostdin', '-v', 'error', '-xerror', '-i', str(p),
                '-map', f"0:{s['index']}", '-f', 'null', '-'], timeout=30, check=True)
        require(hashlib.sha256(p.read_bytes()).hexdigest() == digest, 'file changed during inspection')
        out.append(dict(id=i, offset_ns=offset, duration_ns=duration, video_frames=vf,
                        audio_frames=af, status=status, sha256=digest))
        earlier_audio |= af > 0
    require(not any(r['status'] == 'empty_audio_unresolved' for r in out), 'unresolved empty audio')
    print('C545D_FAULT_TAIL_LIVE_AUDIT,' + json.dumps(dict(audio_admitted=len(admitted), last_audio_end_ns=end,
        video_admitted=expected, fragments=out, empty_tail_frames=sum(r['video_frames'] for r in out if r['audio_frames']==0),
        normal_av_pass=0, publication=0, recovery=0)), flush=True)

def selftest():
    assert classify(4, 4, 0, 0, 4, True) == 'empty_audio_after_last_admitted_end'
    assert classify(4, 4, 0, 0, 5, True) == 'empty_audio_unresolved'
    assert classify(4, 4, 0, 0, 3, False) == 'empty_audio_unresolved'
    assert classify(0, 4, 4, 4, 3, False) == 'av_present_unqualified'
    for args in ((4, 4, 1, 0, 3, True), (4, 0, 0, 0, 3, True), (-1, 4, 0, 0, 3, True)):
        try:
            classify(*args)
        except ValueError:
            continue
        raise AssertionError('invalid evidence accepted')
    print('C545D_FAULT_TAIL_LIVE_SELFTEST_PASS,positive=4,negative=3,publication=0')

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--selftest', action='store_true')
    p.add_argument('--ffprobe', default='ffprobe')
    p.add_argument('--ffmpeg', default='ffmpeg')
    p.add_argument('root', nargs='?')
    a = p.parse_args()
    if a.selftest:
        selftest()
    else:
        if not a.root:
            p.error('synthetic fixture root required')
        inspect(pathlib.Path(a.root), a.ffprobe, a.ffmpeg)
