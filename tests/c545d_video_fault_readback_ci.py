"""Finite synthetic composite-video ID census independent of audio-track presence."""
import argparse
import collections
import json
import pathlib
import re
import subprocess
import tempfile

WIDTH = 2560
HEIGHT = 720
STRIP_Y = 64
STRIP_H = 8
STRIP_BYTES = WIDTH * STRIP_H
LIMIT = 330
QUEUE = re.compile(r'C545D_NATIVE_LIVE_QUEUE,track=([01]),startup=(\d+),cursor=(\d+),sent=(\d+),eos=1,level=0,bytes=0,pending=0')
ADMIT = re.compile(r'C545D_VIDEO_ID_ADMITTED,generation=(\d+),track=([01]),row=(\d+),phase=([01]),id=(-?\d+),pts_ns=(\d+)')
CLOSE = re.compile(r'C545D_NATIVE_FRAGMENT_TIMING,generation=(\d+),id=(\d+),offset_ns=(\d+),duration_ns=(\d+),last_running_ns=(\d+),valid=1')


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def barcode(strip, track):
    require(len(strip) == STRIP_BYTES and track in (0, 1), 'strip shape')
    value = 0
    for bit in range(12):
        x = track*1280 + (bit+2)*80
        total = sum(strip[y*WIDTH+x+d] for y in range(1, 6) for d in range(-2, 3))
        digit = 1 if total >= 25*180 else 0 if total <= 25*70 else -1
        if digit < 0 or (bit == 0 and digit != 1) or (bit == 11 and digit != 0):
            return -1
        if 1 <= bit <= 10:
            value |= digit << (bit-1)
    value -= track*512
    return value if 0 <= value < LIMIT else -1


def census(parts, expected, *, actual_ids=None):
    require(len(expected) == 2 and all(type(n) is int and 0 < n <= LIMIT for n in expected), 'expected bound')
    require(0 < len(parts) <= 4 and all(0 < len(p) <= 330 for p in parts), 'fragment bound')
    seq = [[], []]; invalid = [0, 0]
    for part in parts:
        for pair in part:
            require(len(pair) == 2 and all(type(i) is int and -1 <= i < LIMIT for i in pair), 'decoded ID')
            for k,i in enumerate(pair):
                if i < 0: invalid[k] += 1
                else: seq[k].append(i)
    counts = [collections.Counter(s) for s in seq]
    targets = [list(range(n)) for n in expected] if actual_ids is None else actual_ids
    require(len(targets)==2 and all(len(ids)==n and all(type(i) is int and 0<=i<LIMIT for i in ids)
            and all(x<y for x,y in zip(ids,ids[1:])) for n,ids in zip(expected,targets)), 'expected ID evidence')
    missing = [sorted(set(ids)-set(c)) for ids,c in zip(targets, counts)]
    extra = [sorted(set(c)-set(ids)) for ids,c in zip(targets, counts)]
    reverse = [sum(a>b for a,b in zip(s,s[1:])) for s in seq]
    repeats = [sum(c.values())-len(c) for c in counts]
    return dict(expected=expected, unique=[len(c) for c in counts], missing=missing,
                extra=extra, reverse=reverse, repeats=repeats, invalid=invalid,
                frame_counts=[len(p) for p in parts],
                prefix_id_census_pass=int(actual_ids is None and not any(missing+extra+reverse)),
                admitted_id_coverage_pass=int(actual_ids is not None and not any(missing+extra+reverse)),
                expected_id_basis='actual_admitted' if actual_ids is not None else 'prefix_count',
                exact_admission_identity_proof=0, physical_sync_proof=0, publication=0)


