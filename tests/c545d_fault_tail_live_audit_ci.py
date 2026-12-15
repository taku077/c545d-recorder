"""Read-only finite hosted phase7/8/9 fault-tail evidence; no publication authorization."""
import argparse
import hashlib
import json
import pathlib
import subprocess
import re
import os
import tempfile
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

def decoded_intervals(frames, time_base, kind):
    require(kind in ('video', 'audio') and 0 < time_base <= 1, 'decoded time base')
    require(len(frames) <= (330 if kind == 'video' else 2048), 'decoded interval bound')
    intervals = []
    for row in frames:
        pts = int(row['pts']) * time_base
        if kind == 'audio':
            n = int(row['nb_samples'])
            require(0 < n <= 4096, 'audio frame samples')
            duration = Fraction(n, 48000)
        else:
            # Nominal fps cannot prove the last frame reaches the next fragment.
            # ffprobe versions expose frame duration under either field name.
            ticks = [int(str(row[k])) for k in ('duration', 'pkt_duration')
                     if row.get(k) not in (None, 'N/A')]
            require(bool(ticks), 'missing video frame duration')
            require(len(set(ticks)) == 1, 'conflicting video frame duration')
            duration = ticks[0] * time_base
            require(0 < duration <= Fraction(1, 10), 'video frame duration')
        require(-1 <= pts < 30 and pts + duration <= 31, 'decoded frame timing')
        require(not intervals or pts > intervals[-1][0], 'decoded PTS order')
        intervals.append((pts, pts + duration))
    return intervals


def decoded_interval(frames, time_base, kind):
    intervals = decoded_intervals(frames, time_base, kind)
    if not intervals:
        return None
    gap = overlap = Fraction(0)
    end = intervals[0][1]
    for start, stop in intervals[1:]:
        gap += max(0, start-end)
        overlap += max(0, min(stop,end)-start)
        end = max(end, stop)
    return intervals[0][0], end, gap, overlap

def ns(value):
    return round(value * 1_000_000_000)

def media_coverage(video, audio):
    """Exact union/intersection of decoded PTS intervals in one fragment.
    Observational only: AAC padding and timeline alignment are not physical sync.
    Negative PTS is retained; gaps and overlaps are not treated as coverage.
    """
    def union(rows):
        out = []
        for start, end in rows:
            require(start < end, 'coverage interval')
            require(not out or start >= out[-1][0], 'coverage order')
            if out and start <= out[-1][1]:
                out[-1] = (out[-1][0], max(end, out[-1][1]))
            else:
                out.append((start,end))
        return out
    v, a = union(video), union(audio)
    total_v = sum((end-start for start,end in v), Fraction(0))
    total_a = sum((end-start for start,end in a), Fraction(0))
    overlap = Fraction(0)
    i = j = 0
    while i < len(v) and j < len(a):
        lo = max(v[i][0],a[j][0])
        hi = min(v[i][1],a[j][1])
        overlap += max(Fraction(0),hi-lo)
        if v[i][1] <= a[j][1]:
            i += 1
        else:
            j += 1
    require(0 <= overlap <= min(total_v,total_a), 'coverage conservation')
    return dict(video_ns=ns(total_v),audio_ns=ns(total_a),
                common_ns=ns(overlap),video_only_ns=ns(total_v-overlap),
                audio_only_ns=ns(total_a-overlap))


def cross_fragment_report(rows):
    """Diagnostic in nominal epoch coordinates, not independent clock truth.
    Never use the nominal offset to trim, rebase or qualify publication.
    """
    require(1 <= len(rows) <= 4, 'boundary census')
    out = []
    for i, (offset, tracks) in enumerate(rows):
        require(isinstance(offset, int) and 0 <= offset < 30_000_000_000 and
                (offset == 0 if i == 0 else offset > rows[i-1][0]), 'boundary order')
        require(set(tracks) == {'video','audio'} and tracks['video'], 'boundary tracks')
        for kind in ('video','audio'):
            require(len(tracks[kind]) <= (330 if kind == 'video' else 2048), 'boundary interval bound')
            media_coverage(tracks[kind], [])
        if not i:
            continue
        prev_offset, prev = rows[i-1]
        boundary = dict(previous=i-1, current=i, offset_ns=offset)
        for kind in ('video','audio'):
            left = [(a+Fraction(prev_offset,10**9), b+Fraction(prev_offset,10**9)) for a,b in prev[kind]]
            right = [(a+Fraction(offset,10**9), b+Fraction(offset,10**9)) for a,b in tracks[kind]]
            if not left or not right:
                boundary[kind] = dict(previous_present=int(bool(left)), current_present=int(bool(right)),
                                      endpoint_delta_ns=None, overlap_ns=None)
            else:
                delta = right[0][0]-max(b for _,b in left)
                boundary[kind] = dict(previous_present=1,current_present=1,
                    endpoint_delta_ns=ns(delta),overlap_ns=media_coverage(left,right)['common_ns'],
                    previous_end_ns=ns(max(b for _,b in left)),current_first_ns=ns(right[0][0]))
        out.append(boundary)
    return out


