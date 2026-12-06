"""CI-only private fault-media manifest prototype. No production disposition."""
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile

LIMIT = 64 * 1024 * 1024  # finite hosted fixtures, not a production limit
NAME = 'fault-media.candidate.json'


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def digest(path):
    require(path.is_file() and not path.is_symlink(), 'regular fixture file')
    require(0 < path.stat().st_size <= LIMIT, 'fixture size')
    return hashlib.sha256(path.read_bytes()).hexdigest()


def coverage(row):
    """Persist measured decoded intervals, not inferred stream presence.
    Bounds are for this short CI fixture only, not normal A/V qualification."""
    def span(value):
        keys = {'first_ns', 'end_ns', 'internal_gap_ns', 'internal_overlap_ns'}
        require(isinstance(value, dict) and set(value) == keys, 'decoded span schema')
        require(all(type(value[k]) is int and 0 <= value[k] <= 60_000_000_000 for k in keys), 'decoded span range')
        require(value['first_ns'] < value['end_ns'], 'decoded span order')
        require(all(value[k] <= value['end_ns']-value['first_ns'] for k in ('internal_gap_ns','internal_overlap_ns')), 'decoded span continuity')
        return dict(value)
    video = span(row.get('decoded_video'))
    audio = span(row.get('decoded_audio')) if row['audio_frames'] else None
    require(row['audio_frames'] or row.get('decoded_audio') is None, 'empty audio span')
    intersections = row.get('admitted_audio_intersections')
    require(type(intersections) is int and 0 <= intersections <= 2048 and (row['audio_frames'] or intersections == 0), 'audio admission intersections')
    delta = video['end_ns']-audio['end_ns'] if audio else None
    require('decoded_endpoint_delta_ns' in row and row['decoded_endpoint_delta_ns'] == delta and
            (delta is None or type(row['decoded_endpoint_delta_ns']) is int), 'decoded endpoint delta')
    tail = max(0, video['end_ns']-max(video['first_ns'], audio['end_ns'])) if audio else video['end_ns']-video['first_ns']
    return dict(decoded_video=video, decoded_audio=audio, admitted_audio_intersections=intersections,
                decoded_endpoint_delta_ns=delta, video_after_audio_end_ns=tail)