def evidence(lines, *, exact=False, generation=3):
    require(generation in (1,2,3),'expected generation')
    queues = {}; starts = {}; fragments = []; admitted = [[], []]
    for line in lines:
        if line.startswith(('C545D_NATIVE_LIVE_QUEUE,track=0,','C545D_NATIVE_LIVE_QUEUE,track=1,')):
            m=QUEUE.fullmatch(line); require(m is not None,'queue evidence')
            k,start,cursor,sent=map(int,m.groups())
            require(k not in queues and 0 < start == cursor <= sent <= LIMIT,'queue census')
            queues[k]=sent; starts[k]=start
        if line.startswith('C545D_NATIVE_FRAGMENT_TIMING,'):
            m=CLOSE.fullmatch(line);require(m is not None,'fragment evidence')
            g,i,off,dur,last=map(int,m.groups())
            require(g==generation,'fragment generation')
            require(i==len(fragments) and dur>0 and off<=last<off+dur+1 and (not fragments or off>fragments[-1][1]),'fragment order')
            fragments.append((i,off,dur))
        if exact and line.startswith('C545D_VIDEO_ID_ADMITTED_OVERFLOW,'):
            raise ValueError('admitted ID overflow')
        if exact and line.startswith('C545D_VIDEO_ID_ADMITTED,'):
            m=ADMIT.fullmatch(line); require(m is not None,'admitted ID format')
            g,k,row,phase,identity,pts=map(int,m.groups())
            require(g==generation,'admitted generation')
            a=admitted[k]
            require(row==len(a)<LIMIT and 0<=identity<LIMIT and 0<=pts<30_000_000_000,'admitted ID range/order')
            require(not a or (a[-1][1]<identity and a[-1][2]<pts),'admitted ID/PTS order')
            a.append((phase,identity,pts))
    require(set(queues)=={0,1} and 0<len(fragments)<=4,'complete evidence')
    expected=[queues[0],queues[1]]
    if exact:
        for k in (0,1):
            require(len(admitted[k])==queues[k] and [r[0] for r in admitted[k]]==[0]*starts[k]+[1]*(queues[k]-starts[k]),'admission phase census')
        return expected,fragments,[[r[1] for r in a] for a in admitted]
    return expected,fragments


def read_video(path, ffprobe='ffprobe', ffmpeg='ffmpeg'):
    require(0<path.stat().st_size<=64*1024*1024,'file bound')
    meta=json.loads(subprocess.check_output([ffprobe,'-v','error','-select_streams','v','-count_frames','-show_entries','stream=codec_name,width,height,pix_fmt,r_frame_rate,nb_read_frames','-of','json',str(path)],timeout=30))
    v=meta.get('streams',[])
    require(len(v)==1 and all(v[0].get(k)==x for k,x in dict(codec_name='h264',width=WIDTH,height=HEIGHT,pix_fmt='yuv420p',r_frame_rate='15/1').items()),'video caps')
    n=int(v[0]['nb_read_frames']); require(0<n<=330,'frame count')
    raw=subprocess.check_output([ffmpeg,'-nostdin','-v','error','-xerror','-i',str(path),'-map','0:v:0','-vf',f'extractplanes=y,crop={WIDTH}:{STRIP_H}:0:{STRIP_Y}','-fps_mode','passthrough','-frames:v','331','-pix_fmt','gray','-f','rawvideo','pipe:1'],timeout=30)
    require(len(raw)==n*STRIP_BYTES,'decoded frame census')
    return [tuple(barcode(raw[i:i+STRIP_BYTES],k) for k in (0,1)) for i in range(0,len(raw),STRIP_BYTES)]