def stage_report(worker, ids):
    """Numeric fixed-capacity observations; no retained media."""
    census = {}
    counts = {}
    keys = {(0,0,0),(0,1,1),(1,0,0),(1,1,1),(2,2,0),(2,2,1)}
    for line in worker:
        if line.startswith('C545D_STAGE_ID_CENSUS,'):
            m = re.fullmatch(r'C545D_STAGE_ID_CENSUS,stage=(\d+),track=(\d+),side=(\d+),total=(\d+),unique=(\d+),repeats=(\d+),invalid=(\d+),overflow=(\d+)', line)
            require(m is not None, 'stage census format')
            vals = tuple(map(int,m.groups()))
            key = vals[:3]
            require(key in keys and key not in census, 'stage census identity')
            census[key] = vals[3:]
        elif line.startswith('C545D_STAGE_ID_COUNTS,'):
            m = re.fullmatch(r'C545D_STAGE_ID_COUNTS,stage=(\d+),track=(\d+),side=(\d+),counts=((?:\d+:\d+;)*)',line)
            require(m is not None, 'stage counts format')
            key = tuple(map(int,m.groups()[:3]))
            require(key in keys and key not in counts, 'stage counts identity')
            values = [tuple(map(int,x.split(':'))) for x in m[4].split(';') if x]
            require(all(0<=i<330 and 0<n<=330 for i,n in values) and
                    all(a[0]<b[0] for a,b in zip(values,values[1:])), 'stage count range')
            counts[key] = dict(values)
    require(set(census)==set(counts)==keys, 'stage evidence incomplete')
    out = []
    for key in sorted(keys):
        total, unique, repeats, invalid, overflow = census[key]
        values = counts[key]
        require(overflow==0 and 0<total<=330 and unique==len(values) and
                sum(values.values())==unique+repeats and unique+repeats+invalid==total,
                'stage census mismatch/overflow')
        target = set(ids[key[2]])
        out.append(dict(stage=key[0], track=key[1], side=key[2], total=total, unique=unique,
                        repeats=repeats, invalid=invalid,
                        missing=sorted(target-set(values)), extra=sorted(set(values)-target)))
    return out

def track_continuity_candidate(fragments, boundary_rows):
    """A/V-present boundary diagnostic, never a publication or recovery gate.
    Exact rational decoded intervals; one nanosecond only for metadata
    quantization, never for actual track gaps or overlaps.
    """
    require(2 <= len(fragments) == len(boundary_rows) <= 4, 'candidate census')
    previous = {}
    previous_offset = -1
    for i, (f, (offset, tracks)) in enumerate(zip(fragments, boundary_rows)):
        generation, ident, start, duration, _ = f
        require(generation == fragments[0][0] and ident == i and start == offset
                and offset > previous_offset and (i != 0 or offset == 0)
                and duration > 0, 'candidate identity')
        require(set(tracks) == {'audio', 'video'}, 'candidate tracks')
        origin = Fraction(offset, 10**9)
        ends = {}
        for kind in ('video', 'audio'):
            rows = tracks[kind]
            require(bool(rows), 'candidate absent track')
            for a, b in rows:
                require(a < b, 'candidate invalid interval')
            require(all(left[1] == right[0] for left, right in zip(rows, rows[1:])),
                    'candidate internal discontinuity')
            first, end = origin + rows[0][0], origin + rows[-1][1]
            if kind == 'video':
                require(first == origin, 'candidate reference start')
            if i:
                require(first == previous[kind], 'candidate track boundary')
            ends[kind] = end
        require(abs(max(ends.values()) - Fraction(offset + duration, 10**9))
                <= Fraction(1, 10**9), 'candidate aggregate end unexplained')
        previous = ends
        previous_offset = offset
    return True


def track_continuity_selftest():
    # Shape from job 146143750476; modeled intervals, not a media replay.
    q = Fraction
    lead = q(512, 48000)
    fs = [(3, 0, 0, 4010666666, 0), (3, 1, 4000000000, 3666666667, 0)]
    rows = [(0, dict(video=[(q(0),q(4))], audio=[(q(0),q(4)+lead)])),
            (4000000000, dict(video=[(q(0),q(11,3))], audio=[(lead,q(3552,1000))]))]
    assert track_continuity_candidate(fs, rows)
    equal = [(3,0,0,4000000000,0),(3,1,4000000000,4000000000,0)]
    both = [(0,dict(video=[(q(0),q(4))],audio=[(q(0),q(4))])),
            (4000000000,dict(video=[(q(0),q(4))],audio=[(q(0),q(4))]))]
    assert track_continuity_candidate(equal,both)
    # Same 4s video boundary, including the last frame at 59/15 s.
    frames = [dict(pts=i*1024, duration=1024) for i in range(60)]
    for fields in (dict(duration=1024), dict(pkt_duration=1024),
                   dict(duration='N/A', pkt_duration='1024')):
        frames[-1] = dict(pts=60416, **fields)
        video = decoded_intervals(frames, q(1,15360), 'video')
        assert track_continuity_candidate(equal, [(0, dict(both[0][1], video=video)), both[1]])
    for fields in ({}, dict(duration='N/A'), dict(duration=1024.5),
                   dict(duration=1024, pkt_duration=1023)):
        frames[-1] = dict(pts=60416, **fields)
        try:
            decoded_intervals(frames, q(1,15360), 'video')
        except ValueError:
            continue
        raise AssertionError('unproven terminal video duration accepted')
    print('C545D_VIDEO_DURATION_SELFTEST_PASS,positive=3,negative=4,publication=0')
    import copy
    negative = []
    for shift in (q(1,48000), -q(1,48000)):
        bad = copy.deepcopy(rows)
        bad[1][1]['audio'] = [(lead+shift,q(3552,1000))]
        negative.append((fs,bad))
    for shift in (q(1,15),-q(1,15)):
        bad = copy.deepcopy(rows)
        bad[1][1]['video'] = [(shift,q(11,3))]
        negative.append((fs,bad))
    bad = copy.deepcopy(rows)
    bad[1][1]['audio'] = []
    negative.append((fs,bad))
    for shift in (q(1,48000), -q(1,48000)):
        bad = copy.deepcopy(rows)
        bad[0][1]['audio'] = [(q(0),q(2)),(q(2)+shift,q(4)+lead)]
        negative.append((fs,bad))
    negative.append(([(3,0,0,4010666664,0),fs[1]],rows))
    negative.append(([fs[0],(3,2,4000000000,3666666667,0)],rows))
    negative.append(([fs[0],(4,1,4000000000,3666666667,0)],rows))
    negative.append((fs,[(0,rows[0][1]),(4000000001,rows[1][1])]))
    for f, b in negative:
        try:
            track_continuity_candidate(f,b)
        except ValueError:
            continue
        raise AssertionError('invalid track continuity candidate accepted')
    print(f'C545D_TRACK_CONTINUITY_SELFTEST_PASS,positive=2,negative={len(negative)},publication=0')


