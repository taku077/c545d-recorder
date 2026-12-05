"""CI-only first-fragment leading audio edit evidence, not a release gate.

The pre-mux gap must come from independent instrumentation, not from the
nominal duration or decoded PTS. No timestamp modification or tolerance.
Reject unsupported edit lists (including subsequent AAC preroll fragments).
"""
import argparse
import json
import struct
import subprocess
from fractions import Fraction
from pathlib import Path

NS = 10**9
RATE = 48000


def require(ok, message):
    if not ok:
        raise ValueError(message)


def boxes(data):
    pos = 0
    while pos < len(data):
        require(len(data)-pos >= 8, 'short box')
        size, kind = struct.unpack_from('>I4s', data, pos)
        header = 8
        if size == 1:
            require(len(data)-pos >= 16, 'short extended box')
            size, = struct.unpack_from('>Q', data, pos+8)
            header = 16
        require(header <= size <= len(data)-pos, 'invalid box extent')
        yield kind, data[pos+header:pos+size]
        pos += size


def one(data, kind):
    matches = [b for k,b in boxes(data) if k == kind]
    require(len(matches) == 1, 'box census ' + kind.decode('ascii'))
    return matches[0]


def timescale_duration(data):
    require(len(data) >= 4 and data[0] in (0,1), 'time header version')
    version = data[0]
    offset = 20 if version else 12
    fmt = '>IQ' if version else '>II'
    require(len(data) >= offset+struct.calcsize(fmt), 'short time header')
    return struct.unpack_from(fmt, data, offset)


def edit_rows(data):
    require(len(data) >= 8 and data[0] in (0,1), 'edit version')
    count, = struct.unpack_from('>I', data, 4)
    fmt = '>Qqhh' if data[0] else '>Iihh'
    width = struct.calcsize(fmt)
    require(1 <= count <= 2 and len(data) == 8+count*width, 'unsupported edit census')
    return [struct.unpack_from(fmt,data,8+i*width) for i in range(count)]


def read_metadata(path):
    require(0 < path.stat().st_size <= 128*1024*1024, 'fixture size')
    moov = one(path.read_bytes(), b'moov')
    scale,duration = timescale_duration(one(moov,b'mvhd'))
    tracks = {}
    for kind,trak in boxes(moov):
        if kind != b'trak':
            continue
        mdia = one(trak,b'mdia')
        hdlr = one(mdia,b'hdlr')
        require(len(hdlr)>=12, 'short handler')
        handler = hdlr[8:12]
        require(handler in (b'soun',b'vide') and handler not in tracks, 'track census')
        tracks[handler] = dict(time=timescale_duration(one(mdia,b'mdhd')),
            edits=edit_rows(one(one(trak,b'edts'),b'elst')))
    require(set(tracks)=={b'soun',b'vide'}, 'track inventory')
    return scale,duration,tracks


def decoded_audio(path,ffprobe):
    report = json.loads(subprocess.check_output([ffprobe,'-v','error','-select_streams','a:0',
        '-show_streams','-show_frames','-show_entries',
        'stream=codec_name,sample_rate,time_base:frame=pts,nb_samples',
        '-of','json',str(path)],timeout=30))
    st,frames = report['streams'],report['frames']
    require(len(st)==1 and st[0]['codec_name']=='aac' and int(st[0]['sample_rate'])==RATE
            and Fraction(st[0]['time_base'])==Fraction(1,RATE), 'audio clock')
    require(0<len(frames)<=2048,'decoded frame census')
    start=end=None
    count=0
    for frame in frames:
        p,n=int(frame['pts']),int(frame['nb_samples'])
        require(n==1024 and (end is None or end==p), 'audio frame gap/overlap or unsupported AU')
        if start is None:
            start=p
        end=p+n
        count+=n
    return start,end,count


def decoded_video(path,ffprobe):
    report=json.loads(subprocess.check_output([ffprobe,'-v','error','-select_streams','v:0',
        '-show_streams','-show_frames','-show_entries',
        'stream=codec_name,r_frame_rate,time_base:frame=pts,duration,pkt_duration',
        '-of','json',str(path)],timeout=30))
    st,frames=report['streams'],report['frames']
    require(len(st)==1 and st[0]['codec_name']=='h264' and st[0]['r_frame_rate']=='15/1',
            'video clock')
    require(0<len(frames)<=450,'video frame census')
    base=Fraction(st[0]['time_base'])
    start=end=None
    for frame in frames:
        p=int(frame['pts'])*base
        n=int(frame.get('duration',frame.get('pkt_duration','0')))*base
        require(n==Fraction(1,15) and (end is None or end==p),'video gap/overlap')
        if start is None:
            start=p
        end=p+n
    return start,end


def verify(metadata,decoded,video_decoded,gap_ns,nominal_ns):
    scale,movie_duration,tracks=metadata
    require(scale==RATE and tracks[b'soun']['time'][0]==RATE,'unsupported timescale')
    require(type(gap_ns) is int and 0<=gap_ns<NS,'independent input gap')
    require(type(nominal_ns) is int and 0<nominal_ns<30*NS,'nominal extent')
    # GstUtil's round-to-nearest for positive nanoseconds; no fitted tolerance.
    gap=(gap_ns*RATE+NS//2)//NS
    samples=tracks[b'soun']['time'][1]
    require(samples>0 and samples%1024==0,'audio sample table extent')
    edits=tracks[b'soun']['edits']
    expected=([(gap,-1,1,0)] if gap else [])+[(samples,0,1,0)]
    require(edits==expected,'audio edit-list provenance')
    require(decoded==(gap,gap+samples,samples),'decoded audio sample conservation')
    video_scale,video_ticks=tracks[b'vide']['time']
    require(video_scale>0 and video_ticks>0,'video track time')
    ve=tracks[b'vide']['edits']
    require(len(ve)==1 and ve[0][0]*video_scale==video_ticks*RATE
        and ve[0][1]>=0 and ve[0][2:]==(1,0),'unsupported video edit')
    require(video_decoded==(Fraction(0),Fraction(video_ticks,video_scale)),
            'decoded video presentation extent')
    video_extent=Fraction(video_ticks,video_scale)
    audio_extent=Fraction(gap_ns,NS)+Fraction(samples,RATE)
    extent=max(video_extent,audio_extent)*NS
    lo=extent.numerator//extent.denominator
    hi=-(-extent.numerator//extent.denominator)
    require(nominal_ns in (lo,hi),'nominal input extent not reconstructed')
    require(movie_duration==max(video_ticks*RATE//video_scale,gap+samples),'movie duration')
    return dict(input_gap_ns=gap_ns,edit_gap_ticks=gap,audio_samples=samples,
        decoded_end_ticks=gap+samples,nominal_ns=nominal_ns,
        nominal_minus_audio_end_ns=str(Fraction(nominal_ns)-Fraction((gap+samples)*NS,RATE)),
        physical_sync_proof=0,normal_av_pass=0,publication=0)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mp4',type=Path)
    p.add_argument('--gap-ns',type=int,required=True,help='independently observed pre-mux leading audio gap')
    p.add_argument('--nominal-ns',type=int,required=True)
    p.add_argument('--ffprobe',default='ffprobe')
    a=p.parse_args()
    result=verify(read_metadata(a.mp4),decoded_audio(a.mp4,a.ffprobe),
                  decoded_video(a.mp4,a.ffprobe),a.gap_ns,a.nominal_ns)
    print('C545D_AUDIO_EDITLIST_EVIDENCE,'+json.dumps(result,sort_keys=True))


if __name__=='__main__':
    main()
