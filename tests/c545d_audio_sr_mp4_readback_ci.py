"""Audio-only MP4 comparison; marker identity, not AAC PCM equality.
Actual receiver-derived reference intervals, separate generated marker content."""
import argparse
import array
import hashlib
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
        control = None
        names = ('control', 'fault', 'fault-discont') if direction == 'forward' else ('control', 'fault')
        if direction == 'forward' and sum(bool(re.fullmatch(r'C545D_SR_MP4_FORWARD_DISCONT,id=118,ref_delta_ns=(5211099[7-9]|5211100[0-3]),payload_unchanged=1,pts_unchanged=1,publication=0',x)) for x in lines)!=1:
            raise ValueError('positive discontinuity flag evidence')
        for track, name in enumerate(names):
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
            frames = json.loads(subprocess.check_output([a.ffprobe,'-v','error','-select_streams','a:0',
                '-show_frames','-show_entries','frame=pts,nb_samples','-of','json',
                str(folder / 'segment-0000000000.mp4')], timeout=30))['frames']
            frame_times = [(int(x['pts']), int(x['nb_samples'])) for x in frames]
            if not frame_times or sum(n for _,n in frame_times) != counts[0] or len(raw) != 2*counts[0]:
                raise ValueError('independent frame and PCM census')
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
            # Fixed input sample-index comparison, never optimize or fit an
            # anchor using the fault. Exact equality here is BETWEEN decoded
            # AAC outputs, not equality to the original lossless input.
            edge = rows[73][2] - 73*40000000
            last_at = audio.index(rows[-1][2]) + audio.ANCHOR + 480
            last_required = last_at + 954
            last_window_missing = sum(pos not in samples for pos in range(last_at,last_at+960,6))
            print('C545D_SR_MP4_EXTENT,'+json.dumps(dict(direction=direction,track=name,
                source_edge_shift_ns=edge,first_sample=min(samples),last_sample=max(samples),
                last_required_sample=last_required,last_window_missing_points=last_window_missing,
                decoded_pcm_sha256=hashlib.sha256(raw).hexdigest(),
                first_frame_pts=frame_times[0][0],last_frame_pts=frame_times[-1][0],
                frame_count=len(frame_times),publication=0)),flush=True)
            if track == 0:
                control = (pcm,frame_times)
            else:
                baseline,base_frames = control
                common = min(len(baseline),len(pcm))
                differences = sum(x!=y for x,y in zip(baseline,pcm))
                identical = len(baseline)==len(pcm) and differences==0
                same_frames = len(base_frames)==len(frame_times)
                pts_delta = [b[0]-x[0] for x,b in zip(base_frames,frame_times)]
                lengths_equal = same_frames and all(x[1]==b[1] for x,b in zip(base_frames,frame_times))
                print('C545D_SR_MP4_CONTROL_COMPARISON,'+json.dumps(dict(direction=direction,track=name,
                    compared_pcm_samples=common,pcm_different=differences,
                    pcm_count_delta=len(pcm)-len(baseline),decoded_outputs_exact=int(identical),
                    frame_count_equal=int(same_frames),frame_lengths_equal=int(lengths_equal),
                    pts_delta_min_samples=min(pts_delta),pts_delta_max_samples=max(pts_delta),
                    pts_changed_frames=sum(d!=0 for d in pts_delta),
                    frame_timeline_equal=int(base_frames==frame_times),
                    physical_sync_proof=0,publication=0)),flush=True)
                if track == 2:
                    # The positive input reference gap is intentional and
                    # is NOT a missing audio block. This separate strict
                    # experimental gate does not change existing gates.
                    # Require preservation of both content and mapped
                    # marker windows, no overlap, exact count and a gap
                    # and final extent matching the input step to one tick.
                    expected = audio.index(edge)
                    extent_delta = max(samples) - max(p+n-1 for p,n in base_frames)
                    candidate = (content_ok and timing['matched']==len(rows)
                        and overlaps==0 and len(pcm)==len(baseline)
                        and abs(holes-expected)<=1 and abs(extent_delta-expected)<=1)
                    print('C545D_SR_MP4_FORWARD_DISCONT_RESULT,'+json.dumps(dict(
                        pass_candidate=int(candidate),expected_gap_samples=expected,
                        measured_gap_samples=holes,extent_delta_samples=extent_delta,
                        marker_content_pass=int(content_ok),mapped_markers=timing['matched'],
                        pcm_count_delta=len(pcm)-len(baseline),
                        physical_sync_proof=0,publication=0)),flush=True)
                    valid = valid and candidate
    # Fault timing result is a separate observation, not waived acceptance.
    if not valid:
        return 3
    return 0

if __name__ == '__main__':
    sys.exit(main())
