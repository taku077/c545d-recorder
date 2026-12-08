"""CI-only independent readback of the same-input mechanics probe."""
import argparse
import hashlib
import pathlib
import re
import shutil
from c545d_audio_admitted_readback_ci import read_parts, inspect_windows, require

def main():
    p=argparse.ArgumentParser()
    p.add_argument('root',type=pathlib.Path)
    p.add_argument('--ffprobe',required=True)
    p.add_argument('--ffmpeg',required=True)
    p.add_argument('--ntp',action='store_true')
    p.add_argument('--stop-before-take',action='store_true')
    p.add_argument('--stop-after-reserve',action='store_true')
    p.add_argument('--stop-after-claim',action='store_true')
    a=p.parse_args()
    root=a.root
    worker=(root/'worker.stdout').read_text(encoding='utf-8-sig')
    source=(root/'server.stdout').read_text(encoding='utf-8-sig')
    if a.stop_before_take or a.stop_after_reserve or a.stop_after_claim:
        require(a.ntp and sum((a.stop_before_take,a.stop_after_reserve,a.stop_after_claim))==1,'stop case requires NTP')
        if a.stop_after_claim:
            require(worker.count('C545D_HANDOFF_RESERVED,generation=2,old_preserved=1,publication=0')==1,'actual reservation')
            require(worker.count('C545D_HANDOFF_CLAIMED_STOP,delivered=1,cancelled=1,claimed=1,start_blocked=1,publication=0')==1,'claimed stop rejection')
            require(worker.count('C545D_HANDOFF_CLAIMED_CLEANUP,empty=1,input_null=1,output_null=1,session_stopped=1,publication=0')==1,'claimed cleanup')
        elif a.stop_after_reserve:
            require(worker.count('C545D_HANDOFF_RESERVED,generation=2,old_preserved=1,publication=0')==1,'actual reservation')
            require(worker.count('C545D_HANDOFF_RESERVED_STOP,delivered=1,cancelled=1,claim_blocked=1,new_owner=0,publication=0')==1,'reserved stop rejection')
        else:
            require(worker.count('C545D_HANDOFF_STOP_REJECT,delivered=1,cancelled=1,otherwise_eligible=1,consumed=1,new_owner=0,publication=0')==1,'stop rejection')
        term=re.findall(r'^C545D_HANDOFF_RESULT,stage=6,pass=1,old_audio=([0-9]+),new_audio=0,input_restarts=0,physical_sync_proof=0,publication=0$',worker,re.M)
        require(len(term)==1,'stop terminal')
        old_count=int(term[0])
        require(50<=old_count<=160,'stop old count')
        require(worker.count(f'C545D_HANDOFF_STOP_RESULT,old_audio={old_count},new_audio=0,input_null=1,old_hash_unchanged=1,publication=0')==1,'stop cleanup')
        require('C545D_HANDOFF_OWNER_TAKE,' not in worker and 'C545D_HANDOFF_AUDIO,generation=2,' not in worker,'no second owner')
        require(sorted(x.name for x in root.glob('*.mp4'))==['old-0000000000.mp4'],'stop inventory')
        old_hash=re.findall(r'^C545D_HANDOFF_OLD_CLOSED,elapsed_us=[0-9]+,sha256=([0-9a-f]{64})$',worker,re.M)
        require(len(old_hash)==1 and hashlib.sha256((root/'old-0000000000.mp4').read_bytes()).hexdigest()==old_hash[0],'stop old hash')
        for stream in ('stream1','stream6'):
            require(source.count(f'C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream={stream},real_camera=0')==1,'single RTSP media')
        require(not any(x in source for x in ('C545D_SYNC_SOURCE_ERROR,','C545D_SYNC_SOURCE_ATTACH_FAIL')),'source error')
        ids=[int(x) for x in re.findall(r'^C545D_AUDIO_ID_SOURCE,id=([0-9]+),',source,re.M)]
        require(ids==list(range(len(ids))) and len(ids)<=256,'source identity census')
        inject=re.findall(r'^C545D_HANDOFF_INJECT,id=([0-9]+),expected_loss_ms=40$',worker,re.M)
        require(len(inject)==1,'stop injection')
        cut=int(inject[0])
        rows=[tuple(map(int,x)) for x in re.findall(r'^C545D_HANDOFF_AUDIO,generation=1,row=([0-9]+),id=([0-9]+),pts_ns=([0-9]+)$',worker,re.M)]
        require([x[0] for x in rows]==list(range(old_count)),'stop admission census')
        require([x[1] for x in rows]==list(range(cut-old_count,cut)) and all(x[1] in ids for x in rows),'stop identities')
        dest=root/'readback-1'
        dest.mkdir()
        shutil.copyfile(root/'old-0000000000.mp4',dest/'segment-0000000000.mp4')
        samples,counts,overlaps=read_parts(dest,[(1,0,0,1)],a.ffprobe,a.ffmpeg)
        result=inspect_windows([(1,row,1,identity,pts,40000000) for row,identity,pts in rows],samples)
        holes=max(samples)-min(samples)+1-len(samples) if samples else -1
        require(result['matched']==old_count and overlaps==0 and holes==0,'stop independent audio readback')
        print(f'C545D_HANDOFF_STOP_CONTENT_PASS,old={old_count},new=0,overlaps=0,holes=0,publication=0',flush=True)
        return
    terminal=re.findall(r'^C545D_HANDOFF_RESULT,stage=7,pass=1,old_audio=([0-9]+),new_audio=50,input_restarts=0,physical_sync_proof=0,publication=0$',worker,re.M)
    require(len(terminal)==1,'worker result')
    old_count=int(terminal[0])
    require(old_count==50 if not a.ntp else 50<=old_count<=160,'bounded old audio count')
    if a.ntp:
        anchors=re.findall(r'^C545D_HANDOFF_ANCHOR,ref=(\d+),run=(\d+),publication=0$',worker,re.M)
        starts=[tuple(map(int,x)) for x in re.findall(r'^C545D_HANDOFF_MAPPED_START,generation=(\d+),ref0=(\d+),ref1=(\d+),ref2=(\d+),mapped0=(\d+),mapped1=(\d+),mapped2=(\d+),publication=0$',worker,re.M)]
        counts=re.findall(r'^C545D_HANDOFF_NTP_RESULT,pass=1,clock_generation=1,mapped=(\d+)/(\d+)/([0-9]+),physical_sync_proof=0,publication=0$',worker,re.M)
        require(len(anchors)==1 and len(starts)==2 and [x[0] for x in starts]==[1,2] and len(counts)==1,'single common clock census')
        startup=re.findall(r'^C545D_HANDOFF_STARTUP,rows=(\d+)/(\d+)/(\d+),prefix=(\d+)/(\d+)/(\d+),inferred=(\d+),au_proofs=(\d+)/(\d+),publication=0$',worker,re.M)
        require(len(startup)==1,'bounded startup census')
        n0,n1,n2,p0,p1,p2,inferred,au0,au1=map(int,startup[0])
        require(all(0<n<=128 and 0<=p<n for n,p in zip((n0,n1,n2),(p0,p1,p2))) and n2<=125,'startup rows and anchors')
        require(old_count>=max(50,n2+1) and int(counts[0][2])==old_count+51,'exact retained startup and mapped audio census')
        ready=re.findall(r'^C545D_HANDOFF_READY,old_audio=([0-9]+),min_audio=([0-9]+),levels=([01])/([01])/([01]),low_us=([0-9]+),publication=0$',worker,re.M)
        require(len(ready)==1,'sustained pre-cut headroom')
        actual,minimum,l0,l1,l2,low_us=map(int,ready[0])
        require(actual==old_count and minimum==max(50,n2+1) and low_us>=240000,'bounded catchup census')
        require(inferred==p0+p1+p2 and au0<n0 and au1<n1,'inferred prefix and AU proof census')
        take=re.findall(r'^C545D_HANDOFF_OWNER_TAKE,old=1,new=2,old_admitted=([0-9]+)/([0-9]+)/([0-9]+),one_use=1,publication=0$',worker,re.M)
        require(worker.count('C545D_HANDOFF_RESERVED,generation=2,old_preserved=1,publication=0')==1,'actual reservation')
        require(len(take)==1 and int(take[0][2])==old_count and all(int(n)>=20 for n in take[0][:2]),'actual old owner census')
        require(worker.count(f'C545D_HANDOFF_OWNER_RESULT,old_audio={old_count},new_audio=50,old_draining=1,new_output_eos=1,legacy_seal_unused=1,publication=0')==1,'actual owner result')
        ref,run=map(int,anchors[0])
        require(all(int(n)>=40 for n in counts[0]),'video mapping census')
        require(all(x[4+k]==run+x[1+k]-ref for x in starts for k in range(3)),'common reference mapping')
        require(all(starts[1][1+k]>starts[0][1+k] for k in range(3)),'cross-file reference order')
        print('C545D_HANDOFF_NTP_MAPPING_PASS,one_anchor=1,tracks=3,physical_sync_proof=0,publication=0',flush=True)
    for stream in ('stream1','stream6'):
        require(source.count(f'C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream={stream},real_camera=0')==1,'single RTSP media')
    require(not any(x in source for x in ('C545D_SYNC_SOURCE_ERROR,','C545D_SYNC_SOURCE_ATTACH_FAIL')),'source error')
    ids=[int(x) for x in re.findall(r'^C545D_AUDIO_ID_SOURCE,id=(\d+),',source,re.M)]
    require(ids==list(range(len(ids))) and len(ids)<=256,'source identity census')
    inject=re.findall(r'^C545D_HANDOFF_INJECT,id=(\d+),expected_loss_ms=40$',worker,re.M)
    require(len(inject)==1,'injection')
    cut=int(inject[0])
    old_hash=re.findall(r'^C545D_HANDOFF_OLD_CLOSED,elapsed_us=\d+,sha256=([0-9a-f]{64})$',worker,re.M)
    require(len(old_hash)==1,'old seal')
    require(sorted(x.name for x in root.glob('*.mp4'))==['new-0000000000.mp4','old-0000000000.mp4'],'file inventory')
    require(hashlib.sha256((root/'old-0000000000.mp4').read_bytes()).hexdigest()==old_hash[0],'old hash changed')
    for gen,label in [(1,'old'),(2,'new')]:
        rows=[tuple(map(int,x)) for x in re.findall(r'^C545D_HANDOFF_AUDIO,generation=(\d+),row=(\d+),id=(\d+),pts_ns=(\d+)$',worker,re.M) if int(x[0])==gen]
        count=old_count if gen==1 else 50
        require([x[1] for x in rows]==list(range(count)),'admission census')
        expected=list(range(cut-count,cut)) if gen==1 else list(range(cut+1,cut+51))
        require([x[2] for x in rows]==expected and all(i in ids for i in expected),'source/owner identity')
        admitted=[(g,row,1,identity,pts,40000000) for g,row,identity,pts in rows]
        dest=root/f'readback-{gen}'
        dest.mkdir()
        shutil.copyfile(root/f'{label}-0000000000.mp4',dest/'segment-0000000000.mp4')
        samples,counts,overlaps=read_parts(dest,[(gen,0,0,1)],a.ffprobe,a.ffmpeg)
        result=inspect_windows(admitted,samples)
        holes=max(samples)-min(samples)+1-len(samples) if samples else -1
        print(f'C545D_HANDOFF_DECODE,generation={gen},matched={result["matched"]},overlaps={overlaps},holes={holes},samples={sum(counts)},publication=0',flush=True)
        require(result['matched']==count and overlaps==0 and holes==0,'independent audio readback')
    print(f'C545D_HANDOFF_CONTENT_PASS,old={old_count},new=50,additional_ms=0,injected_ms=40,physical_sync_proof=0,publication=0')

if __name__=='__main__':
    main()
