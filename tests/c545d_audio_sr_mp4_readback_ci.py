"""Audio-only MP4 comparison; marker identity, not AAC PCM equality.
Actual receiver-derived reference intervals, separate generated marker content."""
import argparse
import array
import json
from pathlib import Path
import re
import subprocess
import sys
import c545d_audio_admitted_readback_ci as audio
from c545d_audio_marker_oracle_ci import audit

def main():
    p = argparse.ArgumentParser()
    p.add_argument('negative', type=Path)
    p.add_argument('positive', type=Path)
    p.add_argument('--ffmpeg', required=True)
    p.add_argument('--ffprobe', required=True)
    a = p.parse_args()
    valid = True
    for direction, root in (('backward', a.negative), ('forward', a.positive)):
        lines = (root / 'worker.txt').read_text(encoding='utf-8-sig').splitlines()
        for track, name in enumerate(('control', 'fault')):
            rows = [tuple(map(int, m.groups())) for line in lines
                    if (m := re.fullmatch(r'C545D_SR_MP4_INPUT,track=(\d+),id=(\d+),pts_ns=(\d+),duration_ns=(\d+),publication=0', line))
                    and int(m[1]) == track]
            if ([r[1] for r in rows] != list(range(45,125)) or
                lines.count(f'C545D_SR_MP4_CLOSED,track={track},pass=1,publication=0') != 1):
                raise ValueError('input census or EOS')
            steps = [b[2]-x[2] for x,b in zip(rows,rows[1:])]
            want = (27889000 if direction == 'backward' else 52111000) if track else 40000000
            if rows[0][2] != 0 or any(abs(d-(want if i==118 else 40000000))>3 for i,d in zip(range(46,125),steps)):
                raise ValueError('input reference interval')
            folder = root / name
            samples, counts, overlaps = audio.read_parts(folder, [(1,0,0,1,1)], a.ffprobe, a.ffmpeg)
            raw = subprocess.check_output([a.ffmpeg,'-nostdin','-v','error','-xerror','-i',
                str(folder / 'segment-0000000000.mp4'),'-map','0:a:0','-f','s16le','-ac','1','-ar','48000','pipe:1'], timeout=30)
            pcm = array.array('h')
            pcm.frombytes(raw)
            if sys.byteorder != 'little':
                pcm.byteswap()
            seq = audit(pcm, list(range(45,125)), audio.ANCHOR)
            admitted = [(1,j,1,i,pts,dur) for j,(_,i,pts,dur) in enumerate(rows)]
            timing = audio.inspect_windows(admitted, samples)
            holes = max(samples)-min(samples)+1-len(samples) if samples else -1
            content_ok = seq['sequence_match'] == 1
            timeline_ok = overlaps == 0 and holes == 0 and timing['matched'] == len(rows)
            print('C545D_SR_MP4_READBACK,'+json.dumps(dict(direction=direction,track=name,
                decoded_samples=counts,content_order_pass=int(content_ok),mapped_timeline_pass=int(timeline_ok),
                overlaps=overlaps,holes=holes,sequence=seq,mapped=timing,physical_sync_proof=0,publication=0)),flush=True)
            valid = valid and content_ok and (track != 0 or timeline_ok)
    # Fault timing result is a separate observation, not waived acceptance.
    if not valid:
        return 3
    return 0

if __name__ == '__main__':
    sys.exit(main())