def fragment_timing_report(fragments, video_fragments):
    """Separate independently parsed identity from nominal span adjacency.
    A nonzero delta is diagnostic only, never a publication qualification.
    """
    require(len(fragments) == len(video_fragments), 'fragment census')
    rows = []
    previous_end = 0
    previous_offset = -1
    for (_, i, offset, duration, _), (vi, vo, vd) in zip(fragments, video_fragments):
        require((i, offset, duration) == (vi, vo, vd) and i == len(rows),
                'fragment identity mismatch')
        require(0 <= offset < 30_000_000_000 and 0 < duration <= 30_000_000_000
                and offset > previous_offset and (i != 0 or offset == 0),
                'fragment timing bounds/order')
        rows.append(dict(id=i, offset_ns=offset, duration_ns=duration,
                         previous_end_ns=previous_end, adjacency_delta_ns=offset-previous_end))
        previous_offset = offset
        previous_end = offset + duration
    return rows


REJECTED_NAME = 'fault-media.rejected-evidence.json'

def rejection_reasons(split_covered, adjacent, rows, stages):
    """Same strict gates, in their original order. Diagnostic only."""
    reasons = []
    if not split_covered:
        reasons.append('split coverage')
    if not adjacent:
        reasons.append('fragment span adjacency')
    if any(r['status'] == 'empty_audio_unresolved' for r in rows):
        reasons.append('unresolved empty audio')
    if any(r['missing'] or r['extra'] for r in stages):
        reasons.append('stage ID coverage')
    return reasons

def record_rejected(root, audit, timing, boundaries, stages, reasons):
    """Retain a separate rejected-evidence record for quiescent CI files.
    No rename, deletion, trimming, publication, or qualification of media.
    Only called after both independent readbacks and actual decode checks.
    Existing strict candidate-manifest gates remain in force.
    """
    from c545d_fault_manifest_candidate_ci import digest, NAME
    root = pathlib.Path(root)
    require(root.is_dir() and not root.is_symlink(), 'private fixture root')
    require(not (root / NAME).exists(), 'qualified candidate already exists')
    rows = audit['fragments']
    require(audit['phase'] in (7,8,9) and 1 <= len(rows) <= 4 and
            all(audit[k] == 0 for k in ('normal_av_pass','publication','recovery')),
            'rejected evidence scope')
    require(len(timing)==len(rows) and len(boundaries)==len(rows)-1, 'rejected census')
    require([r['id'] for r in rows]==list(range(len(rows))), 'rejected IDs')
    require(rows[0]['offset_ns']==0 and all(a['offset_ns']<b['offset_ns'] for a,b in zip(rows,rows[1:])),
            'rejected offset order')
    require(all((r['id'],r['offset_ns'],r['duration_ns'])==
                (t['id'],t['offset_ns'],t['duration_ns']) for r,t in zip(rows,timing)),
            'rejected timing identity')
    actual = rejection_reasons(len(rows)==1 if audit['phase']==8 else 2<=len(rows)<=4,
        all(t['adjacency_delta_ns']==0 for t in timing), rows, stages)
    require(bool(reasons) and actual==reasons, 'rejected reason mismatch')
    names = [f'segment-{i:010d}.mp4' for i in range(len(rows))]
    require(sorted(p.name for p in root.glob('*.mp4'))==names, 'rejected file census')
    def verify():
        for row,name in zip(rows,names):
            require(digest(root/name)==row['sha256'], 'rejected media identity')
    verify()
    result = dict(schema=1,scope='hosted_fixture_only',status='strict_gate_rejected',
        generation=3,normal_av_pass=0,publication=0,recovery=0,
        reasons=reasons,audit=audit,timing=timing,
        coordinate='nominal_offset_plus_local_decoded_pts',
        boundaries=boundaries,stages=stages)
    data = (json.dumps(result,sort_keys=True,separators=(',',':'))+'\n').encode('utf-8')
    require(len(data)<=256*1024,'rejected evidence size')
    temp = None
    try:
        with tempfile.NamedTemporaryFile(dir=root,prefix='.fault-rejected-',delete=False) as f:
            temp=pathlib.Path(f.name)
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        verify()
        os.link(temp,root/REJECTED_NAME)
    finally:
        if temp is not None:
            temp.unlink()
    require(json.loads((root/REJECTED_NAME).read_text(encoding='utf-8'))==result,'rejected readback')
    verify()
    return result