def selftest(ffprobe='ffprobe',ffmpeg='ffmpeg'):
    def frame(pair):
        y=bytearray([16])*(WIDTH*HEIGHT)
        for k,i in enumerate(pair):
            if i<0:continue
            for bit in range(12):
                digit=1 if bit==0 else 0 if bit==11 else ((i+k*512)>>(bit-1))&1
                x=k*1280+(bit+2)*80
                for row in range(45,90):
                    y[row*WIDTH+x-20:row*WIDTH+x+20]=bytes([235 if digit else 16])*40
        return bytes(y)+bytes([128])*(WIDTH*HEIGHT//2)
    with tempfile.TemporaryDirectory(prefix='c545d-video-control-') as d:
        def encode(name,pairs):
            p=pathlib.Path(d)/name
            subprocess.run([ffmpeg,'-nostdin','-v','error','-y','-f','rawvideo','-pix_fmt','yuv420p','-s','2560x720','-r','15','-i','pipe:0','-c:v','libx264','-preset','medium','-qp','24',str(p)],input=b''.join(map(frame,pairs)),timeout=30,check=True)
            return read_video(p,ffprobe,ffmpeg)
        a=encode('a.mp4',[(0,0),(1,1)])
        b=encode('b.mp4',[(2,2),(3,3)])
        assert a==[(0,0),(1,1)] and b==[(2,2),(3,3)]
        assert census([a,b],[4,4])['prefix_id_census_pass']
        c=encode('bad.mp4',[(2,2),(2,-1)])
        v=census([a,c],[4,4]);assert not v['prefix_id_census_pass'] and v['missing']==[[3],[3]] and v['invalid']==[0,1] and v['repeats']==[1,0]
        assert not census([b,a],[4,4])['prefix_id_census_pass']
        assert not census([a,b],[3,4])['prefix_id_census_pass']
        print('C545D_VIDEO_FAULT_CONTROL,'+json.dumps(dict(positive=1,negative=3,decoded_frames=6,publication=0)))
    log=['C545D_NATIVE_LIVE_QUEUE,track=0,startup=2,cursor=2,sent=4,eos=1,level=0,bytes=0,pending=0','C545D_NATIVE_LIVE_QUEUE,track=1,startup=2,cursor=2,sent=4,eos=1,level=0,bytes=0,pending=0','C545D_NATIVE_FRAGMENT_TIMING,generation=3,id=0,offset_ns=0,duration_ns=4000000000,last_running_ns=3933333333,valid=1']
    assert evidence(log)[0]==[4,4]
    for bad in (log[:-1],log+[log[0]], [log[0].replace('cursor=2','cursor=1')]+log[1:]):
        try:evidence(bad)
        except ValueError:continue
        raise AssertionError('invalid evidence accepted')
    admitted=[f'C545D_VIDEO_ID_ADMITTED,generation=3,track={k},row={i},phase={int(i>=2)},id={i+5+k},pts_ns={i*66666667}' for k in (0,1) for i in range(4)]
    expected,_,ids=evidence(log+admitted,exact=True)
    assert ids==[[5,6,7,8],[6,7,8,9]]
    assert census([[(5,6),(6,7)],[(7,8),(8,9)]],expected,actual_ids=ids)['admitted_id_coverage_pass']
    assert not census([[(0,0),(1,1),(2,2),(3,3)]],expected,actual_ids=ids)['admitted_id_coverage_pass']
    for bad in (admitted[:-1],admitted+[admitted[0]], [admitted[0].replace('id=5','id=-1')]+admitted[1:], [admitted[0].replace('phase=0','phase=1')]+admitted[1:]):
        try:evidence(log+bad,exact=True)
        except ValueError:continue
        raise AssertionError('invalid exact evidence accepted')
    gen1=[x.replace('generation=3,','generation=1,') for x in log+admitted]
    assert evidence(gen1,exact=True,generation=1)==evidence(log+admitted,exact=True)
    gen2=[x.replace('generation=3,','generation=2,') for x in log+admitted]
    assert evidence(gen2,exact=True,generation=2)==evidence(log+admitted,exact=True)
    for fixture,generation in ((gen1,3),(log+admitted,1),(gen2,1),(gen1,2),
        (gen1[:3]+[gen1[3].replace('generation=1,','generation=3,')]+gen1[4:],1),
        (gen1[:2]+[gen1[2].replace('generation=1,','generation=3,')]+gen1[3:],1),
        (gen1,2)):
        try:evidence(fixture,exact=True,generation=generation)
        except ValueError:continue
        raise AssertionError('wrong or mixed generation accepted')
    print('C545D_VIDEO_FAULT_SELFTEST_PASS,positive=5,negative=16,publication=0')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--selftest',action='store_true');p.add_argument('--exact-admission',action='store_true');p.add_argument('--generation',type=int,choices=(1,2,3),default=3);p.add_argument('--ffprobe',default='ffprobe');p.add_argument('--ffmpeg',default='ffmpeg');p.add_argument('root',nargs='?');a=p.parse_args()
    if a.selftest:selftest(a.ffprobe,a.ffmpeg);return
    if not a.root:p.error('synthetic fixture root required')
    root=pathlib.Path(a.root);log=root/'worker.stderr';require(log.stat().st_size<=8*1024*1024,'log bound')
    e=evidence(log.read_text(encoding='utf-8-sig').splitlines(),exact=a.exact_admission,generation=a.generation)
    expected,fragments=e[:2]; ids=e[2] if a.exact_admission else None
    files=sorted(root.glob('segment-*.mp4'));require([p.name for p in files]==[f'segment-{i:010d}.mp4' for i,_,_ in fragments],'file census')
    v=census([read_video(f,a.ffprobe,a.ffmpeg) for f in files],expected,actual_ids=ids)
    print('C545D_VIDEO_FAULT_READBACK,'+json.dumps(v),flush=True)
    if not v['admitted_id_coverage_pass' if a.exact_admission else 'prefix_id_census_pass']:raise SystemExit(3)


if __name__=='__main__':main()
