"""Read-only finite hosted phase7/8/9 fault-tail evidence; no publication authorization."""
import argparse
import hashlib
import json
import pathlib
import subprocess
from fractions import Fraction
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

def decoded_interval(frames, time_base, kind):
    require(kind in ('video', 'audio') and 0 < time_base <= 1, 'decoded time base')
    require(len(frames) <= (330 if kind == 'video' else 2048), 'decoded interval bound')
    if not frames:
        return None
    intervals = []
    for row in frames:
        pts = int(row['pts']) * time_base
        if kind == 'audio':
            n = int(row['nb_samples'])
            require(0 < n <= 4096, 'audio frame samples')
            duration = Fraction(n, 48000)
        else:
            # Expected 15 fps fixture; use actual duration if present.
            ticks = row.get('duration', row.get('pkt_duration'))
            duration = int(ticks) * time_base if ticks not in (None, 'N/A') else Fraction(1, 15)
            require(0 < duration <= Fraction(1, 10), 'video frame duration')
        require(-1 <= pts < 30 and pts + duration <= 31, 'decoded frame timing')
        require(not intervals or pts > intervals[-1][0], 'decoded PTS order')
        intervals.append((pts, pts + duration))
    gap = overlap = Fraction(0)
    end = intervals[0][1]
    for start, stop in intervals[1:]:
        gap += max(0, start-end)
        overlap += max(0, min(stop,end)-start)
        end = max(end, stop)
    return intervals[0][0], end, gap, overlap

def ns(value):
    return round(value * 1_000_000_000)

def inspect(root, ffprobe, ffmpeg, phase):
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
    require(len(fragments) == 1 if phase == 8 else 2 <= len(fragments) <= 4, 'split coverage')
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
        overlaps_admission = sum(r[4] < offset+duration and r[4]+r[5] > offset for r in admitted)
        require(af > 0 or overlaps_admission == 0, 'empty audio overlaps admitted interval')
        # Independent decoded frame timestamps, not container duration or
        # inferred content synchronization. Local frame PTS + fragment offset
        # follows the existing audio identity readback mapping.
        spans = {}
        for kind, selector, expected_count in [('video','v:0',vf), ('audio','a:0',af)]:
            decoded = json.loads(subprocess.check_output([ffprobe, '-v', 'error',
                '-select_streams', selector, '-show_streams', '-show_frames',
                '-show_entries', 'stream=time_base,r_frame_rate,sample_rate:frame=pts,duration,pkt_duration,nb_samples',
                '-of', 'json', str(p)], timeout=30))
            stream = decoded.get('streams', [])
            frames = decoded.get('frames', [])
            require(len(stream) == 1 and len(frames) == expected_count, 'independent decoded census')
            require(stream[0].get('r_frame_rate') == '15/1' if kind == 'video'
                    else stream[0].get('sample_rate') == '48000', 'decoded rate')
            t = decoded_interval(frames, Fraction(stream[0]['time_base']), kind)
            spans[kind] = None if t is None else dict(first_ns=offset+ns(t[0]), end_ns=offset+ns(t[1]),
                internal_gap_ns=ns(t[2]), internal_overlap_ns=ns(t[3]))
        ve = spans['video']['end_ns']
        ae = spans['audio']['end_ns'] if spans['audio'] else None
        for s in [vs[0]] + ([aus[0]] if af else []):
            subprocess.run([ffmpeg, '-nostdin', '-v', 'error', '-xerror', '-i', str(p),
                '-map', f"0:{s['index']}", '-f', 'null', '-'], timeout=30, check=True)
        require(hashlib.sha256(p.read_bytes()).hexdigest() == digest, 'file changed during inspection')
        out.append(dict(id=i, offset_ns=offset, duration_ns=duration, video_frames=vf,
                        audio_frames=af, status=status, sha256=digest, admitted_audio_intersections=overlaps_admission,
                        decoded_video=spans['video'], decoded_audio=spans['audio'],
                        decoded_endpoint_delta_ns=None if ae is None else ve-ae))
        earlier_audio |= af > 0
    require(not any(r['status'] == 'empty_audio_unresolved' for r in out), 'unresolved empty audio')
    print('C545D_FAULT_TAIL_LIVE_AUDIT,' + json.dumps(dict(phase=phase, audio_admitted=len(admitted), last_audio_end_ns=end,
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
    assert decoded_interval([], Fraction(1,48000), 'audio') is None
    assert decoded_interval([dict(pts=0,nb_samples=1024),dict(pts=1024,nb_samples=1024)],
                            Fraction(1,48000), 'audio') == (0,Fraction(2048,48000),0,0)
    assert decoded_interval([dict(pts=0),dict(pts=2)], Fraction(1,15), 'video') == (0,Fraction(1,5),Fraction(1,15),0)
    assert decoded_interval([dict(pts=0,nb_samples=1024),dict(pts=512,nb_samples=1024)],
                            Fraction(1,48000), 'audio')[3] == Fraction(512,48000)
    for frames, tb, kind in (([dict(pts=0,nb_samples=0)],Fraction(1,48000),'audio'),
                             ([dict(pts=1),dict(pts=1)],Fraction(1,15),'video'),
                             ([dict(pts=0,duration=2)],Fraction(1,15),'video')):
        try:
            decoded_interval(frames,tb,kind)
        except ValueError:
            continue
        raise AssertionError('invalid decoded interval accepted')
    print('C545D_FAULT_TAIL_LIVE_SELFTEST_PASS,positive=8,negative=6,publication=0')

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--selftest', action='store_true')
    p.add_argument('--phase', type=int, choices=(7,8,9), default=9)
    p.add_argument('--ffprobe', default='ffprobe')
    p.add_argument('--ffmpeg', default='ffmpeg')
    p.add_argument('root', nargs='?')
    a = p.parse_args()
    if a.selftest:
        selftest()
    else:
        if not a.root:
            p.error('synthetic fixture root required')
        inspect(pathlib.Path(a.root), a.ffprobe, a.ffmpeg, a.phase)