def rejected_selftest():
    import copy
    from unittest.mock import patch
    from c545d_fault_manifest_candidate_ci import NAME
    with tempfile.TemporaryDirectory() as p:
        root=pathlib.Path(p)
        rows=[]
        media=[b'synthetic-only-not-mp4-0',b'synthetic-only-not-mp4-1']
        timing=[]
        for i,data in enumerate(media):
            (root/f'segment-{i:010d}.mp4').write_bytes(data)
            rows.append(dict(id=i,offset_ns=i*4_000_000_000,
                duration_ns=4_010_666_666 if i==0 else 4_000_000_000,
                status='av_present_unqualified',sha256=hashlib.sha256(data).hexdigest()))
            timing.append(dict(id=i,offset_ns=rows[-1]['offset_ns'],duration_ns=rows[-1]['duration_ns'],
                adjacency_delta_ns=0 if i==0 else -10_666_666))
        audit=dict(phase=7,normal_av_pass=0,publication=0,recovery=0,fragments=rows)
        bounds=[dict(previous=0,current=1,offset_ns=4_000_000_000)]
        stages=[dict(missing=[],extra=[])]
        reasons=['fragment span adjacency']
        def save(a=audit,t=timing,r=reasons):
            return record_rejected(root,a,t,bounds,stages,r)
        def unchanged():
            require(all((root/f'segment-{i:010d}.mp4').read_bytes()==data
                        for i,data in enumerate(media)),'fixture bytes changed')
            require(not (root/NAME).exists() and not list(root.glob('.fault-rejected-*')),
                    'unexpected candidate/temp')
        # A failed strict gate must not yield the success manifest.
        result=save()
        require(result['status']=='strict_gate_rejected' and result['reasons']==reasons,'rejection label')
        original=(root/REJECTED_NAME).read_bytes()
        try:save()
        except FileExistsError:pass
        else:raise AssertionError('rejection overwritten')
        require((root/REJECTED_NAME).read_bytes()==original,'previous rejection changed')
        unchanged()
        (root/REJECTED_NAME).unlink() # synthetic test metadata only
        negative=0
        wrong=copy.deepcopy(audit);wrong['fragments'][1]['sha256']='0'*64
        bad_id=copy.deepcopy(audit);bad_id['fragments'][1]['id']=0
        bad_scope=copy.deepcopy(audit);bad_scope['publication']=1
        for a,t,r in ((wrong,timing,reasons),(bad_id,timing,reasons),
                      (bad_scope,timing,reasons),(audit,timing,[]),
                      (audit,timing,['split coverage'])):
            try:save(a,t,r)
            except ValueError:negative+=1
            else:raise AssertionError('bad rejected evidence accepted')
            require(not (root/REJECTED_NAME).exists(),'false rejection record')
            unchanged()
        with patch('os.link',side_effect=OSError('synthetic link failure')):
            try:save()
            except OSError:negative+=1
            else:raise AssertionError('link failure ignored')
        require(not (root/REJECTED_NAME).exists(),'failed link committed')
        unchanged()
        print(f'C545D_FAULT_REJECTED_SELFTEST_PASS,positive=1,negative={negative},exclusive=1,publication=0')

def inspect_fragments(root, ffprobe, ffmpeg, admitted, fragments):
    end = admitted[-1][4] + admitted[-1][5]
    files = sorted(root.glob('segment-*.mp4'))
    require([p.name for p in files] == [f'segment-{i:010d}.mp4' for i in range(len(fragments))], 'file census')
    out = []
    coverage = []
    boundary_rows = []
    earlier_audio = False
    for p, (_, i, offset, duration, _) in zip(files, fragments):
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
        intervals = {}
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
            tb = Fraction(stream[0]['time_base'])
            intervals[kind] = decoded_intervals(frames, tb, kind)
            t = decoded_interval(frames, tb, kind)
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
        coverage.append(dict(id=i,offset_ns=offset,admitted_audio_intersections=overlaps_admission,
                             **media_coverage(intervals['video'],intervals['audio'])))
        boundary_rows.append((offset, intervals))
        earlier_audio |= af > 0
    return end, out, coverage, boundary_rows