def verify_edit_rounding(proof, row):
    # Only the initial empty edit followed by unshifted AAC media.
    # All comparisons are integer cross-products; <=1 ns is conversion only.
    require(isinstance(proof,dict) and set(proof)=={'movie_timescale','empty_ticks','media_ticks','first_admitted_audio_ns'}, 'edit proof schema')
    scale, empty, media, first = (proof[k] for k in ('movie_timescale','empty_ticks','media_ticks','first_admitted_audio_ns'))
    require(all(type(x) is int for x in (scale,empty,media,first)) and scale==3000 and
            0<=empty<=3000 and 0<media<=90000 and 0<=first<10**9 and (empty>0 or first==0), 'edit proof bounds')
    require(empty == (2*first*scale+10**9)//(2*10**9), 'edit rounding')
    v,a=row['decoded_video'],row['decoded_audio']
    require(row['offset_ns']==0 and a is not None and v['first_ns']==0 and
            a['end_ns']>v['end_ns'], 'edit scope')
    require(abs(a['first_ns']*scale-empty*10**9)<=scale and
            abs(a['end_ns']*scale-(empty+media)*10**9)<=scale and
            abs((row['duration_ns']-first)*scale-media*10**9)<=scale, 'edit endpoints')
    return dict(proof)


def record(root, audit, *, audio_rc, video_rc, audit_rc):
    """Trusted, quiescent synthetic fixture directory; no concurrent writers.

    Return codes must come from the same run as audit. The audit is NOT a
    signature or proof of normal A/V. Never rename, delete or rewrite MP4s.
    """
    root = Path(root)
    require(root.is_dir() and not root.is_symlink(), 'private fixture root')
    require((audio_rc, video_rc, audit_rc) == (0, 0, 0), 'independent gates')
    require(all(type(audit.get(k)) is int and audit[k] == 0 for k in
                ('normal_av_pass', 'publication', 'recovery')), 'nonpublication scope')
    phase = audit.get('phase', 9)  # original phase9 audit omitted phase
    require(type(phase) is int and phase in (7, 8, 9), 'fixture phase')
    rows = audit.get('fragments')
    require(isinstance(rows, list) and (len(rows) == 1 if phase == 8 else 2 <= len(rows) <= 4), 'fragment count')
    end = audit.get('last_audio_end_ns')
    require(type(end) is int and 0 < end <= 30_000_000_000, 'admission end')
    names = [f'segment-{i:010d}.mp4' for i in range(len(rows))]
    require(sorted(p.name for p in root.glob('*.mp4')) == names, 'file census')
    mode = audit.get('track_continuity_retention', 0)
    require(type(mode) is int and mode in (0,1,2) and (not mode or phase in (7,9)), 'track retention scope')
    offset = 0
    earlier_audio = False
    previous = None
    nonadjacent = False
    records = []
    last_audio = None
    suffix = False
    require((mode == 2) == ('edit_rounding' in audit), 'edit retention scope')
    for i, (row, name) in enumerate(zip(rows, names)):
        start = row.get('offset_ns')
        require(row.get('id') == i and type(start) is int and 0 <= start < 30_000_000_000
                and ((start == offset) if not mode else
                     (start == 0 if i == 0 else start > previous['offset_ns'])), 'fragment identity')
        if mode:
            nonadjacent |= start != offset
            offset = start
        duration = row.get('duration_ns')
        require(type(duration) is int and 0 < duration <= 30_000_000_000, 'fragment duration')
        vf, af = row.get('video_frames'), row.get('audio_frames')
        require(type(vf) is int and 0 < vf <= 330 and type(af) is int and 0 <= af <= 2048, 'frame inventory')
        status = row.get('status')
        if af:
            require(status == 'av_present_unqualified', 'A/V classification')
        else:
            require(earlier_audio and end <= offset and status == 'empty_audio_after_last_admitted_end', 'unresolved empty audio')
        sha = row.get('sha256')
        require(isinstance(sha, str) and re.fullmatch('[0-9a-f]{64}', sha) is not None and digest(root / name) == sha, 'media digest')
        records.append(dict(id=i, name=name, offset_ns=offset, duration_ns=duration,
                            video_frames=vf, audio_frames=af, observed_status=status, sha256=sha, **coverage(row)))
        if mode:
            current = records[-1]
            v, a = current['decoded_video'], current['decoded_audio']
            require(v['first_ns'] == offset and
                    all(t['internal_gap_ns'] == t['internal_overlap_ns'] == 0 for t in (v,a) if t is not None),
                    'track continuity inventory')
            if mode == 2:
                if i == 0:
                    verify_edit_rounding(audit['edit_rounding'], current)
                else:
                    require(abs(max(v['end_ns'],a['end_ns'] if a else 0)-(offset+duration))<=1, 'aggregate end unexplained')
                if previous is not None:
                    require(previous['decoded_video']['end_ns']==v['first_ns'], 'video boundary')
                if a is None:
                    require(last_audio is not None and end<=offset and end<=last_audio['end_ns'] and
                            last_audio['end_ns']<=offset and current['admitted_audio_intersections']==0, 'empty terminal suffix')
                    suffix = True
                else:
                    require(not suffix and (last_audio is None or last_audio['end_ns']==a['first_ns']), 'audio boundary')
                    last_audio = a
            else:
                require(a is not None, 'track continuity inventory')
                require(abs(max(v['end_ns'],a['end_ns'])-(offset+duration)) <= 1, 'aggregate end unexplained')
                if previous is not None:
                    require(all(previous[k]['end_ns'] == current[k]['first_ns']
                                for k in ('decoded_video','decoded_audio')), 'track boundary')
            previous = current
        offset += duration
        earlier_audio |= af > 0
    if mode:
        require(nonadjacent and end <= (last_audio if mode==2 else previous['decoded_audio'])['end_ns'], 'track retention evidence')
    manifest = dict(schema=4 if mode==2 else (3 if mode else 2), scope='hosted_fixture_only', phase=phase, generation=3,
                    status='private_fault_candidate', normal_av_pass=0, publication=0, recovery=0,
                    last_audio_end_ns=end, fragments=records)
    if mode:
        manifest['track_continuity_retention'] = mode
    if mode==2:
        manifest['edit_rounding'] = dict(audit['edit_rounding'])
    data = (json.dumps(manifest, sort_keys=True, separators=(',', ':'))+'\n').encode('utf-8')
    temp = None
    try:
        with tempfile.NamedTemporaryFile(dir=root, prefix='.fault-media-', delete=False) as out:
            temp = Path(out.name)
            out.write(data)
            out.flush()
            os.fsync(out.fileno())
        for row in records:
            require(digest(root / row['name']) == row['sha256'], 'media changed before commit')
        # Same-directory hard link is an exclusive name creation. No overwrite
        # fallback. Failure on unsupported filesystems leaves media untouched.
        os.link(temp, root / NAME)
    finally:
        if temp is not None:
            temp.unlink()
    return manifest


def selftest():
    import copy
    import unittest
    class Controls(unittest.TestCase):
        def setUp(self):
            self.tmp = tempfile.TemporaryDirectory()
            self.addCleanup(self.tmp.cleanup)
            self.root = Path(self.tmp.name)
            self.media = [b'synthetic-a', b'synthetic-b']  # not MP4/decode tests
            rows = []
            for i, data in enumerate(self.media):
                (self.root / f'segment-{i:010d}.mp4').write_bytes(data)
                rows.append(dict(id=i, offset_ns=i*4_000_000_000, duration_ns=4_000_000_000,
                    video_frames=60, audio_frames=142 if i == 0 else 0,
                    status='av_present_unqualified' if i == 0 else 'empty_audio_after_last_admitted_end',
                    sha256=hashlib.sha256(data).hexdigest(),
                    decoded_video=dict(first_ns=i*4_000_000_000,end_ns=(i+1)*4_000_000_000,internal_gap_ns=0,internal_overlap_ns=0),
                    decoded_audio=dict(first_ns=0,end_ns=3_000_000_000,internal_gap_ns=0,internal_overlap_ns=0) if i == 0 else None,
                    admitted_audio_intersections=142 if i == 0 else 0,
                    decoded_endpoint_delta_ns=1_000_000_000 if i == 0 else None))
            self.audit = dict(phase=9, normal_av_pass=0, publication=0, recovery=0,
                              last_audio_end_ns=3_000_000_000, fragments=rows)
        def run_record(self, **kw):
            args = dict(audio_rc=0, video_rc=0, audit_rc=0); args.update(kw)
            return record(self.root, self.audit, **args)
        def assert_media(self):
            for i, data in enumerate(self.media):
                self.assertEqual((self.root / f'segment-{i:010d}.mp4').read_bytes(), data)
            self.assertFalse(list(self.root.glob('.fault-media-*')))
        def test_success(self):
            result = self.run_record()
            self.assertEqual(json.loads((self.root / NAME).read_text()), result)
            self.assertEqual(result['publication'], 0)
            self.assert_media()
        def test_existing_manifest(self):
            (self.root / NAME).write_bytes(b'prior')
            with self.assertRaises(FileExistsError): self.run_record()
            self.assertEqual((self.root / NAME).read_bytes(), b'prior')
            self.assert_media()
        def test_failed_gates(self):
            for k in ('audio_rc','video_rc','audit_rc'):
                with self.assertRaises(ValueError): self.run_record(**{k: 1})
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_unresolved(self):
            self.audit['last_audio_end_ns'] = 4_000_000_001
            with self.assertRaises(ValueError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_wrong_digest(self):
            self.audit['fragments'][1]['sha256'] = '0'*64
            with self.assertRaises(ValueError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_extra_file(self):
            (self.root / 'unexpected.mp4').write_bytes(b'extra')
            with self.assertRaises(ValueError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_false_publication(self):
            self.audit['publication'] = 1
            with self.assertRaises(ValueError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_single_fragment(self):
            (self.root / 'segment-0000000001.mp4').unlink(); self.media.pop()
            self.audit['phase'] = 8; self.audit['fragments'].pop()
            self.assertEqual(self.run_record()['status'], 'private_fault_candidate')
            self.assert_media()
        def test_coverage_preserved(self):
            result = self.run_record()
            self.assertEqual(result['schema'], 2)
            self.assertEqual([x['video_after_audio_end_ns'] for x in result['fragments']], [1_000_000_000,4_000_000_000])
            self.assert_media()
        def test_wrong_coverage(self):
            self.audit['fragments'][0]['decoded_endpoint_delta_ns'] += 1
            with self.assertRaises(ValueError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_empty_audio_intersection(self):
            self.audit['fragments'][1]['admitted_audio_intersections'] = 1
            with self.assertRaises(ValueError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def track_fixture(self):
            self.audit['track_continuity_retention'] = 1
            self.audit['last_audio_end_ns'] = 7_500_000_000
            a,b = self.audit['fragments']
            a['duration_ns'] = 4_010_666_666
            a['decoded_audio']['end_ns'] = 4_010_666_667
            a['decoded_endpoint_delta_ns'] = -10_666_667
            b.update(audio_frames=160,status='av_present_unqualified',admitted_audio_intersections=80,
                     decoded_audio=dict(first_ns=4_010_666_667,end_ns=7_600_000_000,
                                        internal_gap_ns=0,internal_overlap_ns=0),
                     decoded_endpoint_delta_ns=400_000_000)
        def test_track_retention(self):
            self.track_fixture()
            result = self.run_record()
            self.assertEqual(result['schema'],3)
            self.assertEqual(result['fragments'][1]['offset_ns'],4_000_000_000)
            self.assert_media()
        def test_track_retention_rejects_discontinuity(self):
            self.track_fixture()
            baseline=copy.deepcopy(self.audit)
            for mutate in (
                lambda x: x['fragments'][1]['decoded_audio'].__setitem__('first_ns',4_010_687_500),
                lambda x: x['fragments'][1]['decoded_audio'].__setitem__('first_ns',4_010_645_833),
                lambda x: x['fragments'][0].__setitem__('duration_ns',4_010_666_664),
                lambda x: x['fragments'][1]['decoded_video'].__setitem__('internal_gap_ns',1),
                lambda x: x.__setitem__('track_continuity_retention',0),
                lambda x: x.__setitem__('last_audio_end_ns',7_600_000_001)):
                self.audit=copy.deepcopy(baseline)
                mutate(self.audit)
                with self.assertRaises(ValueError): self.run_record()
                self.assertFalse((self.root / NAME).exists()); self.assert_media()
        def test_observed_edit_rounding(self):
            self.track_fixture()
            self.audit.update(track_continuity_retention=2,last_audio_end_ns=7606183543,
                edit_rounding=dict(movie_timescale=3000,empty_ticks=19,media_ticks=12032,first_admitted_audio_ns=6183543))
            a,b=self.audit['fragments']
            a.update(duration_ns=4016850209,decoded_endpoint_delta_ns=-17000000)
            a['decoded_audio'].update(first_ns=6333333,end_ns=4017000000)
            b['decoded_audio'].update(first_ns=4017000000,end_ns=7643666667)
            b['decoded_endpoint_delta_ns']=356333333
            data=b'synthetic-c'
            self.media.append(data)
            (self.root/'segment-0000000002.mp4').write_bytes(data)
            self.audit['fragments'].append(dict(id=2,offset_ns=8000000000,duration_ns=200000000,
                video_frames=3,audio_frames=0,status='empty_audio_after_last_admitted_end',
                sha256=hashlib.sha256(data).hexdigest(),admitted_audio_intersections=0,
                decoded_video=dict(first_ns=8000000000,end_ns=8200000000,internal_gap_ns=0,internal_overlap_ns=0),
                decoded_audio=None,decoded_endpoint_delta_ns=None))
            baseline=copy.deepcopy(self.audit)
            for mutate in (
                lambda x:x['edit_rounding'].__setitem__('empty_ticks',20),
                lambda x:x['edit_rounding'].__setitem__('first_admitted_audio_ns',6183546),
                lambda x:x['fragments'][1]['decoded_audio'].__setitem__('first_ns',4017020833),
                lambda x:x['fragments'][2].__setitem__('admitted_audio_intersections',1),
                lambda x:x.__setitem__('last_audio_end_ns',8000000001)):
                self.audit=copy.deepcopy(baseline);mutate(self.audit)
                with self.assertRaises(ValueError):self.run_record()
                self.assertFalse((self.root/NAME).exists())
            self.audit=copy.deepcopy(baseline)
            self.audit['edit_rounding'].update(empty_ticks=0,first_admitted_audio_ns=0)
            a,b=self.audit['fragments'][:2]
            a.update(duration_ns=4010666666,decoded_endpoint_delta_ns=-10666667)
            a['decoded_audio'].update(first_ns=0,end_ns=4010666667)
            b['decoded_audio'].update(first_ns=4010666667,end_ns=7637333333)
            b['decoded_endpoint_delta_ns']=362666667
            self.assertEqual(self.run_record()['schema'],4)
            (self.root/NAME).unlink()
            self.audit=baseline
            self.assertEqual(self.run_record()['schema'],4)
            self.assert_media()
        def test_link_error(self):
            from unittest.mock import patch
            with patch('os.link', side_effect=OSError('injected link failure')):
                with self.assertRaises(OSError): self.run_record()
            self.assertFalse((self.root / NAME).exists()); self.assert_media()
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(Controls)
    if not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful():
        raise SystemExit(1)


if __name__ == '__main__':
    selftest()
