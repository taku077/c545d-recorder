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
    offset = 0
    earlier_audio = False
    records = []
    for i, (row, name) in enumerate(zip(rows, names)):
        require(row.get('id') == i and row.get('offset_ns') == offset, 'fragment identity')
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
                            video_frames=vf, audio_frames=af, observed_status=status, sha256=sha))
        offset += duration
        earlier_audio |= af > 0
    manifest = dict(schema=1, scope='hosted_fixture_only', phase=phase, generation=3,
                    status='private_fault_candidate', normal_av_pass=0, publication=0, recovery=0,
                    last_audio_end_ns=end, fragments=records)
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
                    sha256=hashlib.sha256(data).hexdigest()))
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