def report_edit_list_provenance(root, ffprobe, phase, fragments, boundary_rows, admitted):
    """Read-only diagnostic: actual MOV movie timescale and edit-list ticks.
    No timestamp normalization, acceptance change, or file publication.
    FFmpeg n7.1.1 mov_read_mvhd/mov_read_elst emit the trace fields below.
    """
    reports=[]
    for p, f, (_, tracks) in zip(sorted(root.glob('segment-*.mp4')), fragments, boundary_rows):
        _, ident, offset, duration, _ = f
        report = dict(phase=phase, id=ident, offset_ns=offset, duration_ns=duration,
                      available=0, publication=0)
        try:
            result = subprocess.run([ffprobe, '-v', 'trace', '-show_entries',
                'stream=index,id,codec_type,time_base,start_pts,duration_ts', '-of', 'json', str(p)],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30, check=True)
            require(len(result.stderr) <= 2*1024*1024 and len(result.stdout) <= 65536,
                    'edit trace bounds')
            trace = result.stderr.decode('utf-8', errors='replace').splitlines()
            scales = []
            entries = {}
            declared = {}
            current = None
            for line in trace:
                m = re.search(r'\btime scale = (\d+)\s*$', line)
                if m:
                    scales.append(int(m[1]))
                m = re.search(r'\btrack\[(\d+)\]\.edit_count = (\d+)\s*$', line)
                if m:
                    current, count = map(int, m.groups())
                    require(current not in declared and current < 2 and 0 <= count <= 8,
                            'edit list census')
                    declared[current] = count
                    entries[current] = []
                m = re.search(r'\bduration=(\d+) time=(-?\d+) rate=(-?\d+\.\d+)\s*$', line)
                if m and current is not None:
                    require(len(entries[current]) < declared[current], 'edit list excess')
                    entries[current].append(dict(duration_ticks=int(m[1]),
                        media_time_ticks=int(m[2]), rate=m[3]))
                    if len(entries[current]) == declared[current]:
                        current = None
            streams = json.loads(result.stdout).get('streams', [])
            require(len(scales) == 1 and scales[0] > 0 and len(streams) == 2 and
                    {x.get('codec_type') for x in streams} == {'audio','video'} and
                    {x.get('index') for x in streams} == {0,1} and
                    all(len(entries[k]) == v for k,v in declared.items()) and declared,
                    'edit list trace unqualified')
            report.update(available=1, movie_timescale=scales[0],
                streams=[dict(index=x['index'], kind=x['codec_type'], track_id=x.get('id'),
                    time_base=x['time_base'], start_pts=x.get('start_pts'),
                    duration_ts=x.get('duration_ts'), edits=entries.get(x['index'], []),
                    edits_observed=int(x['index'] in declared)) for x in streams],
                first_admitted_audio_ns=admitted[0][4],
                decoded={kind:dict(first=str(rows[0][0]),end=str(rows[-1][1]))
                         if rows else None for kind, rows in tracks.items()})
        except (ValueError, KeyError, TypeError, OSError, subprocess.SubprocessError):
            # Diagnostic failure cannot change the pre-existing acceptance verdict.
            report['available'] = 0
        print('C545D_FAULT_EDIT_LIST_PROVENANCE,' + json.dumps(report), flush=True)
        reports.append(report)
    return reports


def edit_retention_candidate(reports, fragments, boundary_rows, out, admitted):
    from c545d_fault_manifest_candidate_ci import verify_edit_rounding
    require(len(reports)==len(fragments)==len(boundary_rows)==len(out)>=2, 'edit census')
    first=reports[0]
    require(first['available']==1 and first['id']==0, 'edit provenance unavailable')
    streams=[x for x in first['streams'] if x['kind']=='audio']
    require(len(streams)==1 and streams[0]['time_base']=='1/48000' and streams[0]['edits_observed']==1, 'audio edit stream')
    edits=streams[0]['edits']
    require(all(e['rate']=='1.000000' for e in edits), 'audio edit rate')
    if len(edits)==2 and [e['media_time_ticks'] for e in edits]==[-1,0]:
        empty=edits[0]['duration_ticks']
        require(empty>0, 'empty edit ticks')
    elif len(edits)==1 and edits[0]['media_time_ticks']==0 and admitted[0][4]==0:
        empty=0
    else:
        raise ValueError('audio edit shape')
    proof=dict(movie_timescale=first['movie_timescale'],empty_ticks=empty,
        media_ticks=edits[-1]['duration_ticks'],first_admitted_audio_ns=admitted[0][4])
    verify_edit_rounding(proof,out[0])
    scale=proof['movie_timescale']
    require(Fraction(streams[0]['start_pts'],48000)==Fraction(proof['empty_ticks'],scale), 'edit start ticks')
    initial=boundary_rows[0][1]['audio']
    require(initial and initial[0][0]==Fraction(proof['empty_ticks'],scale) and
            initial[-1][1]==Fraction(proof['empty_ticks']+proof['media_ticks'],scale), 'exact edit decoded endpoints')
    previous_video=None
    previous_audio=None
    suffix=False
    end=Fraction(admitted[-1][4]+admitted[-1][5],10**9)
    for i, (f,(offset,tracks),row) in enumerate(zip(fragments,boundary_rows,out)):
        generation,ident,start,duration,_=f
        require(generation==fragments[0][0] and ident==i and start==offset and duration>0, 'edit fragment identity')
        origin=Fraction(offset,10**9)
        v,a=tracks['video'],tracks['audio']
        require(bool(v) and v[0][0]==0, 'edit video inventory')
        for t in (v,a):
            require(all(x<y for x,y in t) and all(l[1]==r[0] for l,r in zip(t,t[1:])), 'edit internal discontinuity')
        ve=origin+v[-1][1]
        require(previous_video is None or previous_video==origin, 'edit video boundary')
        previous_video=ve
        if a:
            af,ae=origin+a[0][0],origin+a[-1][1]
            require(not suffix and (previous_audio is None or previous_audio==af), 'edit audio boundary')
            previous_audio=ae
        else:
            require(previous_audio is not None and end<=previous_audio<=origin and row['admitted_audio_intersections']==0 and
                    row['status']=='empty_audio_after_last_admitted_end', 'edit empty suffix')
            suffix=True
            ae=Fraction(0)
        if i:
            require(abs(max(ve,ae)-Fraction(offset+duration,10**9))<=Fraction(1,10**9), 'edit later aggregate end')
    require(previous_audio is not None and end<=previous_audio, 'edit admission end')
    return proof


