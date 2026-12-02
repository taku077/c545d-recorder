"""Bounded synthetic 40 ms audio identity oracle; not production A/V proof."""
import argparse
import array
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

RATE = 8000
BLOCK = 320
SCALE = 6
MAX_IDS = 256
# Two independent 16-way tone bands, below the 8 kHz Nyquist frequency.
BANDS = (tuple(300 + 100*i for i in range(16)),
         tuple(2100 + 100*i for i in range(16)))


def waveform(ids):
    if not 0 < len(ids) <= MAX_IDS or any(type(i) is not int or not 0 <= i < MAX_IDS for i in ids):
        raise ValueError("synthetic ID range")
    return array.array('h', (round(7000*(math.sin(2*math.pi*BANDS[0][i % 16]*j/RATE) +
                                      math.sin(2*math.pi*BANDS[1][i // 16]*j/RATE)))
                              for i in ids for j in range(BLOCK)))


# Only the center 20 ms of each 40 ms block is classified, away from edges.
# Test thresholds are diagnostic, not production acceptance limits.
REF = [[[(math.cos(2*math.pi*f*j/RATE), math.sin(2*math.pi*f*j/RATE))
         for j in range(160)] for f in band] for band in BANDS]


def classify(samples):
    if len(samples) != 160 or sum(x*x for x in samples)/160 < 1000000:
        return None
    digits = []
    for band in REF:
        powers = [sum(x*c for x,(c,s) in zip(samples, tone))**2 +
                  sum(x*s for x,(c,s) in zip(samples, tone))**2 for tone in band]
        order = sorted(range(16), key=powers.__getitem__, reverse=True)
        if powers[order[0]] < 4*max(1, powers[order[1]]):
            return None
        digits.append(order[0])
    return digits[0] + 16*digits[1]


def audit(pcm, expected, start_sample=0):
    if not 0 < len(expected) <= MAX_IDS or len(set(expected)) != len(expected) or any(type(i) is not int or not 0 <= i < MAX_IDS for i in expected):
        raise ValueError("expected unique IDs")
    if type(start_sample) is not int or not 0 <= start_sample <= 4096 or len(pcm) > (MAX_IDS*BLOCK*SCALE + 8192):
        raise ValueError("bounded input or anchor")
    observed = []
    for j in range(len(expected)):
        off = start_sample + (j*BLOCK + 80)*SCALE
        block = pcm[off:off+160*SCALE:SCALE]
        observed.append(classify(block))
    counts = {i: observed.count(i) for i in set(observed) if i is not None}
    return dict(expected=len(expected), matched=sum(a == b for a,b in zip(expected, observed)),
                missing=sorted(set(expected)-set(counts)), duplicates=sorted(i for i,n in counts.items() if n > 1),
                unexpected=sorted(set(counts)-set(expected)), unknown=observed.count(None),
                sequence_match=int(observed == expected), decoded_samples=len(pcm), anchor=start_sample,
                extra_samples=len(pcm)-start_sample-len(expected)*BLOCK*SCALE,
                sample_identity_proof=0, physical_sync_proof=0, publication=0)


def s16le(pcm):
    a = array.array('h', pcm)
    if sys.byteorder != 'little':
        a.byteswap()
    return a.tobytes()


def roundtrip(ids):
    # Independent FFmpeg local control, not the Windows GStreamer graph.
    with tempfile.TemporaryDirectory(prefix='c545d-synthetic-') as d:
        p = Path(d)/'control.m4a'
        cmd = ['ffmpeg','-nostdin','-v','error','-y','-f','s16le','-ar','8000','-ac','1','-i','pipe:0',
               '-ar','48000','-c:a','aac','-b:a','192k',str(p)]
        subprocess.run(cmd, input=s16le(waveform(ids)), check=True, timeout=30)
        raw = subprocess.check_output(['ffmpeg','-nostdin','-v','error','-i',str(p),'-map','0:a:0',
                                       '-f','s16le','-ac','1','-ar','48000','pipe:1'], timeout=30)
        pcm = array.array('h'); pcm.frombytes(raw)
        if sys.byteorder != 'little': pcm.byteswap()
        return pcm


def selftest():
    # Cuts before/at/after 4 s; same-length replacement, swap and silence controls.
    for n in (91,100,109):
        expected=list(range(n)); v=audit(roundtrip(expected),expected)
        print('C545D_AUDIO_MARKER_CONTROL,'+json.dumps(dict(case='cut_'+str(n),**v)))
        assert v['sequence_match']
    expected=list(range(100))
    for name,ids in [('duplicate_missing',expected[:49]+[48]+expected[50:]),
                     ('swap',expected[:49]+[50,49]+expected[51:]),
                     ('drop',expected[:49]+expected[50:])]:
        v=audit(roundtrip(ids),expected)
        print('C545D_AUDIO_MARKER_CONTROL,'+json.dumps(dict(case=name,**v)))
        assert not v['sequence_match']
        if name=='duplicate_missing': assert 49 in v['missing'] and 48 in v['duplicates']
        if name=='swap': assert v['matched']==98
    pcm=roundtrip(expected); pcm[49*BLOCK*SCALE:50*BLOCK*SCALE]=array.array('h',[0])*(BLOCK*SCALE)
    v=audit(pcm,expected); assert v['unknown']>=1 and not v['sequence_match']
    print('C545D_AUDIO_MARKER_CONTROL,'+json.dumps(dict(case='silence',**v)))
    print('C545D_AUDIO_MARKER_SELFTEST_PASS,positive=3,negative=4,publication=0')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--selftest',action='store_true')
    a=p.parse_args()
    if not a.selftest: p.error('--selftest required')
    selftest()


if __name__ == '__main__':
    main()
