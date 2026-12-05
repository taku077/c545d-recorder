"""Finite synthetic RTSP admission/readback diagnostic; never an ordinary A/V gate."""
import argparse
import array
import json
import pathlib
import re
import subprocess
import sys
from c545d_audio_marker_oracle_ci import classify, MAX_IDS

SOURCE = re.compile(r'C545D_AUDIO_ID_SOURCE,id=(\d+),pts_ns=(\d+),truth_valid=([01]),offset_ns=(\d+)')
ADMIT = re.compile(r'C545D_AUDIO_ID_ADMITTED,generation=(\d+),row=(\d+),phase=([01]),id=(-?\d+),pts_ns=(\d+),duration_ns=(\d+)')
CLOSE = re.compile(r'C545D_NATIVE_FRAGMENT_TIMING,generation=(\d+),id=(\d+),offset_ns=(\d+),duration_ns=(\d+),last_running_ns=(\d+),valid=1')
QUEUE = re.compile(r'C545D_NATIVE_LIVE_QUEUE,track=2,startup=(\d+),cursor=(\d+),sent=(\d+),eos=1,level=0,bytes=0,pending=0')
MAX_SAMPLES = MAX_IDS * 1920 + 8192
ANCHOR = 1024  # fixed local-control hypothesis; never fit from decoded content


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def rows(lines, pattern, prefix):
    out = []
    for line in lines:
        if line.startswith(prefix):
            m = pattern.fullmatch(line)
            require(m is not None, 'malformed ' + prefix)
            out.append(tuple(map(int, m.groups())))
    return out


def evidence(source, worker, *, startup_only=False, generation=3):
    require(generation in (1,2,3), 'expected generation')
    s = rows(source, SOURCE, 'C545D_AUDIO_ID_SOURCE,')
    a = rows(worker, ADMIT, 'C545D_AUDIO_ID_ADMITTED,')
    f = rows(worker, CLOSE, 'C545D_NATIVE_FRAGMENT_TIMING,')
    q = rows(worker, QUEUE, 'C545D_NATIVE_LIVE_QUEUE,track=2,')
    require(0 < len(s) <= MAX_IDS and [r[0] for r in s] == list(range(len(s))), 'source IDs')
    require(not any(x.startswith(('C545D_SYNC_SOURCE_ERROR,', 'C545D_SYNC_SOURCE_ATTACH_FAIL')) for x in source), 'source error')
    require(len(q) == 1 and q[0][0] == q[0][1] and 0 < q[0][0] <= q[0][2] == len(a) <= MAX_IDS, 'admitted census')
    require((q[0][0] == q[0][2]) if startup_only else (q[0][0] < q[0][2]), 'admission scope')
    require(not any(x.startswith('C545D_AUDIO_ID_ADMITTED_OVERFLOW,') for x in worker), 'admission overflow')
    require([r[1] for r in a] == list(range(len(a))) and all(r[0] == generation for r in a), 'admission rows')
    require([r[2] for r in a] == [0]*q[0][0] + [1]*(len(a)-q[0][0]), 'admission phase')
    ids = [r[3] for r in a]
    require(all(0 <= i < len(s) for i in ids) and ids == list(range(ids[0], ids[0]+len(ids))), 'admitted identity')
    require(all(r[5] == 40000000 and 0 <= r[4] < 15000000000 for r in a), 'admitted timing')
    require(all(x[4] < y[4] for x,y in zip(a,a[1:])), 'admitted order')
    require(1 <= len(f) <= 4 and [r[1] for r in f] == list(range(len(f))) and all(r[0] == generation and r[3] > 0 for r in f), 'fragment census')
    require(all(x[2] < y[2] for x,y in zip(f,f[1:])), 'fragment order')
    return s,a,f


def index(ns):
    return (ns*48000 + 500000000)//1000000000


def inspect_windows(admitted, samples):
    missing = []; unknown = []; mismatch = []
    for _,row,_,identity,pts,_ in admitted:
        at = index(pts) + ANCHOR + 480
        positions = range(at, at+960, 6)
        if not all(p in samples for p in positions):
            missing.append(row); continue
        found = classify([samples[p] for p in positions])
        if found is None:
            unknown.append(row)
        elif found != identity:
            mismatch.append([row,identity,found])
    return dict(matched=len(admitted)-len(missing)-len(unknown)-len(mismatch),
                missing_windows=missing,unknown_windows=unknown,mismatches=mismatch)


def read_parts(root, fragments, ffprobe, ffmpeg):
    files = sorted(root.glob('segment-*.mp4'))
    require([p.name for p in files] == [f'segment-{i:010d}.mp4' for i in range(len(fragments))], 'file census')
    samples = {}; counts=[]; overlaps=0
    for f,p in zip(fragments,files):
        require(0 < p.stat().st_size <= 64*1024*1024, 'fixture file bound')
        meta=json.loads(subprocess.check_output([ffprobe,'-v','error','-select_streams','a:0','-show_streams','-show_frames','-show_entries','stream=codec_name,channels,sample_rate,time_base:frame=pts,nb_samples','-of','json',str(p)],timeout=30))
        stream=meta.get('streams',[]); frames=meta.get('frames',[])
        require(len(stream)==1 and all(stream[0].get(k)==v for k,v in dict(codec_name='aac',channels=1,sample_rate='48000',time_base='1/48000').items()), 'audio caps')
        count=sum(int(row['nb_samples']) for row in frames)
        require(count <= MAX_SAMPLES and all(0 < int(row['nb_samples']) <= 4096 for row in frames), 'decoded census bound')
        raw=subprocess.check_output([ffmpeg,'-nostdin','-v','error','-xerror','-i',str(p),'-map','0:a:0','-f','s16le','-ac','1','-ar','48000','pipe:1'],timeout=30)
        pcm=array.array('h');pcm.frombytes(raw)
        if sys.byteorder!='little':pcm.byteswap()
        require(len(pcm)==count,'independent sample census')
        counts.append(count); cursor=0
        for row in frames:
            start=index(f[2])+int(row['pts']); n=int(row['nb_samples'])
            require(-8192 <= start <= 1000000 and len(samples)+n<=MAX_SAMPLES, 'global sample bound')
            for j,x in enumerate(pcm[cursor:cursor+n]):
                if start+j in samples: overlaps+=1
                else:samples[start+j]=x
            cursor+=n
    return samples,counts,overlaps