def fault_window(worker, window, admitted, fragments):
    """Bind sustained withholding to observed fragment events, not wall time."""
    inject = 'C545D_NATIVE_STALL_INJECTED,track=2'
    require(worker.count(inject) == 1, 'fault injection census')
    cut = worker.index(inject)
    deficits = [i for i, line in enumerate(worker) if line.startswith('C545D_AUDIO_OWNER_DEFICIT,')]
    require(len(deficits) == 1 and deficits[0] > cut and
            re.fullmatch(r'C545D_AUDIO_OWNER_DEFICIT,missing=(?:[2-9]|[1-9]\d+),admitted=[1-9]\d*,retry=0',
                         worker[deficits[0]]), 'prompt deficit cutoff')
    results = [line for line in worker if line.startswith('C545D_NATIVE_STALL_PREDICATES,')]
    require(len(results) == 1 and results[0].endswith(
        ',session_failed=1,recoverable=0,input_null=1,output_null=1,guarded=0,publication=0'),
        'unguarded terminal teardown')
    prefix = 'C545D_NATIVE_GATE_FRAGMENT,generation=3,'
    events = [line[len(prefix):] for line in worker[:cut] if line.startswith(prefix)]
    if window == 'before':
        require(events in ([], ['id=0,opened=1']) and len(fragments) == 1,
                'pre-split window missed')
    else:
        require(window == 'after' and events == ['id=0,opened=1','id=0,opened=0','id=1,opened=1']
                and 2 <= len(fragments) <= 4 and fragments[1][2] == 4_000_000_000
                and admitted[-1][4] > fragments[1][2], 'natural 4s split window missed')


def inspect(root, ffprobe, ffmpeg, phase, capture_rejected=False, track_retention=False, window=None):
    require(not track_retention or capture_rejected, 'track retention requires independent readback')
    def log(name):
        p = root / name
        require(p.stat().st_size <= 8*1024*1024, 'log bounds')
        return p.read_text(encoding='utf-8-sig').splitlines()
    worker = log('worker.stderr')
    source = log('server.stdout')
    require(worker.count('C545D_NATIVE_TRACK_STALL_DRAIN,mask=4,eos_and_queues_ok=1,recoverable=0,publication=0') == 1, 'safe drain')
    _, admitted, fragments = evidence(source, worker, generation=3)
    expected, video_fragments, ids = video_evidence(worker, exact=True, generation=3)
    if window:
        require(phase in (7,9) and capture_rejected and track_retention == (window == 'after'),
                'fault window scope')
        fault_window(worker, window, admitted, fragments)
    stages = stage_report(worker, ids)
    print('C545D_FAULT_STAGE_REPORT,' + json.dumps(dict(phase=phase,stages=stages,publication=0)),flush=True)
    require(len(fragments) == len(video_fragments), 'fragment census')
    require(worker.count(f'C545D_NATIVE_STALL_FIXTURE,track=2,mask=4,closed={len(fragments)},pass=1') == 1, 'fault classification')
    split_covered = len(fragments) == 1 if phase == 8 else 2 <= len(fragments) <= 4
    require(1 <= len(fragments) <= 4, 'fragment count bounds')
    timing = fragment_timing_report(fragments, video_fragments)
    adjacent = all(r['adjacency_delta_ns'] == 0 for r in timing)
    print('C545D_FAULT_FRAGMENT_TIMING,' + json.dumps(dict(phase=phase, adjacent=int(adjacent),
          fragments=timing,normal_av_pass=0,publication=0)),flush=True)
    end, out, coverage, boundary_rows = inspect_fragments(root, ffprobe, ffmpeg, admitted, fragments)
    print('C545D_FAULT_SPLIT_COVERAGE,' + json.dumps(dict(phase=phase,split_covered=int(split_covered),
          fragments=coverage,normal_av_pass=0,publication=0)),flush=True)
    boundaries = cross_fragment_report(boundary_rows)
    print('C545D_FAULT_CROSS_FRAGMENT,' + json.dumps(dict(phase=phase,
          coordinate='nominal_offset_plus_local_decoded_pts',boundaries=boundaries,
          normal_av_pass=0,publication=0)),flush=True)
    reports=report_edit_list_provenance(root,ffprobe,phase,fragments,boundary_rows,admitted) if track_retention and phase in (7,9) else []
    candidate = False
    if len(fragments) >= 2:
        try:
            candidate = track_continuity_candidate(fragments, boundary_rows)
            reason = None
        except ValueError as exc:
            candidate, reason = False, str(exc)
        print('C545D_TRACK_CONTINUITY_CANDIDATE,' + json.dumps(dict(phase=phase,
              candidate=int(candidate), reason=reason, normal_av_pass=0, publication=0)), flush=True)
    audit = dict(phase=phase, audio_admitted=len(admitted), last_audio_end_ns=end,
        video_admitted=expected, fragments=out, empty_tail_frames=sum(r['video_frames'] for r in out if r['audio_frames']==0),
        normal_av_pass=0, publication=0, recovery=0)
    reasons = rejection_reasons(split_covered, adjacent, out, stages)
    # Opt-in hosted fault retention only: exact decoded continuity explains
    # the sole aggregate metadata rejection. No ordinary A/V qualification.
    alternate = (track_retention and phase in (7,9) and candidate
                 and reasons == ['fragment span adjacency'])
    if not alternate and track_retention and phase in (7,9) and reasons==['fragment span adjacency']:
        try:
            proof=edit_retention_candidate(reports,fragments,boundary_rows,out,admitted)
        except (ValueError,KeyError,TypeError,IndexError) as exc:
            print('C545D_FAULT_EDIT_RETENTION_REJECT,'+str(exc),flush=True)
        else:
            alternate=True
            audit['track_continuity_retention']=2
            audit['edit_rounding']=proof
            print('C545D_FAULT_EDIT_RETENTION_PROOF,'+json.dumps(proof),flush=True)
    if alternate:
        audit.setdefault('track_continuity_retention',1)
        print('C545D_FAULT_TRACK_RETENTION_ALTERNATE,strict_aggregate_pass=0,normal_av_pass=0,publication=0',flush=True)
    if capture_rejected and reasons and not alternate:
        rejected = record_rejected(root,audit,timing,boundaries,stages,reasons)
        print('C545D_FAULT_REJECTED_EVIDENCE,'+json.dumps(rejected),flush=True)
    if window == 'before':
        # Keep the strict rejection and never create a qualified manifest here.
        require(reasons == ['split coverage'] and not boundaries, 'unexpected pre-split rejection')
        tracks = boundary_rows[0][1]
        for rows in tracks.values():
            require(rows and all(a[1] == b[0] for a,b in zip(rows, rows[1:])),
                    'pre-split track discontinuity')
        require(tracks['video'][0][0] == 0 and tracks['video'][-1][1] < 4 and
                tracks['audio'][-1][1] >= Fraction(end, 10**9), 'pre-split decoded extent')
        print('C545D_P2F_BEFORE_ONLY,strict_split_pass=0,publication=0', flush=True)
        return None
    if window == 'after':
        require((candidate or audit.get('track_continuity_retention') == 2) and
                out[1]['admitted_audio_intersections'] > 0 and out[1]['audio_frames'] > 0 and
                (phase == 9 or not audit['empty_tail_frames']), 'post-split track evidence')
        last = next(Fraction(offset, 10**9) + t['audio'][-1][1]
                    for offset,t in reversed(boundary_rows) if t['audio'])
        require(last >= Fraction(end, 10**9), 'post-split admitted audio end')
    # The original acceptance gates are unchanged. A rejected-evidence
    # record is NOT a successful candidate manifest.
    require(split_covered, 'split coverage')
    require(adjacent or alternate, 'fragment span adjacency')
    require(not any(r['status'] == 'empty_audio_unresolved' for r in out), 'unresolved empty audio')
    print('C545D_FAULT_TAIL_LIVE_AUDIT,' + json.dumps(audit), flush=True)
    require(not any(r['missing'] or r['extra'] for r in stages), 'stage ID coverage')
    return audit

def window_selftest():
    prefix = 'C545D_NATIVE_GATE_FRAGMENT,generation=3,'
    events = [prefix + e for e in ('id=0,opened=1','id=0,opened=0','id=1,opened=1')]
    cut = ['C545D_NATIVE_STALL_INJECTED,track=2',
           'C545D_AUDIO_OWNER_DEFICIT,missing=2,admitted=11,retry=0',
           'C545D_NATIVE_STALL_PREDICATES,track=2,session_failed=1,recoverable=0,'
           'input_null=1,output_null=1,guarded=0,publication=0']
    parts = [(3,0,0), (3,1,4_000_000_000)]
    audio = [(3,0,0,0,4_040_000_000)]
    fault_window(events[:1]+cut, 'before', audio, parts[:1])
    fault_window(events+cut, 'after', audio, parts)
    for rows,window,pcm,fs in (
            (events+cut,'before',audio,parts[:1]),
            (events[:2]+cut+events[2:],'after',audio,parts),
            (events+cut,'after',[(3,0,0,0,4_000_000_000)],parts),
            (events+cut,'after',audio,[parts[0],(3,1,2_000_000_000)]),
            (events+cut[1:2]+cut[:1]+cut[2:],'after',audio,parts),
            (events+cut[:1]+cut[2:],'after',audio,parts)):
        try:
            fault_window(rows, window, pcm, fs)
        except ValueError:
            continue
        raise AssertionError('invalid fault window accepted')
    print('C545D_P2F_WINDOW_SELFTEST_PASS,positive=2,negative=6,publication=0')