def selftest():
    from c545d_audio_marker_oracle_ci import waveform
    a=[(3,i,int(i>=2),i+7,40000000*i,40000000) for i in range(4)]
    s=[f'C545D_AUDIO_ID_SOURCE,id={i},pts_ns={i*40000000},truth_valid=1,offset_ns={i*40000000}' for i in range(11)]
    w=[f'C545D_AUDIO_ID_ADMITTED,generation={g},row={r},phase={p},id={i},pts_ns={t},duration_ns={d}' for g,r,p,i,t,d in a]
    w+=['C545D_NATIVE_FRAGMENT_TIMING,generation=3,id=0,offset_ns=0,duration_ns=4000000000,last_running_ns=4000000000,valid=1','C545D_NATIVE_LIVE_QUEUE,track=2,startup=2,cursor=2,sent=4,eos=1,level=0,bytes=0,pending=0']
    assert evidence(s,w)[1]==a
    startup=[x.replace('phase=1,','phase=0,').replace('startup=2,cursor=2,','startup=4,cursor=4,') for x in w]
    assert len(evidence(s,startup,startup_only=True)[1])==4
    for fixture,mode in ((startup,False),(w,True)):
        try:evidence(s,fixture,startup_only=mode)
        except ValueError:continue
        raise AssertionError('wrong admission scope accepted')
    def mapped(ids):
        return {ANCHOR+i*6+j:x for i,x in enumerate(waveform(ids)) for j in range(6)}
    pcm=mapped([7,8,9,10]);assert inspect_windows(a,pcm)['matched']==4
    assert inspect_windows(a,mapped([7,8,8,10]))['mismatches']==[[2,9,8]]
    del pcm[ANCHOR+480];assert inspect_windows(a,pcm)['missing_windows']==[0]
    for bad in (w[1:],w+[w[0]],w[:2]+[w[2].replace('id=9','id=8')]+w[3:],w[:-1]):
        try:evidence(s,bad)
        except ValueError:continue
        raise AssertionError('bad evidence accepted')
    gen1=[x.replace('generation=3,','generation=1,') for x in w]
    assert evidence(s,gen1,generation=1)[1]==[(1,*r[1:]) for r in a]
    gen2=[x.replace('generation=3,','generation=2,') for x in w]
    assert evidence(s,gen2,generation=2)[1]==[(2,*r[1:]) for r in a]
    for fixture,generation in ((gen1,3),(w,1),(gen2,1),(gen1,2),
        ([gen1[0].replace('generation=1,','generation=3,')]+gen1[1:],1),
        (gen1[:4]+[gen1[4].replace('generation=1,','generation=3,')]+gen1[5:],1),
        (gen1,2)):
        try:evidence(s,fixture,generation=generation)
        except ValueError:continue
        raise AssertionError('wrong or mixed generation accepted')
    print('C545D_AUDIO_ADMITTED_SELFTEST_PASS,positive=4,negative=13,publication=0')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--selftest',action='store_true');p.add_argument('--startup-only',action='store_true');p.add_argument('--generation',type=int,choices=(1,2,3),default=3);p.add_argument('--ffprobe',default='ffprobe');p.add_argument('--ffmpeg',default='ffmpeg');p.add_argument('root',nargs='?');a=p.parse_args()
    if a.selftest:selftest();return
    if not a.root:p.error('synthetic fixture root required')
    root=pathlib.Path(a.root)
    def log(name):
        f=root/name;require(f.stat().st_size<=8*1024*1024,'log bound');return f.read_text(encoding='utf-8-sig').splitlines()
    source,admitted,fragments=evidence(log('server.stdout'),log('worker.stderr'),startup_only=a.startup_only,generation=a.generation)
    samples,counts,overlaps=read_parts(root,fragments,a.ffprobe,a.ffmpeg)
    v=inspect_windows(admitted,samples)
    holes=max(samples)-min(samples)+1-len(samples) if samples else None
    print('C545D_AUDIO_ADMITTED_READBACK,'+json.dumps(dict(source_rows=len(source),admitted=len(admitted),first_id=admitted[0][3],last_id=admitted[-1][3],anchor=ANCHOR,part_samples=counts,overlaps=overlaps,internal_holes=holes,delta_samples=sum(counts)-len(admitted)*1920,**v,normal_av_pass=0,sample_identity_proof=0,physical_sync_proof=0,publication=0)),flush=True)
    if v['matched']!=len(admitted) or overlaps or holes!=0:raise SystemExit(3)


if __name__=='__main__':main()