def selftest():
    window_selftest()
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
    assert decoded_interval([dict(pts=0,duration=1),dict(pts=2,pkt_duration=1)], Fraction(1,15), 'video') == (0,Fraction(1,5),Fraction(1,15),0)
    assert decoded_interval([dict(pts=0,nb_samples=1024),dict(pts=512,nb_samples=1024)],
                            Fraction(1,48000), 'audio')[3] == Fraction(512,48000)
    for frames, tb, kind in (([dict(pts=0,nb_samples=0)],Fraction(1,48000),'audio'),
                             ([dict(pts=1,duration=1),dict(pts=1,duration=1)],Fraction(1,15),'video'),
                             ([dict(pts=0,duration=2)],Fraction(1,15),'video')):
        try:
            decoded_interval(frames,tb,kind)
        except ValueError:
            continue
        raise AssertionError('invalid decoded interval accepted')
    q = Fraction
    assert media_coverage([(q(0),q(4))],[]) == dict(video_ns=4000000000,audio_ns=0,
        common_ns=0,video_only_ns=4000000000,audio_only_ns=0)
    assert media_coverage([(q(0),q(4))],[(q(1),q(2)),(q(3),q(4))])['video_only_ns']==2000000000
    assert media_coverage([(q(0),q(2)),(q(1),q(3))],[(q(-1),q(1)),(q(1),q(4))]) == dict(
        video_ns=3000000000,audio_ns=5000000000,common_ns=3000000000,video_only_ns=0,audio_only_ns=2000000000)
    assert media_coverage([(q(0),q(1)),(q(2),q(3))],[(q(1),q(2))])['common_ns']==0
    for rows in ([(q(1),q(1))],[(q(2),q(3)),(q(0),q(1))]):
        try:
            media_coverage(rows,[])
        except ValueError:
            continue
        raise AssertionError('invalid coverage accepted')
    # Boundary endpoint and exact intersection are distinct from nominal duration.
    def br(a, b, off=4_000_000_000):
        return cross_fragment_report([(0,dict(video=[(q(0),q(4))],audio=a)),
            (off,dict(video=[(q(0),q(4))],audio=b))])[0]
    assert br([(q(0),q(4))],[(q(0),q(4))])['audio']['endpoint_delta_ns']==0
    assert br([(q(0),q(4)+q(1,100))],[(q(0),q(4))])['audio']['overlap_ns']==10_000_000
    assert br([(q(0),q(4)-q(1,100))],[(q(0),q(4))])['audio']['endpoint_delta_ns']==10_000_000
    assert br([(q(0),q(4))],[])['audio']['endpoint_delta_ns'] is None
    assert br([(q(0),q(4)),(q(5),q(6))],[(q(0),q(1))])['audio']['overlap_ns']==0
    for a,b,off in (([(q(1),q(0))],[],4_000_000_000),([],[],0)):
        try:
            br(a,b,off)
        except ValueError:
            continue
        raise AssertionError('invalid cross-fragment evidence accepted')
    print('C545D_FAULT_CROSS_FRAGMENT_SELFTEST_PASS,positive=5,negative=2,publication=0')
    stage_lines = []
    for stage,track,side in ((0,0,0),(0,1,1),(1,0,0),(1,1,1),(2,2,0),(2,2,1)):
        stage_lines += [f'C545D_STAGE_ID_CENSUS,stage={stage},track={track},side={side},total=2,unique=2,repeats=0,invalid=0,overflow=0',
                        f'C545D_STAGE_ID_COUNTS,stage={stage},track={track},side={side},counts=0:1;2:1;']
    assert all(not r['missing'] and not r['extra'] for r in stage_report(stage_lines,[[0,2],[0,2]]))
    changed = list(stage_lines)
    changed[-1] = changed[-1].replace('2:1;', '3:1;')
    assert stage_report(changed,[[0,2],[0,2]])[-1]['missing']==[2]
    for invalid in (stage_lines[:-1], stage_lines+[stage_lines[0]],
                    [stage_lines[0].replace('overflow=0','overflow=1')]+stage_lines[1:]):
        try:
            stage_report(invalid,[[0,2],[0,2]])
        except ValueError:
            continue
        raise AssertionError('invalid stage evidence accepted')
    for delta in (0, -10666666, -18246090, 10000000):
        fs = [(3,0,0,4000000000-delta,0),(3,1,4000000000,4133333333,0)]
        vs = [(i,o,d) for _,i,o,d,_ in fs]
        assert fragment_timing_report(fs,vs)[1]['adjacency_delta_ns'] == delta
    fs = [(3,0,0,4000000000,0),(3,1,4000000000,100000000,0)]
    for vs in ([(0,0,4000000000)], [(0,0,4000000000),(1,4000000001,100000000)],
               [(0,0,4000000000),(0,4000000000,100000000)]):
        try:
            fragment_timing_report(fs,vs)
        except ValueError:
            continue
        raise AssertionError('inconsistent fragment identity accepted')
    for fs in ([(3,0,1,4000000000,0)], [(3,0,0,4000000000,0),(3,1,0,100000000,0)]):
        try:
            fragment_timing_report(fs,[(i,o,d) for _,i,o,d,_ in fs])
        except ValueError:
            continue
        raise AssertionError('invalid fragment ordering accepted')
    print('C545D_FAULT_FRAGMENT_TIMING_SELFTEST_PASS,positive=4,negative=5,publication=0')
    print('C545D_FAULT_TAIL_LIVE_SELFTEST_PASS,positive=14,negative=11,publication=0')

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--selftest', action='store_true')
    p.add_argument('--phase', type=int, choices=(7,8,9), default=9)
    p.add_argument('--p2-window', choices=('before','after'))
    p.add_argument('--candidate-manifest', action='store_true')
    p.add_argument('--track-continuity-retention', action='store_true')
    p.add_argument('--ffprobe', default='ffprobe')
    p.add_argument('--ffmpeg', default='ffmpeg')
    p.add_argument('root', nargs='?')
    a = p.parse_args()
    if a.selftest:
        selftest()
        rejected_selftest()
        track_continuity_selftest()
    else:
        if not a.root:
            p.error('synthetic fixture root required')
        root = pathlib.Path(a.root)
        audit = inspect(root, a.ffprobe, a.ffmpeg, a.phase, capture_rejected=a.candidate_manifest,
                        track_retention=a.track_continuity_retention, window=a.p2_window)
        if audit is None:
            raise SystemExit(3)  # F1 only, strict split gate rejected
        if a.candidate_manifest:
            # Caller only enables this after both independent readbacks
            # succeeded in the same quiescent synthetic fixture directory.
            from c545d_fault_manifest_candidate_ci import record, NAME, digest
            result = record(root, audit, audio_rc=0, video_rc=0, audit_rc=0)
            require(json.loads((root / NAME).read_text(encoding='utf-8')) == result, 'manifest readback')
            require(all(digest(root / r['name'])==r['sha256'] for r in result['fragments']), 'media preservation')
            try:
                record(root, audit, audio_rc=0, video_rc=0, audit_rc=0)
            except FileExistsError:
                pass
            else:
                raise ValueError('manifest overwrite permitted')
            require(json.loads((root / NAME).read_text(encoding='utf-8')) == result and
                    all(digest(root / r['name'])==r['sha256'] for r in result['fragments']) and
                    not list(root.glob('.fault-media-*')), 'exclusive manifest preservation')
            print(f'C545D_FAULT_MANIFEST_LIVE_PASS,phase={a.phase},files={len(result["fragments"])},publication=0',flush=True)
