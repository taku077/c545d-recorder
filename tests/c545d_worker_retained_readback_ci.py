"""Hosted retained-input transfer: independent audio, video and source census."""
import argparse
import hashlib
import json
from c545d_audio_marker_oracle_ci import audit as nominal_audit
import re
from pathlib import Path
import c545d_audio_admitted_readback_ci as audio
import c545d_video_fault_readback_ci as video


def need(ok, reason):
    if not ok:
        raise ValueError(reason)


def one(lines, pattern):
    m = [re.fullmatch(pattern, line) for line in lines]
    m = [x for x in m if x is not None]
    need(len(m) == 1, 'expected exactly one ' + pattern)
    return m[0]


def audit_reservation(worker, denied, fresh, custody_us, limit_us):
    rows=[x for x in worker if x.startswith('C545D_FINAL_RESERVATION,')]
    need(len(rows)==1,'one reservation attempt')
    claim=one(rows,r'C545D_FINAL_RESERVATION,owner=1,stopped=0,epoch_same=1,ticket_same=1,within=1,elapsed_us=(\d+),reserved=1,publication=0')
    need(custody_us<=int(claim[1])<=limit_us<240000,'reservation inside original hold')
    need(worker.index(denied)<worker.index(claim[0])<worker.index(fresh),'reservation after refusal before start')
    return claim[0]


def audit_fifo_order(worker, extra):
    last=f'C545D_AUDIO_ID_ADMITTED,generation=2,row={extra+1},'
    end=next((i for i,x in enumerate(worker) if x.startswith(last)),None)
    need(end is not None,'last owned audio admitted')
    for track in range(2):
        prefix=f'C545D_VIDEO_ID_ADMITTED,generation=2,track={track},row='
        rows=[x.split(prefix)[1].split(',')[0] for x in worker[:end] if x.startswith(prefix)]
        need(rows==['0','1'],'only the two held video samples may precede the FIFO tail')


def audit_refresh(worker, denied, fresh, queued, reservation):
    miss=one(worker,r'C545D_STALE_EVIDENCE,reason=missing_packet,live_exact=1,extra=([1-5]),delta_ns=(\d+),publication=0')
    refresh=one(worker,r'C545D_REFRESH_TRACE,pending=(\d+),total=(\d+),missing_ns=(\d+),next_ns=(\d+),spent=1,new_admissions=0,publication=0')
    pending,total,failed_at,arrived=map(int,refresh.groups())
    need(queued<pending==int(miss[1])<total==int(fresh[1])<=6,'bounded ownership through evidence gap')
    need(0<int(miss[2])<=failed_at<arrived==int(fresh[2])<240000000,'distinct post-miss packet')
    windows=[x for x in worker if x.startswith('C545D_FINAL_WINDOW,')]
    need(len(windows)==2 and windows[0].startswith(f'C545D_FINAL_WINDOW,pass=0,extra={pending},post_packet=0,') and windows[1].startswith(f'C545D_FINAL_WINDOW,pass=1,extra={total},post_packet=1,'),'incomplete then independently qualified')
    order=[denied,miss[0],*windows,refresh[0],reservation,fresh[0]]
    need(all(worker.index(x)<worker.index(y) for x,y in zip(order,order[1:])), 'refresh before reservation')
    need(not any(x.startswith(('C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,')) for x in worker[:worker.index(fresh[0])]),'no premature admission')


def verify_wire_step(source, worker, injected, forward=False, unarmed=False, missed=False, capacity=False, staged_reject=False, limit_reject=False, limit_levels=None, unpaced=False, wire_refuse_blocks=0):
    """Join decoded references to actual sender RTP and received wire SR."""
    one(source, r'C545D_SOURCE_AUDIO_SR_ATTACH,session=1,attached=1,interval_ns=1000000000')
    need(not any(x.startswith('C545D_SOURCE_AUDIO_SR_ERROR,') for x in source), 'source SR errors')
    packets = audio.rows(source, re.compile(r'C545D_SOURCE_AUDIO_SR_RTP,id=(\d+),ssrc=(\d+),tick=(\d+),seq=(\d+)'), 'C545D_SOURCE_AUDIO_SR_RTP,')
    need((89 if capacity or limit_reject or unpaced else 90) <= injected and injected+(wire_refuse_blocks or 2) < len(packets) <= 256, 'source RTP coverage')
    need([x[0] for x in packets] == list(range(len(packets))), 'source RTP IDs')
    need(all(y[1] == x[1] and (y[2]-x[2]) % 2**32 == 320 and (y[3]-x[3]) % 2**16 == 1 for x,y in zip(packets,packets[1:])), 'source RTP continuity')
    reports = audio.rows(source, re.compile(r'C545D_SOURCE_AUDIO_SR_REPORT,index=(\d+),packets=(\d+),ssrc=(\d+),tick=(\d+),original=(\d+),wire=(\d+)'), 'C545D_SOURCE_AUDIO_SR_REPORT,')
    need(2 <= len(reports) <= 32 and [x[0] for x in reports] == list(range(len(reports))), 'SR report census')
    fixed = 12111000 * 2**32 // 1000000000
    if forward and unarmed:
        need(not any(x.startswith("C545D_WORKER_FORWARD_SR_ARM,") for x in worker) and
             not any(x.startswith("C545D_SOURCE_AUDIO_SR_ARM,") for x in source), "no receiver-sender coordination")
        need(all(x[2] == packets[0][1] and x[5]-x[4] == (fixed if x[0] and x[1] >= 90 else 0) for x in reports), "exact unarmed forward SR alteration")
    elif forward:
        arm = one(worker, r'C545D_WORKER_FORWARD_SR_ARM,id=(\d+),low_us=(\d+),publication=0')
        applied = one(source, r'C545D_SOURCE_AUDIO_SR_ARM,id=(\d+),index=(\d+),packets=(\d+)')
        arm_id, low_us = map(int, arm.groups())
        applied_id, first_shift, packet_count = map(int, applied.groups())
        need(89 <= arm_id < injected and low_us >= 240000 and applied_id == arm_id, 'one-shot receiver readiness request')
        need(0 < first_shift < len(reports) and packet_count == reports[first_shift][1] and arm_id < packet_count <= len(packets), 'source readiness request packet census')
        need(all(x[2] == packets[0][1] and x[5]-x[4] == (fixed if x[0] >= first_shift else 0) for x in reports), 'exact armed forward SR alteration')
    else:
        need(all(x[2] == packets[0][1] and x[4]-x[5] == (fixed if x[0] and x[1] >= 90 else 0) for x in reports), 'exact source SR alteration')
    received = [tuple(map(int,m.groups())) for line in worker if (m := re.fullmatch(r'C545D_RECEIVER_SR,track=0,ssrc=(\d+),tick=(\d+),ntp=(\d+),session=1',line))]
    joined = [x for x in reports if received.count((x[2],x[3],x[5])) == 1]
    need(any(x[4]==x[5] for x in joined) and any(x[4]!=x[5] for x in joined), 'old and shifted SR received')
    rows = [tuple(map(int,m.groups())) for line in worker if (m := re.fullmatch(r'C545D_AUDIO_INGRESS_ROW,generation=1,stage=1,row=\d+,id=(\d+),flags=0,pts_ns=(\d+),duration_ns=40000000,ref_valid=1,ref_ns=(\d+),tick_ms=\d+,publication=0',line))]
    refs = []
    for ident in range(injected-1,injected+(1+wire_refuse_blocks if wire_refuse_blocks else 1 if limit_reject else 3 if staged_reject else 2 if forward else 3)):
        hits = [x for x in rows if x[0] == ident]
        need(len(hits)==1, 'actual decoded pull identity')
        row = hits[0]
        _,ss,tick,_ = packets[ident]
        classes = set()
        for report in joined:
            if report[2]!=ss: continue
            ticks=(tick-report[3]+2**31)%2**32-2**31
            if abs(ticks)>80000: continue
            proj=report[5]*1000000000//2**32+ticks*125000
            if abs(proj-row[2])<=3:
                classes.add(int(report[4]!=report[5]))
        need(classes==({0} if ident==injected-1 else {1}), 'unambiguous actual wire SR provenance')
        refs.append(row[2])
    candidate = one(worker, rf'C545D_WORKER_SR_STEP_CANDIDATE,id={injected},old_ref=(\d+),cut_ref=(\d+),ready={int(not missed and not capacity and not limit_reject)},publication=0')
    need([int(candidate[1]),int(candidate[2])]==refs[:2], 'old anchor and actual cut ref')
    if unarmed:
        headroom=one(worker,rf'C545D_WORKER_FORWARD_UNARMED_HEADROOM,id={injected},low_us=(\d+),levels=(\d+)/(\d+)/(\d+),ready=([01]),publication=0')
        low,l,r,audio_level,ready=map(int,headroom.groups())
        need(ready==int(not missed and not capacity and not limit_reject)==int(low>=240000 and max(l,r,audio_level)<=1), 'actual unchanged readiness gate')
        if capacity:
            need(max(l,r)<=1 and 2<=audio_level<=5, 'actual bounded pre-ticket backlog')
        if limit_reject:
            need(limit_levels==(l,r,audio_level) and 0<=l<=8 and 0<=r<=8 and (0<=audio_level<=8 if unpaced else audio_level in (6,7)), 'actual refusal backlog census')
        print(f'C545D_FORWARD_UNARMED_HEADROOM,cut={injected},low_us={low},levels={l}/{r}/{audio_level},ready={ready},publication=0',flush=True)
    if limit_reject:
        need(forward and unarmed and refs[1]-refs[0]>45000000, 'actual forward boundary before refusal')
        return refs
    if missed:
        need(forward and unarmed and refs[1]-refs[0]>45000000 and 40000000<=refs[2]-refs[1]<=45000000, "missed forward reference boundary")
        return refs
    if staged_reject:
        need(forward and unarmed and capacity and refs[1]-refs[0]>45000000 and all(40000000<=y-x<=45000000 for x,y in zip(refs[1:],refs[2:])), 'actual staged forward boundary')
        held=one(worker,rf'C545D_WORKER_FORWARD_PENDING,id={injected},previous={injected-1},ref_ns=(\d+),old_end_ns=(\d+),held=1,admitted=0,discarded=0,publication=0')
        need(int(held[1])==refs[1] and int(held[2])==refs[0]+40000000, 'original pending identity')
        return refs
    expected = 40000000 if forward else 80000000
    refusal=one(worker,rf'C545D_REJECT_OLD_CADENCE,track=2,delta_ns=(\d+),expected_ns={expected},nonoverlap=1,old_accept=0,publication=0')
    if wire_refuse_blocks:
        need(not forward and int(refusal[1])==refs[2]-refs[0] and 0<refs[1]-refs[0]<35000000 and all(abs(y-x-40000000)<=5000000 for x,y in zip(refs[2:],refs[3:])), 'actual wire refusal boundary')
        return refs
    if forward:
        held=one(worker,rf'C545D_WORKER_FORWARD_PENDING,id={injected},previous={injected-1},ref_ns=(\d+),old_end_ns=(\d+),held=1,admitted=0,discarded=0,publication=0')
        need(int(held[1])==refs[1] and int(held[2])==refs[0]+40000000, 'pending identity and actual old reference end')
        need(int(refusal[1])==refs[1]-refs[0]>45000000 and 40000000<=refs[2]-refs[1]<=45000000, 'forward reference boundary')
        print(f'C545D_WORKER_FORWARD_WIRE_PASS,cut={injected},old_ref_delta_ns={refs[1]-refs[0]},reference_gap_ns={refs[1]-refs[0]-40000000},next_delta_ns={refs[2]-refs[1]},joined={len(joined)},physical_sync_proof=0,publication=0')
    else:
        need(int(refusal[1])==refs[2]-refs[0] and 0<refs[1]-refs[0]<35000000 and abs(refs[3]-refs[2]-40000000)<=5000000, 'actual reference cadence and fresh pair')
        print(f'C545D_WORKER_SR_STEP_WIRE_PASS,cut={injected},old_ref_delta_ns={refs[1]-refs[0]},held_delta_ns={refs[2]-refs[0]},next_delta_ns={refs[3]-refs[2]},joined={len(joined)},physical_sync_proof=0,publication=0')


def audit_missed_forward(a, worker, source):
    """Diagnostic only: do not turn a failed handoff into a recovery pass."""
    need(a.forward_pending and a.forward_unarmed, 'missed audit requires unarmed forward fixture')
    cut = int(one(worker, r'C545D_WORKER_SR_STEP_CANDIDATE,id=(\d+),old_ref=\d+,cut_ref=\d+,ready=0,publication=0')[1])
    one(worker, r'C545D_SR_EARLY_WINDOW,first=0,second=0,pre_eos_observed=1,admission=0,publication=0')
    seal = one(worker, r'C545D_AUDIO_OWNERSHIP_RECOVERY_SEAL,qualified=0,graphs_null=1,closed=([1-4]),pass=0,publication=0')
    one(worker, r'C545D_AUDIO_RECOVERY_TERMINAL,pid=\d+,graphs=1,pass=0')
    need(not any(x.startswith(('C545D_WORKER_FORWARD_PENDING,','C545D_WORKER_TRANSFER_TAKE,','C545D_AUDIO_OWNERSHIP_INJECTED,','C545D_NATIVE_STALL_INJECTED,','C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,')) for x in worker), 'no transfer or intentional discard')
    need(not list((a.root/'restored').glob('*.mp4')), 'no new recording')
    refs = verify_wire_step(source, worker, cut, forward=True, unarmed=True, missed=True)
    src, admitted, fragments = audio.evidence(source, worker, generation=1)
    need(len(fragments)==int(seal[1]), 'closed prefix census')
    ids=[row[3] for row in admitted]
    need(cut-1 in ids and cut+1 in ids, 'admitted cut coverage')
    i=ids.index(cut)
    need([admitted[i][4]-admitted[i-1][4], admitted[i+1][4]-admitted[i][4]] ==
         [refs[1]-refs[0],refs[2]-refs[1]], 'actual admission preserves reference delta')
    one(source,r'C545D_CONTINUOUS_DUMP_DONE,rows=256,publication=0')
    generated=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_BLOCK,id=(\d+),pts_ns=(\d+),clock_ns=(\d+)'),'C545D_CONTINUOUS_SOURCE_BLOCK,')
    need([x[0] for x in generated]==list(range(256)) and all(y[1]-x[1]==40000000 and y[2]>x[2] for x,y in zip(generated,generated[1:])), 'generated source census and timing')
    mapping=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_MAP,local_id=(\d+),reference_id=(\d+)'),'C545D_CONTINUOUS_SOURCE_MAP,')
    need([x[0] for x in mapping]==list(range(len(mapping))) and ids[-1]<len(mapping) and all(0<=x[1]<256 for x in mapping), 'source mapping')
    actual_refs=[mapping[j][1] for j in ids]
    need(actual_refs==list(range(actual_refs[0],actual_refs[0]+len(ids))), 'continuous generated source identities')
    root=a.root/'old'
    files=sorted(root.glob('segment-*.mp4'))
    samples, counts, overlaps=audio.read_parts(root,fragments,a.ffprobe,a.ffmpeg)
    need(samples,'nonempty old audio')
    holes=max(samples)-min(samples)+1-len(samples)
    mapped=audio.inspect_windows(admitted,samples)
    # A separate fixed nominal-cadence observation; never fit the anchor
    # or use it instead of the strict admitted-timestamp window check.
    nominal=None
    anchor=audio.index(admitted[0][4])+audio.ANCHOR-min(samples)
    if not holes and not overlaps and 0<=anchor<=4096:
        nominal=nominal_audit([samples[j] for j in range(min(samples),max(samples)+1)],ids,anchor)
    print('C545D_FORWARD_MISSED_AUDIO_READBACK,'+json.dumps(dict(cut=cut,reference_gap_ns=refs[1]-refs[0]-40000000,
        admitted=len(ids),fragments=len(fragments),sample_counts=counts,holes=holes,overlaps=overlaps,
        extent=max(samples)-min(samples)+1,admitted_extent_ticks=audio.index(admitted[-1][4]+admitted[-1][5])-audio.index(admitted[0][4]),
        mapped=mapped,nominal=nominal,physical_sync_proof=0,publication=0)),flush=True)
    expected, _, actual=video.evidence(worker,exact=True,generation=1)
    decoded=[video.read_video(path,a.ffprobe,a.ffmpeg) for path in files]
    result=video.census(decoded,expected,actual_ids=actual)
    print('C545D_FORWARD_MISSED_VIDEO_READBACK,'+json.dumps(result),flush=True)
    need(mapped['matched']==len(ids) and not holes and not overlaps and result['admitted_id_coverage_pass']==1,
         'strict old-prefix content/timing coverage')
    print('C545D_FORWARD_MISSED_PREFIX_PASS,handoff_pass=0,publication=0',flush=True)


def audit_capacity_reject(a, worker, source):
    cut=int(one(worker,r'C545D_WORKER_FORWARD_PENDING,id=(\d+),previous=\d+,ref_ns=\d+,old_end_ns=\d+,held=1,admitted=0,discarded=0,publication=0')[1])
    verify_wire_step(source,worker,cut,forward=True,unarmed=True,capacity=True,staged_reject=True)
    entry=one(worker,r'C545D_FORWARD_CAPACITY_ENTRY,old_audio=(\d+),levels=[01]/[01]/([2-5]),low_us=\d+,capacity=8,publication=0')
    need(int(entry[1])==cut,'exact accepted prefix')
    one(worker,rf'C545D_FORWARD_CAPACITY_NEGATIVE_RECHECK,id={cut+2},actual_source_valid=1,proposed_source_valid=0,captured=2,extra=1,media_unchanged=1,publication=0')
    capture=one(worker,rf'C545D_FORWARD_CAPACITY_CAPTURE,expected={entry[2]},captured=2,extra=1,pass=0,elapsed_us=(\d+),publication=0')
    need(0<int(capture[1])<240000,'bounded staged refusal')
    one(worker,r'C545D_FORWARD_EXTRA_FIFO,received=1,retired=0,discarded=1,remaining_before_cleanup=1,extra_slots=6,total_audio_slots=8,publication=0')
    one(worker,r'C545D_WORKER_FORWARD_DECLINED,old_eos=1,legacy_reconnect=0,publication=0')
    seal=one(worker,r'C545D_FORWARD_CAPACITY_NEGATIVE_TERMINAL,denied=1,prefix=1,graphs_null=1,closed=([1-4]),proof_released=2,fifo_empty=1,released=1,pass=1,recovery_pass=0,publication=0')
    audit_capacity_prefix(a,worker,source,cut,int(seal[1]),False)


def unpaced_decision(worker):
    m=one(worker,r'C545D_FORWARD_UNPACED_DECISION,id=(\d+),low_us=(\d+),levels=([0-8])/([0-8])/([0-8]),ready=([01]),capacity=([01]),output_full=([01]),pacing=0,publication=0')
    cut,low,l,r,level,ready,capacity,full=map(int,m.groups())
    need(ready==int(low>=240000 and max(l,r,level)<=1),'unpaced ordinary readiness')
    need(capacity==int(not ready and max(l,r)<=1 and 2<=level<=5 and not full),'unpaced capacity eligibility')
    h=one(worker,rf'C545D_WORKER_FORWARD_UNARMED_HEADROOM,id={cut},low_us={low},levels={l}/{r}/{level},ready={ready},publication=0')
    need(not any(x.startswith('C545D_FORWARD_PRETICKET_PACING_TIMEOUT,') for x in worker),'no artificial pacing timeout')
    return cut,low,l,r,level,ready,capacity,full


def audit_unpaced_refusal(a,worker,source):
    cut,low,l,r,level,ready,capacity,full=unpaced_decision(worker)
    need(not ready and not capacity,'outside both unchanged entry envelopes')
    one(worker,rf'C545D_FORWARD_CAPACITY_LIMIT_DECLINE,id={cut},levels={l}/{r}/{level},old_audio={cut},pending_released=1,ticket=0,publication=0')
    need(not any(x.startswith(('C545D_WORKER_FORWARD_PENDING,','C545D_FORWARD_CAPACITY_ENTRY,','C545D_FORWARD_CAPACITY_NEGATIVE,')) for x in worker),'no ticket')
    verify_wire_step(source,worker,cut,forward=True,unarmed=True,limit_reject=True,limit_levels=(l,r,level),unpaced=True)
    seal=one(worker,r'C545D_FORWARD_CAPACITY_LIMIT_TERMINAL,denied=1,prefix=1,graphs_null=1,closed=([1-4]),pass=1,recovery_pass=0,publication=0')
    audit_capacity_prefix(a,worker,source,cut,int(seal[1]),True)
    print(f'C545D_FORWARD_UNPACED_REFUSAL_READBACK,low_dwell={int(low<240000)},peer_pressure={int(max(l,r)>1)},audio_high={int(level>5)},audio_low={int(level<2)},output_full={full},old_prefix_pass=1,recovery_pass=0,publication=0',flush=True)


def audit_capacity_limit(a,worker,source):
    decline=one(worker,r'C545D_FORWARD_CAPACITY_LIMIT_DECLINE,id=(\d+),levels=([0-8])/([0-8])/([67]),old_audio=(\d+),pending_released=1,ticket=0,publication=0')
    cut,l,r,level,old=map(int,decline.groups())
    pressure='mixed' if max(l,r)>1 else 'audio_only'
    need(cut==old,'exact accepted prefix')
    need(not any(x.startswith(('C545D_WORKER_FORWARD_PENDING,','C545D_FORWARD_CAPACITY_ENTRY,','C545D_FORWARD_CAPACITY_NEGATIVE,','C545D_FORWARD_PRETICKET_PACING_TIMEOUT,')) for x in worker),'no ticket or missed pacing window')
    verify_wire_step(source,worker,cut,forward=True,unarmed=True,limit_reject=True,limit_levels=(l,r,level))
    seal=one(worker,r'C545D_FORWARD_CAPACITY_LIMIT_TERMINAL,denied=1,prefix=1,graphs_null=1,closed=([1-4]),pass=1,recovery_pass=0,publication=0')
    audit_capacity_prefix(a,worker,source,cut,int(seal[1]),True)
    # Always decode the actual accepted prefix before classifying coverage.
    # Mixed pressure must NOT satisfy the isolated-audio test.
    print(f'C545D_FORWARD_CAPACITY_REFUSAL_CENSUS,levels={l}/{r}/{level},pressure={pressure},old_prefix_pass=1,isolated_audio_coverage={int(pressure=="audio_only")},recovery_pass=0,publication=0',flush=True)
    need(a.capacity_census or pressure=='audio_only','isolated audio pressure coverage absent')


def audit_preflight_reject(a,worker,source):
    cut=int(one(worker,r'C545D_WORKER_FORWARD_PENDING,id=(\d+),previous=\d+,ref_ns=\d+,old_end_ns=\d+,held=1,admitted=0,discarded=0,publication=0')[1])
    verify_wire_step(source,worker,cut,forward=True,unarmed=True,capacity=True,staged_reject=True)
    entry=one(worker,r'C545D_FORWARD_CAPACITY_ENTRY,old_audio=(\d+),levels=[01]/[01]/([2-5]),low_us=\d+,capacity=8,publication=0')
    need(int(entry[1])==cut,'exact accepted prefix')
    capture=one(worker,rf'C545D_FORWARD_CAPACITY_CAPTURE,expected={entry[2]},captured={entry[2]},extra=(\d+),pass=1,elapsed_us=(\d+),publication=0')
    need(int(capture[1])==int(entry[2])-1 and 0<int(capture[2])<240000,'initial staged capture complete')
    close=one(worker,r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=(\d+),fragments=([1-4]),output_only=1,publication=0')
    need(0<int(close[1])<240000,'old close within original hold budget')
    pre=one(worker,r'C545D_FORWARD_EXTRA_PREFLIGHT,rows=([1-6]),verified=([1-6]),pass=0,new_admissions=0,publication=0')
    count=int(pre[1])
    need(count==int(pre[2]) and count>=int(capture[1]),'all actual extra rows passed before negative')
    marker=f'C545D_FORWARD_PREFLIGHT_NEGATIVE,id={cut+2},actual_valid=1,proposed_valid=0,output_null=1,new_admissions=0,publication=0'
    need(worker.count(marker)==1 and worker.index(marker)<next(i for i,x in enumerate(worker) if x.startswith('C545D_FORWARD_EXTRA_PREFLIGHT,')),'actual copied proof rejection before claim')
    one(worker,rf'C545D_FORWARD_EXTRA_FIFO,received={count},retired=0,discarded={count},remaining_before_cleanup={count},extra_slots=6,total_audio_slots=8,publication=0')
    one(worker,r'C545D_WORKER_CADENCE_CLEANUP,unadmitted_held=6,reserved=0,publication=0')
    one(worker,r'C545D_WORKER_TRANSFER_RESULT,stage=3,result=0,retained=3,new_audio=0,legacy_fallback=1,publication=0')
    one(worker,r'C545D_WORKER_FORWARD_DECLINED,old_eos=1,legacy_reconnect=0,publication=0')
    seal=one(worker,rf'C545D_FORWARD_PREFLIGHT_NEGATIVE_TERMINAL,denied=1,prefix=1,graphs_null=1,closed={close[2]},fifo_released=1,pass=1,recovery_pass=0,publication=0')
    audit_capacity_prefix(a,worker,source,cut,int(close[2]),False,preflight=True)
    if a.forward_guard:
        custody=f'C545D_FORWARD_GUARD_REFUSED_CUSTODY,count={close[2]},candidate_null=1,reserved=0,publication=0'
        begin=f'C545D_WORKER_FILE_GUARD_AUDIT_BEGIN,graphs_null=1,count={close[2]},publication=0'
        end='C545D_WORKER_FILE_GUARD_AUDIT_END,pass=1,handles_retained=0,publication=0'
        audited='C545D_FORWARD_GUARD_REFUSED_AUDIT,pass=1,recovery_pass=0,publication=0'
        need(all(worker.count(x)==1 for x in (custody,begin,end,audited)), 'guarded refusal audit lifecycle')
        result_index=next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_RESULT,'))
        terminal_index=next(i for i,x in enumerate(worker) if x.startswith('C545D_FORWARD_PREFLIGHT_NEGATIVE_TERMINAL,'))
        need(worker.index(marker)<worker.index(custody)<result_index<worker.index(begin)<worker.index(end)<worker.index(audited)<terminal_index,'guarded refusal audit ordering')
        need(not any(x.startswith('C545D_WORKER_TRANSFER_OLD_HASH,') for x in worker),'no prehold content hash')
        for j in range(int(close[2])):
            guard=f'C545D_WORKER_FILE_GUARD,id={j},write_denied=1,delete_denied=1,content_read=0,publication=0'
            need(worker.count(guard)==1 and worker.index(guard)<worker.index(marker),'real guard before refusal')
            match=one(worker,rf'C545D_WORKER_FILE_GUARD_HASH,id={j},sha256=([0-9a-f]{{64}}),identity_unchanged=1,publication=0')
            need(worker.index(begin)<worker.index(match[0])<worker.index(end),'protected digest before handle release')
            path=a.root/'old'/f'segment-{j:010d}.mp4'
            need(hashlib.sha256(path.read_bytes()).hexdigest()==match[1],'independent digest after guarded refusal')
        print(f'C545D_FORWARD_GUARD_NEGATIVE_READBACK_PASS,guarded={close[2]},recovery_pass=0,publication=0',flush=True)
    else:
        for j in range(int(close[2])):
            digest=one(worker,rf'C545D_WORKER_TRANSFER_OLD_HASH,id={j},sha256=([0-9a-f]{{64}}),publication=0')[1]
            path=a.root/'old'/f'segment-{j:010d}.mp4'
            need(hashlib.sha256(path.read_bytes()).hexdigest()==digest,'old MP4 unchanged since closure')
    print(f'C545D_FORWARD_PREFLIGHT_NEGATIVE_READBACK_PASS,rows={count},recovery_pass=0,publication=0',flush=True)


def partition_partial_media(worker, expected_new=7):
    """Partition only fully parsed media rows; preserve all other evidence."""
    patterns = (
        ('C545D_AUDIO_ID_ADMITTED,', audio.ADMIT),
        ('C545D_VIDEO_ID_ADMITTED,', video.ADMIT),
        ('C545D_NATIVE_FRAGMENT_TIMING,', audio.CLOSE),
    )
    old, new = [], []
    for row in worker:
        pattern = next((p for prefix,p in patterns if row.startswith(prefix)), None)
        if pattern is None:
            old.append(row)
            continue
        match = pattern.fullmatch(row)
        need(match is not None and match[1] in ('1','2'), 'partial media generation and row syntax')
        (old if match[1]=='1' else new).append(row)
    # Expected admissions plus one closed fragment. The
    # per-generation readers still validate row order, IDs, timing, decode,
    # and all original queue/guard/source/terminal evidence.
    need(len(new)==expected_new, 'partial media row census')
    return old, new


def audit_capacity_prefix(a,worker,source,cut,closed,limit,preflight=False,wire_refusal=False,preplay_wire=False,partial_wire=False,rolling_wire=False):
    one(worker,r'C545D_AUDIO_RECOVERY_TERMINAL,pid=\d+,graphs=1,pass=0')
    forbidden=('C545D_NATIVE_RECONNECT_ATTEMPT,',) if rolling_wire else ('C545D_WORKER_TRANSFER_TAKE,','C545D_NATIVE_RECONNECT_ATTEMPT,')
    if not partial_wire:
        forbidden+=('C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,')
    if not preflight:
        forbidden+=('C545D_WORKER_TRANSFER_RESULT,',)
    need(not any(x.startswith(forbidden) for x in worker),'no new owner or retry')
    if not partial_wire:
        need(not list((a.root/'restored').glob('*.mp4')), 'no new MP4')
    src, admitted, fragments=audio.evidence(source,worker,generation=1)
    ids=[x[3] for x in admitted]
    if preplay_wire:
        need(wire_refusal and preflight and limit,'isolated preplay wire prefix audit')
        need(len(ids)==cut and ids==list(range(cut)) and len(fragments)==closed,'complete old admitted prefix identity')
        invalid_truth=[x[0] for x in src if x[2]!=1]
        print(f'C545D_PREPLAY_SOURCE_TRUTH_CENSUS,rows={len(src)},invalid={len(invalid_truth)},ids={json.dumps(invalid_truth,separators=(",",":"))},publication=0',flush=True)
    else:
        need(len(ids)==cut and ids==list(range(cut)) and len(fragments)==closed and all(x[2]==1 for x in src),'complete old accepted prefix')
    one(source,r'C545D_CONTINUOUS_DUMP_DONE,rows=256,publication=0')
    generated=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_BLOCK,id=(\d+),pts_ns=(\d+),clock_ns=(\d+)'),'C545D_CONTINUOUS_SOURCE_BLOCK,')
    need([x[0] for x in generated]==list(range(256)) and all(y[1]-x[1]==40000000 and y[2]>x[2] for x,y in zip(generated,generated[1:])), 'source census and timing')
    mapping=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_MAP,local_id=(\d+),reference_id=(\d+)'),'C545D_CONTINUOUS_SOURCE_MAP,')
    need([x[0] for x in mapping]==list(range(len(mapping))) and len(mapping)>cut+(0 if limit else 2) and all(0<=x[1]<256 for x in mapping),'source mapping')
    refs=[mapping[j][1] for j in ids]
    need(refs==list(range(refs[0],refs[0]+len(refs))),'old source identity continuity')
    samples, counts, overlaps=audio.read_parts(a.root/'old',fragments,a.ffprobe,a.ffmpeg)
    need(samples and not overlaps and max(samples)-min(samples)+1==len(samples),'old decoded audio extent')
    result=audio.inspect_windows(admitted,samples)
    need(result['matched']==len(admitted) and not any(result[k] for k in ('missing_windows','unknown_windows','mismatches')),'all accepted audio decoded')
    expected,_,actual=video.evidence(worker,exact=True,generation=1)
    decoded=[video.read_video(path,a.ffprobe,a.ffmpeg) for path in sorted((a.root/'old').glob('segment-*.mp4'))]
    need(video.census(decoded,expected,actual_ids=actual)['admitted_id_coverage_pass']==1,'old accepted video decoded')
    for k,n in enumerate((len(actual[0]),len(actual[1]),len(ids))):
        q=one(worker,rf'C545D_NATIVE_LIVE_QUEUE,track={k},startup=(\d+),cursor=(\d+),sent={n},eos=1,level=0,bytes=0,pending=0')
        need(q[1]==q[2],'all old queues retired')
    if preplay_wire:
        # Separate identity/decode/custody evidence from the source-clock
        # gate. Still reject the full qualification on ANY invalid row.
        print(f'C545D_PREPLAY_PREFIX_MEDIA_CENSUS,old_audio={cut},matched={result["matched"]},video0={len(actual[0])},video1={len(actual[1])},fragments={len(fragments)},source_clock_valid={int(not invalid_truth)},recovery_pass=0,publication=0',flush=True)
        need(not invalid_truth,'complete old accepted prefix: source clock truth')
        return
    if wire_refusal:
        print(f'C545D_WIRE_CROSS_PREFIX_READBACK_PASS,old_audio={cut},video0={len(actual[0])},video1={len(actual[1])},fragments={len(fragments)},recovery_pass=0,publication=0')
        return
    label='PREFLIGHT_PREFIX' if preflight else 'LIMIT' if limit else 'NEGATIVE'
    print(f'C545D_FORWARD_CAPACITY_{label}_READBACK_PASS,old_audio={cut},video0={len(actual[0])},video1={len(actual[1])},fragments={len(fragments)},recovery_pass=0,publication=0')


def audit_natural_entry(a, worker, close, custody, level, rejection):
    close_us=int(one(worker,r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=(\d+),fragments=[1-4],output_only=1,publication=0')[1])
    post_eos_level=level
    entry_rows=[x for x in worker if x.startswith('C545D_NATURAL_ENTRY_CAPTURE,')]
    carry_rows=[x for x in worker if x.startswith('C545D_NATURAL_ENTRY_CARRY,')]
    need(len(entry_rows)==len(carry_rows) and len(entry_rows)<=1,'single entry ownership carry')
    full_entry=getattr(a,'guarded_full_entry',False)
    if full_entry:
        need(a.guarded_entry_control,'full entry requires controlled capture')
    if a.guarded_entry_control:
        need(entry_rows and a.file_guard and not a.claim_abort_pcm,'controlled entry requires guarded capture')
        control=one(worker,r'C545D_POST_REJECT_ENTRY_CONTROL,initial=\d+/\d+/\d+,observed=([12])/([12])/([12]),covered=1,outside=0,elapsed_us=(\d+),publication=0')
        need(int(control[3])==2 and worker.index(control[0])<worker.index(entry_rows[0]),'observed pressure before capture')
        if full_entry:
            need(tuple(map(int,control.groups()[:3]))==(2,2,2),'full observed pressure required')
    if entry_rows:
        need(a.natural_entry,'explicit entry coverage arm')
        cap=one(worker,r'C545D_NATURAL_ENTRY_CAPTURE,before=([12])/([12])/([12]),after=([01])/([01])/([01]),owned=7,pass=1,elapsed_us=(\d+),new_admissions=0,publication=0')
        before=tuple(map(int,cap.groups()[:3]))
        if full_entry:
            prime=one(worker,r'C545D_ENTRY_PRIME,mask=7,pass=1,elapsed_us=(\d+),publication=0')
            ready=one(worker,r'C545D_WORKER_HOLD_READY,old_audio=\d+,levels=0/0/0,low_us=\d+,publication=0')
            need(int(prime[1])<80000 and worker.index(prime[0])<worker.index(ready[0])<worker.index(control[0]),'single pre-fault prime')
            barrier=one(worker,r'C545D_ENTRY_BARRIER,parked=7,pass=1,publication=0')
            need(worker.index(control[0])<worker.index(barrier[0])<worker.index(cap[0]),'barrier release before proof')
            eos=one(worker,r'C545D_ENTRY_OUTPUT_EOS,submitted=7,observed=0,elapsed_us=(\d+),publication=0')
            drained=one(worker,r'C545D_ENTRY_DRAINED,all_six=1,empty=1,publication=0')
            need(worker.index(ready[0])<worker.index(eos[0])<worker.index(control[0]),'old output draining before capture')
            need(worker.index(barrier[0])<worker.index(drained[0])<worker.index(cap[0]),'empty at release before refill')
            need(before==(2,2,2) and int(eos[1])<=int(control[4])<80000,'full capture required')
        if a.guarded_entry_control:
            need(before[2]==2 and int(control[4])<=int(cap[7]),'control time included in hold')
        need(max(before)==2 and int(cap[7])<=close_us,'original entry bound restored by actual capture')
        entry=one(worker,rf'C545D_WORKER_HOLD_ENTRY,eligible=1,levels={before[0]}/{before[1]}/{before[2]},publication=0')
        pre=one(worker,r'C545D_PROSPECTIVE_BEFORE_EOS,pass=1,mask=7,before_eos_observed=1,fixture_only=1,new_admissions=0,publication=0')
        check=one(worker,r'C545D_PROSPECTIVE_RECHECK,pass=1,fixture_only=1,new_admissions=0,publication=0')
        carry=one(worker,r'C545D_NATURAL_ENTRY_CARRY,preowned=([12]),post_eos_pulled=([0-6]),total=([1-7]),publication=0')
        prior,post_eos_level,total=map(int,carry.groups())
        mask=sum(1<<k for k,n in enumerate(before) if n==2)
        transfer=one(worker,rf'C545D_ENTRY_PAIR_TRANSFER,mask={mask},new_admissions=0,publication=0')
        need(worker.index(close[0])<worker.index(transfer[0])<worker.index(carry[0]),'second slot transfer after closure')
        need(prior==before[2],'audio entry ownership')
        if prior==2:
            pair=one(worker,r'C545D_ENTRY_AUDIO_PAIR,verified=3,pass=1,new_admissions=0,publication=0')
            need(worker.index(pair[0])<worker.index(cap[0]),'pair proven before closure')
        else:
            need(not any(x.startswith('C545D_ENTRY_AUDIO_PAIR,') for x in worker),'no unexpected pair')
        need(total==level==post_eos_level+prior,'no duplicate first sample or extra slot')
        order=[cap[0],pre[0],entry[0],close[0],carry[0],custody[0],check[0],rejection]
        need([worker.index(x) for x in order]==sorted(worker.index(x) for x in order),'actual capture, closure, recheck and refusal order')
    else:
        one(worker,r'C545D_WORKER_HOLD_ENTRY,eligible=1,levels=[01]/[01]/[01],publication=0')
        need(not any(x.startswith(('C545D_PROSPECTIVE_BEFORE_EOS,','C545D_PROSPECTIVE_RECHECK,')) for x in worker),'no unreported prospective ownership')
    return bool(entry_rows),post_eos_level


def audit_natural_claim_abort(a, worker, source):
    """Terminal safety control: no new recording or recovery claim."""
    from c545d_refused_pcm_ci import verify
    cut = int(one(worker,r'C545D_AUDIO_OWNERSHIP_INJECTED,generation=1,local_id=(\d+),duration_ns=40000000,publication=0')[1])
    rejection = one(worker,r'C545D_WORKER_TRANSFER_REJECT,domain_mismatch=1,otherwise_eligible=1,consumed=1,old_owner_unchanged=1,new_output_null=1,new_admissions=0,publication=0')
    denied = one(worker,r'C545D_POST_REJECT_PROVENANCE_NEGATIVE,control=1,proposed_mask=3,accepted=0,old_unchanged=1,spent=1,output_null=1,output_empty=1,new_admissions=0,publication=0')
    fresh = one(worker,r'C545D_FINAL_START,spent=1,extra=([1-6]),new_packet_ns=([1-9]\d*),inferred=0,publication=0')
    extra=int(fresh[1]); blocks=2+extra
    if a.partial_expiry:
        arm=one(worker,r'C545D_NATURAL_PARTIAL_EXPIRY_ARM,take_us=(\d+),first_us=(\d+),six_us=(\d+),sent=2/2/2,fifo=([1-6]),publication=0')
        take,first,six,remaining=map(int,arm.groups())
        need(0<take<=first<=six<240000 and remaining==extra,'actual partial prefix before deadline')
        abort=one(worker,rf'C545D_NATURAL_PARTIAL_EXPIRY,elapsed_us=(\d+),remaining={extra},appsink=\d+/\d+/\d+,publication=0')
        need(int(abort[1])>=240000,'actual partial deadline expired')
        one(worker,rf'C545D_NATURAL_ABORT_POINT,point=hold_deadline,take_us={take},first_us={first},six_us={six},final_us=0,sent=2/2/2,reported=0,publication=0')
        cleanup=one(worker,rf'C545D_NATURAL_DRAIN,expired=1,elapsed_us=(\d+),audio_sent=2,isolated={extra},publication=0')
        need(int(cleanup[1])>=int(abort[1]),'actual drain time')
        one(worker,rf'C545D_WORKER_POSTCLAIM_DRAIN,reason=\d+,operator_latched=0,target_reached=0,unadmitted={extra},publication=0')
        for k in range(3):
            one(worker,rf'C545D_PARTIAL_QUEUE,track={k},sent=2,accepted=2,level=0,bytes=0,publication=0')
        one(worker,r'C545D_PARTIAL_CLOSURE,closed=1,eos=1,opened=1,fragments=1,null=1,publication=0')
        need(not any(x.startswith(('C545D_NATURAL_CLAIM_ABORT,','C545D_NATURAL_CLAIM_EXPIRED,','C545D_FINAL_ADMIT,','C545D_WORKER_POSTCLAIM_OPERATOR_CUT,','C545D_NATIVE_RECONNECT_ATTEMPT,')) for x in worker),'no cancellation, replay or restart')
        need(worker.index(arm[0])<worker.index(abort[0]),'partial arm ordering')
        blocks=extra
    elif a.claim_expiry:
        arm=one(worker,rf'C545D_NATURAL_CLAIM_EXPIRY_ARM,reserved=1,playing=0,extra={extra},elapsed_us=(\d+),new_admissions=0,publication=0')
        abort=one(worker,rf'C545D_NATURAL_CLAIM_EXPIRED,reserved=1,playing=0,extra={extra},elapsed_us=(\d+),new_admissions=0,publication=0')
        need(0<int(arm[1])<240000<=int(abort[1]),'actual original deadline expired')
        need(worker.index(fresh[0])<worker.index(arm[0])<worker.index(abort[0]),'expiry after actual reservation')
        need(not any(x.startswith('C545D_NATURAL_CLAIM_ABORT,') for x in worker),'not explicit cancellation')
    else:
        abort=one(worker,rf'C545D_NATURAL_CLAIM_ABORT,reserved=1,playing=0,extra={extra},elapsed_us=(\d+),new_admissions=0,publication=0')
        need(0<int(abort[1])<240000,'explicit cancellation before deadline')
    if not a.partial_expiry:
        cleanup=one(worker,rf'C545D_NATURAL_EARLY_CLEANUP,owned={blocks},isolated={blocks},sent=0,publication=0')
    need(worker.index(rejection[0])<worker.index(denied[0])<worker.index(fresh[0])<worker.index(abort[0])<worker.index(cleanup[0]),'actual terminal ordering')
    need(int(fresh[2])<240000000,'original fresh evidence deadline')
    terminal_result=one(worker,r'C545D_WORKER_TRANSFER_RESULT,stage=6,result=-1,retained=3,new_audio=2,legacy_fallback=0,publication=0' if a.partial_expiry else r'C545D_WORKER_TRANSFER_RESULT,stage=5,result=-1,retained=3,new_audio=0,legacy_fallback=0,publication=0')
    one(worker,r'C545D_WORKER_TRANSFER_TERMINAL,pass=0,input_null=1,old_output_null=1,input_restarts=0,publication=0')
    one(worker,r'C545D_AUDIO_RECOVERY_TERMINAL,pid=\d+,graphs=1,pass=0')
    if not a.partial_expiry:
        need(not any(x.startswith(('C545D_WORKER_TRANSFER_TAKE,','C545D_FINAL_ADMIT,','C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,')) for x in worker),'no new admission')
        need(not list((a.root/'restored').glob('*.mp4')),'no new recording')
    capture=one(worker,rf'C545D_REFUSED_PCM,blocks={blocks},saved=1,error=0,sha256=([0-9a-f]{{64}}),admitted=0,publication=0')
    data=a.claim_abort_pcm.read_bytes()
    need(hashlib.sha256(data).hexdigest()==capture[1],'isolated PCM hash')
    if a.partial_expiry:
        # A partial prefix may leave only one owned block. Check each raw
        # block independently, without changing the existing verifier.
        import struct
        from c545d_audio_marker_oracle_ci import classify
        need(len(data)==blocks*640 and 1<=blocks<=6,'partial isolated extent')
        need(all(classify(struct.unpack_from('<160h',data,i*640+160))==cut+3+i for i in range(blocks)),'partial isolated identities')
        new=[x for x in worker if x.startswith(('C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,','C545D_NATIVE_FRAGMENT_TIMING,generation=2,'))]
        # Queue evidence is emitted separately from normal success, after
        # actual EOS and zero levels/accepted counts were checked above.
        new += [f'C545D_NATIVE_LIVE_QUEUE,track={k},startup=1,cursor=1,sent=2,eos=1,level=0,bytes=0,pending=0' for k in range(3)]
        new_src,new_admitted,new_fragments=audio.evidence(source,new,generation=2)
        need(all(x[2]==1 for x in new_src) and [x[3] for x in new_admitted]==[cut+1,cut+2] and len(new_fragments)==1,'exact new prefix identity')
        new_samples,_,new_overlaps=audio.read_parts(a.root/'restored',new_fragments,a.ffprobe,a.ffmpeg)
        need(new_samples and not new_overlaps and max(new_samples)-min(new_samples)+1==len(new_samples),'new audio extent')
        result=audio.inspect_windows(new_admitted,new_samples)
        need(result['matched']==2 and not any(result[k] for k in ('missing_windows','unknown_windows','mismatches')),'new prefix decoded audio')
        expected,_,actual=video.evidence(new,exact=True,generation=2)
        need(expected==[2,2] and video.census([video.read_video(a.root/'restored'/'segment-0000000000.mp4',a.ffprobe,a.ffmpeg)],expected,actual_ids=actual)['admitted_id_coverage_pass']==1,'new prefix decoded video')
    else:
        verify(data,cut,blocks)
    selected=[x for x in worker if x.startswith(('C545D_AUDIO_ID_ADMITTED,generation=1,','C545D_VIDEO_ID_ADMITTED,generation=1,','C545D_NATIVE_FRAGMENT_TIMING,generation=1,','C545D_NATIVE_LIVE_QUEUE,'))]
    src, admitted, fragments=audio.evidence(source,selected,generation=1)
    close=one(worker,r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=\d+,fragments=([1-4]),output_only=1,publication=0')
    count=int(close[1])
    if a.claim_expiry or a.partial_expiry:
        custody=one(worker,r'C545D_NATURAL_CUSTODY,level=([0-7]),first=([01]),second=([01]),fifo=([0-5]),remaining=([0-7]),elapsed_us=(\d+),publication=0')
        level,one_owned,two_owned,queued,left,at=map(int,custody.groups())
        close_us=int(one(worker,r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=(\d+),fragments=[1-4],output_only=1,publication=0')[1])
        need(one_owned==(level>0) and two_owned==(level>1) and queued==max(0,level-2),'natural ownership balance')
        need(close_us<=at<int(arm[1]) and worker.index(close[0])<worker.index(custody[0])<worker.index(rejection[0]),'pre-refusal capture')
        if a.file_guard:
            audit_reservation(worker,denied[0],fresh[0],at,int(arm[1]))
        need(extra>queued,'independent packet beyond prior custody')
        entry_covered,post_eos_level=audit_natural_entry(a,worker,close,custody,level,rejection[0])
        print(f'C545D_NATURAL_EXPIRY_ENTRY_CENSUS,entry_coverage={int(entry_covered)},post_eos_level={post_eos_level},owned_before_refusal={level},publication=0',flush=True)
    need(len(fragments)==count,'old closed fragment census')
    # Keep the source-clock gate strict, but record the independent media
    # results first even if a source-clock observation is unavailable.
    invalid_truth=[x[0] for x in src if x[2]!=1]
    print(f'C545D_NATURAL_ABORT_SOURCE_CENSUS,fragments={count},invalid_truth={invalid_truth},publication=0',flush=True)
    ids=[x[3] for x in admitted]
    need(ids==list(range(ids[0],cut)),'old accepted prefix ends before cut')
    files=sorted((a.root/'old').glob('segment-*.mp4'))
    need(len(files)==count,'old file count')
    if a.file_guard:
        need(a.claim_expiry != a.partial_expiry,'guarded expiry only')
        checks=[one(worker,rf'C545D_POST_REJECT_GUARD_CHECK,stage={stage},count={count},pass=1,hash_verified=0,publication=0')[0] for stage in ('initial','recheck','final','expired')]
        guards=[one(worker,rf'C545D_WORKER_FILE_GUARD,id={j},write_denied=1,delete_denied=1,content_read=0,publication=0')[0] for j in range(count)]
        if a.partial_expiry:
            owned=one(worker,rf'C545D_POST_REJECT_GUARD_PARTIAL_CUSTODY,count={count},candidate_null=1,reserved=1,audio=2,publication=0')[0]
            need(worker.index(cleanup[0])<worker.index('C545D_PARTIAL_CLOSURE,closed=1,eos=1,opened=1,fragments=1,null=1,publication=0')<worker.index(checks[3]),'drain before deferred custody')
        else:
            owned=one(worker,rf'C545D_POST_REJECT_GUARD_EXPIRED_CUSTODY,count={count},candidate_null=1,reserved=1,new_admissions=0,publication=0')[0]
        disposition=one(worker,rf'C545D_POST_REJECT_GUARD_DISPOSITION,deferred={count},local_closed=0,close_errors=0,publication=0')[0]
        begin=one(worker,rf'C545D_WORKER_FILE_GUARD_AUDIT_BEGIN,graphs_null=1,count={count},publication=0')[0]
        finish=one(worker,r'C545D_WORKER_FILE_GUARD_AUDIT_END,pass=1,handles_retained=0,publication=0')[0]
        terminal=one(worker,r'C545D_POST_REJECT_GUARD_EXPIRED_AUDIT,pass=1,recovery_pass=0,publication=0')[0]
        result=terminal_result[0]
        need(max(worker.index(g) for g in guards)<worker.index(checks[0])<worker.index(rejection[0])<worker.index(checks[1])<worker.index(denied[0])<worker.index(checks[2])<worker.index(fresh[0])<worker.index(abort[0])<worker.index(checks[3])<worker.index(owned)<worker.index(disposition)<worker.index(result)<worker.index(begin)<worker.index(finish)<worker.index(terminal),'guarded expiry custody ordering')
        need(not any(x.startswith('C545D_WORKER_TRANSFER_OLD_HASH,') for x in worker),'no hold hash')
        hashes=[re.fullmatch(r'C545D_WORKER_FILE_GUARD_HASH,id=(\d+),sha256=([0-9a-f]{64}),identity_unchanged=1,publication=0',x) for x in worker if x.startswith('C545D_WORKER_FILE_GUARD_HASH,')]
        need(all(worker.index(begin)<i<worker.index(finish) for i,x in enumerate(worker) if x.startswith('C545D_WORKER_FILE_GUARD_HASH,')),'deferred hash ordering')
    else:
        hashes=[re.fullmatch(r'C545D_WORKER_TRANSFER_OLD_HASH,id=(\d+),sha256=([0-9a-f]{64}),publication=0',x) for x in worker if x.startswith('C545D_WORKER_TRANSFER_OLD_HASH,')]
    need(len(hashes)==count and all(h is not None for h in hashes),'old hash census')
    for i,(path,h) in enumerate(zip(files,hashes)):
        need(int(h[1])==i and path.name==f'segment-{i:010d}.mp4' and hashlib.sha256(path.read_bytes()).hexdigest()==h[2],'old MP4 unchanged')
    samples,_,overlaps=audio.read_parts(a.root/'old',fragments,a.ffprobe,a.ffmpeg)
    need(samples and not overlaps and max(samples)-min(samples)+1==len(samples),'old audio extent')
    result=audio.inspect_windows(admitted,samples)
    need(result['matched']==len(admitted) and not any(result[k] for k in ('missing_windows','unknown_windows','mismatches')),'old audio identities')
    expected,_,actual=video.evidence(selected,exact=True,generation=1)
    need(video.census([video.read_video(path,a.ffprobe,a.ffmpeg) for path in files],expected,actual_ids=actual)['admitted_id_coverage_pass']==1,'old video coverage')
    mapping=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_MAP,local_id=(\d+),reference_id=(\d+)'),'C545D_CONTINUOUS_SOURCE_MAP,')
    end=cut+blocks+(2 if a.partial_expiry else 0)
    need([x[0] for x in mapping]==list(range(len(mapping))) and end<len(mapping),'source mapping coverage')
    refs=[mapping[i][1] for i in range(cut-1,end+1)]
    need(refs==list(range(refs[0],refs[0]+len(refs))),'continuous source identities')
    print(f'C545D_NATURAL_ABORT_MEDIA_CENSUS,old_audio={len(ids)},fragments={count},isolated_blocks={blocks},old_immutable=1,source_clock_valid={int(not invalid_truth)},recovery_pass=0,publication=0',flush=True)
    need(not invalid_truth,'old source clock truth')
    label='PARTIAL_EXPIRY' if a.partial_expiry else 'EXPIRY' if a.claim_expiry else 'ABORT'
    print(f'C545D_NATURAL_CLAIM_{label}_READBACK_PASS,old_audio={len(ids)},isolated_blocks={blocks},isolated_ms={blocks*40},old_immutable=1,recovery_pass=0,publication=0',flush=True)


def audit_wire_cross_refusal(a,worker,source):
    import struct
    from c545d_audio_marker_oracle_ci import classify
    cut=int(one(worker,r'C545D_AUDIO_OWNERSHIP_INJECTED,generation=1,local_id=(\d+),duration_ns=40000000,publication=0')[1])
    audit=one(worker,r'C545D_WIRE_CROSS_AUDIT,exact=1/1,legacy_mask=3,strict_denied_mask=3,compared=1,residual_ns=(\d+),arrival_delta_ns=(\d+),pass=1,audit_only=1,publication=0')
    need(int(audit[1])>5000000 and int(audit[2])<=10000000000,'actual distinct-tick contradiction')
    denial=one(worker,r'C545D_WIRE_CROSS_REFUSAL,denied=1,candidate_null=1,new_admissions=0,owned=([12]),isolated=([12]),consumed=1,publication=0')
    blocks=int(denial[1])
    need(int(denial[2])==blocks,'all owned audio isolated')
    result=one(worker,r'C545D_WORKER_TRANSFER_RESULT,stage=\d+,result=0,retained=\d+,new_audio=0,legacy_fallback=1,publication=0')
    terminal=one(worker,r'C545D_WIRE_CROSS_TERMINAL,denied=1,prefix=1,graphs_null=1,closed=([1-4]),pass=1,recovery_pass=0,publication=0')
    close=one(worker,r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=(\d+),fragments=([1-4]),output_only=1,publication=0')
    count=int(close[2])
    need(count==int(terminal[1]) and int(close[1])<240000 and worker.index(close[0])<worker.index(denial[0])<worker.index(audit[0])<worker.index(result[0])<worker.index(terminal[0]),'actual closure, refusal and terminal order')
    need(not any(x.startswith(('C545D_WORKER_CADENCE_PREPARED,','C545D_WORKER_CADENCE_SIX_ADMITTED,','C545D_AUDIO_RECOVERY_GRAPH,generation=2,','C545D_WORKER_HOLD_RESULT,')) for x in worker),'no grant, graph restart or legacy reconnect')
    verify_wire_step(source,worker,cut,wire_refuse_blocks=blocks)
    capture=one(worker,rf'C545D_REFUSED_PCM,blocks={blocks},saved=1,error=0,sha256=([0-9a-f]{{64}}),admitted=0,publication=0')
    data=a.wire_cross_refuse_pcm.read_bytes()
    need(len(data)==blocks*640 and hashlib.sha256(data).hexdigest()==capture[1],'isolated PCM extent and hash')
    need(all(classify(struct.unpack_from('<160h',data,i*640+160))==cut+1+i for i in range(blocks)),'independent isolated PCM identities')
    files=sorted((a.root/'old').glob('segment-*.mp4'))
    hashes=[re.fullmatch(r'C545D_WORKER_TRANSFER_OLD_HASH,id=(\d+),sha256=([0-9a-f]{64}),publication=0',x) for x in worker if x.startswith('C545D_WORKER_TRANSFER_OLD_HASH,')]
    need(len(files)==len(hashes)==count and all(h is not None for h in hashes),'old hash census')
    for i,(path,h) in enumerate(zip(files,hashes)):
        need(int(h[1])==i and path.name==f'segment-{i:010d}.mp4' and hashlib.sha256(path.read_bytes()).hexdigest()==h[2],'old MP4 unchanged')
    audit_capacity_prefix(a,worker,source,cut,count,True,preflight=True,wire_refusal=True)
    print(f'C545D_WIRE_CROSS_REFUSAL_READBACK_PASS,isolated_blocks={blocks},isolated_ms={blocks*40},old_immutable=1,recovery_pass=0,publication=0')


def audit_preplay_wire_refuse(a,worker,source):
    """A real sender report must contradict reserved audio evidence before
    PLAYING. A scheduling request or an unrelated terminal failure is not PASS."""
    from c545d_refused_pcm_ci import verify
    one(worker,r'C545D_PREBOUND_STATIC,output_null=1,queues_empty=1,location_checked=1,limits_checked=1,publication=0')
    cut=int(one(worker,r'C545D_AUDIO_OWNERSHIP_INJECTED,generation=1,local_id=(\d+),duration_ns=40000000,publication=0')[1])
    ready=one(worker,r'C545D_WORKER_HOLD_READY,old_audio=(\d+),levels=[01]/[01]/[01],low_us=(\d+),publication=0')
    split=one(worker,r'C545D_WORKER_TRANSFER_SPLIT_WINDOW,opened=2,closed=1,old_audio=(\d+),close_ns=(\d+),last_audio_pts_ns=(\d+),publication=0')
    need(int(ready[1])==int(split[1])==cut and int(ready[2])>=240000 and 0<int(split[2])<int(split[3]),'actual prior split')
    close=one(worker,r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=(\d+),fragments=2,output_only=1,publication=0')
    # Independent-source mode uses an actual source-identity conflict
    # instead of the separate generic provenance-negative fixture.
    one(worker,r'C545D_RETAINED_SOURCE_CONTRACT,pass=1,changed_sender=2,conflicting_sr=2,actual_rtsp=0,publication=0')
    rejection=one(worker,r'C545D_WORKER_TRANSFER_REJECT,domain_mismatch=1,otherwise_eligible=1,consumed=1,old_owner_unchanged=1,new_output_null=1,new_admissions=0,publication=0')
    conflict=one(worker,r'C545D_SECOND_SOURCE_NEGATIVE,exact_before=1,proposal_conflict=1,new_admissions=0,publication=0')
    failed_window=one(worker,r'C545D_REJECT_FRESH_WINDOW,first=7,second=7,source_same=3,conflict_denied=1,rc=0,rows=0,inferred=0,reason=8,fixture_only=1,new_admissions=0,publication=0')
    window=one(worker,r'C545D_REJECT_FRESH_WINDOW,first=7,second=7,source_same=7,conflict_denied=1,rc=0,rows=6,inferred=0,reason=0,fixture_only=1,new_admissions=0,publication=0')
    denied=one(worker,r'C545D_SOURCE_PROPOSAL_DENIED,verified_live=1,control=1,accepted=0,old_unchanged=1,spent=1,new_admissions=0,publication=0')
    need(not any(x.startswith(('C545D_POST_REJECT_PROVENANCE_NEGATIVE,','C545D_BOUND_SOURCE,','C545D_POST_REJECT_ACTUAL_CANDIDATE,')) for x in worker),'independent-source negative only')
    reservation=one(worker,r'C545D_FINAL_RESERVATION,owner=1,stopped=0,epoch_same=1,ticket_same=1,within=1,elapsed_us=(\d+),reserved=1,publication=0')
    fresh=one(worker,r'C545D_FINAL_START,spent=1,extra=([1-6]),new_packet_ns=([1-9]\d*),inferred=0,publication=0')
    extra=int(fresh[1]); blocks=extra+2
    need(int(close[1])<=int(reservation[1])<240000 and int(fresh[2])<240000000,'original hold deadline')
    natural=one(worker,r'C545D_NATURAL_CUSTODY,level=([0-7]),first=([01]),second=([01]),fifo=([0-5]),remaining=([0-7]),elapsed_us=(\d+),publication=0')
    level,first_owned,second_owned,queued,remaining,at=map(int,natural.groups())
    need(first_owned==(level>0) and second_owned==(level>1) and queued==max(0,level-2) and extra>queued,'natural ownership balance and independent packet')
    audit_natural_entry(a,worker,close,natural,level,rejection[0])
    audit_reservation(worker,denied[0],fresh[0],at,int(reservation[1]))
    later=one(worker,rf'C545D_FINAL_WINDOW,pass=1,extra={extra},post_packet=1,rows=0/0/0,elapsed_us=(\d+),publication=0')
    need(int(later[1])<240000 and worker.index(denied[0])<worker.index(later[0])<worker.index(reservation[0]),'actual fresh window before reservation')
    partial=a.partial_wire_refuse
    counts=[1,1,2] if a.four_wire else [2,2,2]
    sent_text='/'.join(map(str,counts))
    marker='C545D_FOUR_WIRE' if a.four_wire else 'C545D_PARTIAL_WIRE'
    elapsed='four_us' if a.four_wire else 'six_us'
    wire_marker='C545D_PARTIAL_WIRE_REFUSAL' if partial else 'C545D_POST_ACTIVATION_WIRE_REFUSAL' if a.postactivation_wire_refuse else 'C545D_PREPLAY_WIRE_REFUSAL'
    report=one(worker,wire_marker+r',requested=1,conflict=1,initial_current=0,result=0,hold_ns=(\d+),request_ns=(\d+),check_ns=(\d+),decision_ns=(\d+),old_version=(\d+),new_version=(\d+),session=1,ssrc=(\d+),old_tick=(\d+),old_ntp=(\d+),old_arrival_ns=(\d+),new_tick=(\d+),new_ntp=(\d+),new_arrival_ns=(\d+),residual_ns=(\d+),publication=0')
    hold,request,checked,decision,old_version,new_version,ssrc,ot,on,oa,nt,nn,na,residual=map(int,report.groups())
    need(0<old_version<new_version<=32 and oa<request<=na<=checked<=decision<hold+240000000 and checked<request+40000000 and na-oa<=10000000000,'actual late receiver ordering')
    need((request-hold)//1000>=int(reservation[1]),'request after reservation')
    one(worker,rf'C545D_RESERVATION_SR,rows={9+extra},versions={old_version}/[1-9]\d*,current=1,reserved=1,publication=0')
    if partial:
        one(worker,rf'C545D_PREPLAY_SR,checked=1,result=1,versions=[1-9]\d*/[1-9]\d*,playing=1,sent={sent_text},publication=0')
        activation=one(worker,r'C545D_POST_ACTIVATION_SR,checked=1,initial_current=1,result=1,activation_return_ns=(\d+),set_rc=[123],observed_rc=0,state=0,pending=0,zero_before_null=0,publication=0')
        arm=one(worker,rf'{marker}_ARM,take_us=(\d+),first_us=(\d+),{elapsed}=(\d+),sent={sent_text},fifo={extra},publication=0')
        take,first,prefix_us=map(int,arm.groups())
        need(hold+int(reservation[1])*1000<=int(activation[1])<=hold+take*1000+999 and take<=first<=prefix_us<240000 and hold+prefix_us*1000<=request,'actual prefix admissions before wire request')
        decision_row=one(worker,rf'{marker}_DECISION,denied=1,sent={sent_text},fifo={extra},publication=0')
        proof=one(worker,rf'C545D_PARTIAL_REJOIN,baseline=1,checked={9+extra},versions=(\d+)/(\d+),at_ns=(\d+),recheck=0,rechecked=7,bad=2/0,new_versions=(\d+)/(\d+),after_ns=(\d+),publication=0')
        bv0,bv1,bat,av0,av1,aat=map(int,proof.groups())
        reservation_sr=one(worker,rf'C545D_RESERVATION_SR,rows={9+extra},versions={old_version}/([1-9]\d*),current=1,reserved=1,publication=0')
        need(bv0==old_version and bv1==int(reservation_sr[1]) and av0>=new_version and av1>=bv1 and av0<=32 and av1<=32,'same original evidence and later stable revision')
        need(hold+prefix_us*1000<=bat<=request<=na<=checked<=aat<=decision,'actual accepted-prefix rejoin and denial ordering')
        need(worker.index(arm[0])<worker.index(decision_row[0])<worker.index(proof[0])<worker.index(report[0]),'partial wire decision before cleanup report')
        blocks=extra
    elif a.postactivation_wire_refuse:
        one(worker,rf'C545D_PREPLAY_SR,checked=1,result=1,versions=[1-9]\d*/[1-9]\d*,playing=1,sent=0/0/0,publication=0')
        activation=one(worker,r'C545D_POST_ACTIVATION_SR,checked=1,initial_current=0,result=0,activation_return_ns=(\d+),set_rc=([123]),observed_rc=([123]),state=([1-4]),pending=([0-4]),zero_before_null=1,publication=0')
        returned,_,_,state,pending=map(int,activation.groups())
        need(hold+int(reservation[1])*1000<=returned<=request and (state==4 or pending==4),'actual PLAYING request returned before wire request; may be pending')
        need(worker.index(reservation[0])<worker.index(activation[0])<worker.index(report[0]),'post-activation refusal evidence order')
    else:
        one(worker,r'C545D_PREPLAY_SR,checked=1,result=0,versions=[1-9]\d*/[1-9]\d*,playing=0,sent=0/0/0,publication=0')
        need(not any(x.startswith('C545D_POST_ACTIVATION_SR,') for x in worker),'pre-activation arm did not activate')
    anchor=one(source,r'C545D_SOURCE_AUDIO_SR_CLOCK_ANCHOR,monotonic=1,rate=1,bracket_ns=(\d+),publication=0')
    need(int(anchor[1])<=1000000,'bounded one-time clock anchor')
    configs=[x for x in source if x.startswith('C545D_SOURCE_AUDIO_SR_CLOCK_CONFIG,')]
    need(configs==['C545D_SOURCE_AUDIO_SR_CLOCK_CONFIG,clock_time=1,publication=0']*2,'both source RTP managers use clock time')
    for stream in ('stream1','stream6'):
        one(source,rf'C545D_SOURCE_AUDIO_SR_CLOCK_BIND,stream={stream},same=1,publication=0')
    one(source,r'C545D_SOURCE_LATE_SR_REQUEST,valid=1,scheduled=[01],publication=0')
    need(not any(x.startswith('C545D_SOURCE_AUDIO_SR_ERROR,') for x in source),'sender evidence valid')
    one(source,rf'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc={ssrc},tick={ot},original={on},wire={on}')
    sent=one(source,rf'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc={ssrc},tick={nt},original=(\d+),wire={nn}')
    need(int(sent[1])-nn==12111000*(1<<32)//1000000000,'actual serialized SR shift')
    for tick,ntp in ((ot,on),(nt,nn)):
        one(worker,rf'C545D_RECEIVER_SR,track=0,ssrc={ssrc},tick={tick},ntp={ntp},session=1')
    d=(nt-ot)&0xffffffff
    if d>=0x80000000: d-=1<<32
    need(d!=0 and abs(d)<=80000,'distinct tick horizon')
    projection=on*1000000000//(1<<32)+(1 if d>0 else -1)*(abs(d)*1000000000//8000)
    need(abs(projection-nn*1000000000//(1<<32))==residual>5000000,'independent SR projection contradiction')
    if partial:
        cleanup=one(worker,rf'C545D_NATURAL_DRAIN,expired=[01],elapsed_us=(\d+),audio_sent=2,isolated={blocks},publication=0')
        need(int(cleanup[1])*1000+999>=decision-hold,'drain after actual wire decision')
        one(worker,rf'C545D_WORKER_POSTCLAIM_DRAIN,reason=\d+,operator_latched=0,target_reached=0,unadmitted={blocks+6-sum(counts)},publication=0')
        for k in range(3):
            one(worker,rf'C545D_PARTIAL_QUEUE,track={k},sent={counts[k]},accepted={counts[k]},level=0,bytes=0,publication=0')
        closure=one(worker,r'C545D_PARTIAL_CLOSURE,closed=1,eos=1,opened=1,fragments=1,null=1,publication=0')
        need(worker.index(decision_row[0])<worker.index(cleanup[0])<worker.index(closure[0]),'partial prefix drained and sealed')
    else:
        cleanup=one(worker,rf'C545D_NATURAL_EARLY_CLEANUP,owned={blocks},isolated={blocks},sent=0,publication=0')
    for stage in ('initial','recheck','final','sr_refused'):
        one(worker,rf'C545D_POST_REJECT_GUARD_CHECK,stage={stage},count=2,pass=1,hash_verified=0,publication=0')
    custody=one(worker,r'C545D_PREFIX_SR_CUSTODY,count=2,sent=1/1/2,publication=0' if a.four_wire else r'C545D_POST_REJECT_GUARD_PARTIAL_SR_CUSTODY,count=2,candidate_null=1,reserved=1,audio=2,publication=0' if partial else r'C545D_POST_REJECT_GUARD_SR_REFUSED_CUSTODY,count=2,candidate_null=1,reserved=1,new_admissions=0,publication=0')
    one(worker,r'C545D_POST_REJECT_GUARD_DISPOSITION,deferred=2,local_closed=0,close_errors=0,publication=0')
    result=one(worker,r'C545D_WORKER_TRANSFER_RESULT,stage=6,result=-1,retained=3,new_audio=2,legacy_fallback=0,publication=0' if partial else r'C545D_WORKER_TRANSFER_RESULT,stage=5,result=-1,retained=3,new_audio=0,legacy_fallback=0,publication=0')
    one(worker,r'C545D_WORKER_TRANSFER_TERMINAL,pass=0,input_null=1,old_output_null=1,input_restarts=0,publication=0')
    begin=one(worker,r'C545D_WORKER_FILE_GUARD_AUDIT_BEGIN,graphs_null=1,count=2,publication=0')
    finish=one(worker,r'C545D_WORKER_FILE_GUARD_AUDIT_END,pass=1,handles_retained=0,publication=0')
    terminal=one(worker,r'C545D_POST_REJECT_GUARD_SR_REFUSED_AUDIT,pass=1,recovery_pass=0,publication=0')
    order=[close[0],natural[0],rejection[0],conflict[0],failed_window[0],window[0],denied[0],later[0],reservation[0],fresh[0]]
    # Reservation/final-start logs are deferred until drain in partial mode.
    if partial:
        order=order[:8]+[arm[0],decision_row[0],reservation[0],fresh[0],cleanup[0],closure[0],custody[0],report[0]]
    else:
        order += [report[0],custody[0],cleanup[0]]
    order += [result[0],begin[0],finish[0],terminal[0]]
    need([worker.index(x) for x in order]==sorted(worker.index(x) for x in order),'actual refusal and custody order')
    forbidden=('C545D_FINAL_ADMIT,','C545D_WORKER_TRANSFER_TAKE,','C545D_AUDIO_RECOVERY_GRAPH,generation=2,','C545D_NATIVE_RECONNECT_ATTEMPT,')
    if not partial:
        forbidden+=('C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,')
        need(not list((a.root/'restored').glob('*.mp4')),'no new MP4')
    need(not any(x.startswith(forbidden) for x in worker),'no full recovery or reconnect')
    pcm=one(worker,rf'C545D_REFUSED_PCM,blocks={blocks},saved=1,error=0,sha256=([0-9a-f]{{64}}),admitted=0,publication=0')
    data=a.preplay_wire_refuse_pcm.read_bytes()
    need(hashlib.sha256(data).hexdigest()==pcm[1],'isolated PCM digest')
    old_worker=worker
    if partial:
        import struct
        from c545d_audio_marker_oracle_ci import classify
        need(len(data)==blocks*640 and 1<=blocks<=6,'partial isolated extent')
        need(all(classify(struct.unpack_from('<160h',data,i*640+160))==cut+3+i for i in range(blocks)),'isolated unadmitted audio identities')
        old_worker,new=partition_partial_media(worker,sum(counts)+1)
        # The actual queue rows above have independently proved each count.
        new += [f'C545D_NATIVE_LIVE_QUEUE,track={k},startup=1,cursor=1,sent={counts[k]},eos=1,level=0,bytes=0,pending=0' for k in range(3)]
        new_src,new_admitted,new_fragments=audio.evidence(source,new,generation=2)
        need(all(x[2]==1 for x in new_src) and [x[3] for x in new_admitted]==[cut+1,cut+2] and len(new_fragments)==1,'exact new prefix identity')
        restored=sorted((a.root/'restored').glob('*.mp4'))
        need(len(restored)==1 and restored[0].name=='segment-0000000000.mp4','one sealed partial MP4')
        before_read=hashlib.sha256(restored[0].read_bytes()).hexdigest()
        new_samples,_,new_overlaps=audio.read_parts(a.root/'restored',new_fragments,a.ffprobe,a.ffmpeg)
        need(new_samples and not new_overlaps and max(new_samples)-min(new_samples)+1==len(new_samples),'new audio extent')
        inspected=audio.inspect_windows(new_admitted,new_samples)
        need(inspected['matched']==2 and not any(inspected[k] for k in ('missing_windows','unknown_windows','mismatches')),'new prefix decoded audio')
        expected,_,actual=video.evidence(new,exact=True,generation=2)
        need(expected==counts[:2] and video.census([video.read_video(restored[0],a.ffprobe,a.ffmpeg)],expected,actual_ids=actual)['admitted_id_coverage_pass']==1,'new prefix decoded video')
        need(hashlib.sha256(restored[0].read_bytes()).hexdigest()==before_read,'partial MP4 unchanged')
        if a.four_wire:
            print(f'C545D_FOUR_MEDIA,audio={cut+1}/{cut+2},left={actual[0][0]},right={actual[1][0]},sha256={before_read},unchanged=1',flush=True)
        mapping=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_MAP,local_id=(\d+),reference_id=(\d+)'),'C545D_CONTINUOUS_SOURCE_MAP,')
        end=cut+2+blocks
        need(end<len(mapping),'source coverage of partial prefix and isolated tail')
        refs=[mapping[i][1] for i in range(cut-1,end+1)]
        need(refs==list(range(refs[0],refs[0]+len(refs))),'continuous identities across accepted and isolated prefix')
    else:
        verify(data,cut,blocks)
    files=sorted((a.root/'old').glob('segment-*.mp4'))
    need(len(files)==2,'both old files')
    for j,path in enumerate(files):
        one(worker,rf'C545D_WORKER_FILE_GUARD,id={j},write_denied=1,delete_denied=1,content_read=0,publication=0')
        digest=one(worker,rf'C545D_WORKER_FILE_GUARD_HASH,id={j},sha256=([0-9a-f]{{64}}),identity_unchanged=1,publication=0')
        need(worker.index(begin[0])<worker.index(digest[0])<worker.index(finish[0]) and path.name==f'segment-{j:010d}.mp4' and hashlib.sha256(path.read_bytes()).hexdigest()==digest[1],'protected independent old digest')
    audit_capacity_prefix(a,old_worker,source,cut,2,True,preflight=True,wire_refusal=True,preplay_wire=True,partial_wire=partial)
    label='C545D_FOUR_WIRE_READBACK_PASS' if a.four_wire else 'C545D_PARTIAL_WIRE_REFUSE_READBACK_PASS' if partial else 'C545D_POST_ACTIVATION_WIRE_REFUSE_READBACK_PASS' if a.postactivation_wire_refuse else 'C545D_PREPLAY_WIRE_REFUSE_READBACK_PASS'
    print(f'{label},old_audio={cut},isolated_blocks={blocks},old_immutable=1,new_admissions={sum(counts) if partial else 0},recovery_pass=0,publication=0',flush=True)


def audit_partial_compatible(worker,source,extra,final_us,rolling_refuse=False):
    report=one(worker,r'C545D_PARTIAL_WIRE_COMPATIBLE,requested=1,observed=1,initial_current=0,result=1,hold_ns=(\d+),request_ns=(\d+),check_ns=(\d+),decision_ns=(\d+),old_version=(\d+),new_version=(\d+),session=1,ssrc=(\d+),old_tick=(\d+),old_ntp=(\d+),old_arrival_ns=(\d+),new_tick=(\d+),new_ntp=(\d+),new_arrival_ns=(\d+),residual_ns=(\d+),publication=0')
    hold,request,checked,decision,ov,nv,ssrc,ot,on,oa,nt,nn,na,residual=map(int,report.groups())
    need(0<ov<nv<=32 and oa<request<=na<=checked<=decision<min(hold+240000000,request+40000000) and na-oa<=10000000000,'compatible real wire deadline')
    arm=one(worker,rf'C545D_PARTIAL_WIRE_ARM,take_us=(\d+),first_us=(\d+),six_us=(\d+),sent=2/2/2,fifo={extra},publication=0')
    take,first,six=map(int,arm.groups())
    proof=one(worker,rf'C545D_PARTIAL_REJOIN,baseline=1,checked={9+extra},versions=(\d+)/(\d+),at_ns=(\d+),recheck=1,rechecked={9+extra},bad=3/0,new_versions=(\d+)/(\d+),after_ns=(\d+),publication=0')
    bv0,bv1,bat,av0,av1,aat=map(int,proof.groups())
    res=one(worker,rf'C545D_RESERVATION_SR,rows={9+extra},versions={ov}/([1-9]\d*),current=1,reserved=1,publication=0')
    need(bv0==ov and bv1==int(res[1]) and nv<=av0<=32 and bv1<=av1<=32,'compatible stable revision join')
    need(take<=first<=six and hold+six*1000<=bat<=request<=na<=checked<=aat<=decision<=hold+final_us*1000+999<hold+240001000,'six rows then report then remaining audio')
    one(worker,rf'C545D_PARTIAL_COMPATIBLE_DECISION,pass=1,sent=2/2/2,fifo={extra},publication=0')
    one(source,r'C545D_SOURCE_LATE_SR_REQUEST,valid=1,scheduled=[01],publication=0')
    need(int(one(source,r'C545D_SOURCE_AUDIO_SR_CLOCK_ANCHOR,monotonic=1,rate=1,bracket_ns=(\d+),publication=0')[1])<=1000000,'bounded fixture clock')
    need([x for x in source if x.startswith('C545D_SOURCE_AUDIO_SR_CLOCK_CONFIG,')]==['C545D_SOURCE_AUDIO_SR_CLOCK_CONFIG,clock_time=1,publication=0']*2,'both clock configs')
    for stream in ('stream1','stream6'):
        one(source,rf'C545D_SOURCE_AUDIO_SR_CLOCK_BIND,stream={stream},same=1,publication=0')
    need(not any(x.startswith('C545D_SOURCE_AUDIO_SR_ERROR,') for x in source),'valid sender evidence')
    reports=[re.fullmatch(r'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc=\d+,tick=\d+,original=(\d+),wire=(\d+)',x) for x in source if x.startswith('C545D_SOURCE_AUDIO_SR_REPORT,')]
    if rolling_refuse:
        arm_source=one(source,r'C545D_SOURCE_ROLLING_SR_ARM,index=(\d+),packets=(\d+),publication=0')
        first_shift,packets=map(int,arm_source.groups())
        one(source,r'C545D_SOURCE_ROLLING_SR_REQUEST,valid=1,scheduled=[01],publication=0')
        full=audio.rows(source,re.compile(r'C545D_SOURCE_AUDIO_SR_REPORT,index=(\d+),packets=(\d+),ssrc=(\d+),tick=(\d+),original=(\d+),wire=(\d+)'),'C545D_SOURCE_AUDIO_SR_REPORT,')
        need(0<first_shift<len(full)<=32 and packets>=90 and packets<=full[first_shift][1] and [x[0] for x in full]==list(range(len(full))),'second sender arm and report census')
        shift=12111000*(1<<32)//1000000000
        need(all(x[4]-x[5]==(shift if x[0]>=first_shift else 0) for x in full),'only second arm shifts actual wire SR')
        need(source.index(arm_source[0])<next(i for i,x in enumerate(source) if x.startswith(f'C545D_SOURCE_AUDIO_SR_REPORT,index={first_shift},')),'sender arm before first altered report')
    else:
        need(reports and all(m and m[1]==m[2] for m in reports),'no sender SR mutation')
    for tick,ntp in ((ot,on),(nt,nn)):
        one(source,rf'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc={ssrc},tick={tick},original={ntp},wire={ntp}')
        one(worker,rf'C545D_RECEIVER_SR,track=0,ssrc={ssrc},tick={tick},ntp={ntp},session=1')
    d=(nt-ot)&0xffffffff
    if d>=0x80000000: d-=1<<32
    need(d!=0 and abs(d)<=80000,'distinct tick horizon')
    projected=on*1000000000//(1<<32)+(1 if d>0 else -1)*(abs(d)*1000000000//8000)
    need(abs(projected-nn*1000000000//(1<<32))==residual<=5000000,'independent compatible projection')


def audit_rolling_sr(worker,extra,final_us,terminal=False):
    partial=one(worker,rf'C545D_PARTIAL_REJOIN,baseline=1,checked={9+extra},versions=\d+/\d+,at_ns=\d+,recheck=1,rechecked={9+extra},bad=3/0,new_versions=(\d+)/(\d+),after_ns=\d+,publication=0')
    prior=tuple(map(int,partial.groups()))
    hold=int(one(worker,r'C545D_PARTIAL_TIMING_DETAIL,hold_ns=(\d+),health_done_ns=\d+,levels_done_ns=\d+,guard_done_ns=\d+,request_return_ns=\d+,publication=0')[1])
    summary=one(worker,r'C545D_ROLLING_SR_SUMMARY,rows=(\d+),changes=(\d+),crossed=0,versions=(\d+)/(\d+),publication=0')
    total,changes,v0,v1=map(int,summary.groups())
    # Derive the census from the drained queues and actual accepted row IDs.
    # The video count depends on finite fixture scheduling, not a fixed 30.
    sent=[]
    for k in range(3):
        q=one(worker,rf'C545D_PARTIAL_QUEUE,track={k},sent=(\d+),accepted=(\d+),level=0,bytes=0,publication=0' if terminal else rf'C545D_WORKER_NEXT_QUEUE,track={k},startup=1,cursor=1,sent=(\d+),eos=1,level=0,bytes=0,pending=0')
        n=int(q[1])
        if terminal:
            need(n==int(q[2]),'terminal actual accepted queue census')
        prefix=('C545D_AUDIO_ID_ADMITTED,generation=2,row=' if k==2 else
                f'C545D_VIDEO_ID_ADMITTED,generation=2,track={k},row=')
        admitted=[re.match(r'(\d+),',x[len(prefix):]) for x in worker if x.startswith(prefix)]
        need(n>=(2+extra if k==2 else 2) and len(admitted)==n and all(admitted),
             'complete rolling accepted track census')
        need([int(m[1]) for m in admitted]==list(range(n)),'contiguous rolling accepted rows')
        sent.append(n)
    need(total==sum(sent)-6-extra and (total>=10 if terminal else changes>0),'actual post-FIFO admissions and revision coverage')
    pattern=r'C545D_ROLLING_SR_REJOIN,track=([012]),row=(\d+),old=(\d+)/(\d+),new=(\d+)/(\d+),checked=4,check_ns=(\d+),return_ns=(\d+),stable=1,publication=0'
    rows=[re.fullmatch(pattern,x) for x in worker if x.startswith('C545D_ROLLING_SR_REJOIN,')]
    need(len(rows)==changes and all(rows),'complete rolling rejoin census')
    last=hold+final_us*1000
    for m in rows:
        k,row,o0,o1,n0,n1,checked,returned=map(int,m.groups())
        need((o0,o1)==prior and o0<=n0<=32 and o1<=n1<=32 and (n0,n1)!=prior,'monotonic revision chain')
        need(last<=checked<=returned,'ordered post-FIFO revision and admission')
        need(row>=(2+extra if k==2 else 2),'outside accepted prefix and held FIFO')
        for observer,old,new in ((0,o0,n0),(1,o1,n1)):
            for version in range(old+1,new+1):
                sr=one(worker,rf'C545D_POST_RESERVATION_SR_ROW,track={observer},version={version},session=\d+,ssrc=\d+,tick=\d+,ntp=\d+,arrival_ns=(\d+),relation=2,publication=0')
                need(hold+final_us*1000<=hold+int(sr[1])<=checked,'actual later receiver row before rolling check')
        admit_prefix=(f'C545D_AUDIO_ID_ADMITTED,generation=2,row={row},' if k==2 else f'C545D_VIDEO_ID_ADMITTED,generation=2,track={k},row={row},')
        admitted=[x for x in worker if x.startswith(admit_prefix)]
        need(len(admitted)==1 and worker.index(m[0])<worker.index(admitted[0]),'rejoin bound to actual accepted row')
        prior=(n0,n1);last=returned
    need(prior==(v0,v1),'final rolling snapshot')
    return sent


def audit_rolling_refuse(a,worker,source,old_count,extra,final_us):
    sent=audit_rolling_sr(worker,extra,final_us,terminal=True)
    total=sum(sent)-6-extra
    hold=int(one(worker,r'C545D_PARTIAL_TIMING_DETAIL,hold_ns=(\d+),health_done_ns=\d+,levels_done_ns=\d+,guard_done_ns=\d+,request_return_ns=\d+,publication=0')[1])
    arm=one(worker,r'C545D_ROLLING_SR_ARM,published=1,rows=(\d+),sent=(\d+)/(\d+)/(\d+),versions=(\d+)/(\d+),request_ns=(\d+),return_ns=(\d+),publication=0')
    rows_at,al,ar,aa,av0,av1,request,published=map(int,arm.groups())
    need(10<=rows_at<=total and al>2 and ar>2 and aa>2+extra and rows_at==al+ar+aa-6-extra and hold+final_us*1000<=request<=published,'post-FIFO actual accepted arm')
    wire=one(worker,r'C545D_ROLLING_SR_WIRE_DENIAL,qualified=1,request_ns=(\d+),decision_ns=(\d+),version=(\d+),ssrc=(\d+),old_tick=(\d+),old_ntp=(\d+),old_arrival_ns=(\d+),new_tick=(\d+),new_ntp=(\d+),new_arrival_ns=(\d+),residual_ns=(\d+),publication=0')
    req,decision,version,ssrc,ot,on,oa,nt,nn,na,residual=map(int,wire.groups())
    if a.rolling_sr_natural:
        one(source,r'C545D_SOURCE_ROLLING_SR_NATURAL,early_request=0,publication=0')
        one(source,r'C545D_SOURCE_ROLLING_SR_REQUEST,valid=1,scheduled=0,publication=0')
        one(worker,rf'C545D_ROLLING_SR_NATURAL_DECISION,arrival_ns={na},decision_ns={decision},publication=0')
        need(req==request and oa<request<=na<request+1500000000 and max(na,published)<=decision<na+100000000 and av0<version<=32,'natural wire arrival and bounded receiver decision')
    else:
        need(not any(x.startswith(('C545D_SOURCE_ROLLING_SR_NATURAL,','C545D_ROLLING_SR_NATURAL_DECISION,')) for x in source+worker),'forced wire mode isolated')
        need(req==request and oa<request<=na<request+40000000 and max(na,published)<=decision<request+100000000 and av0<version<=32,'actual post-FIFO wire contradiction timing')
    receiver=one(worker,rf'C545D_POST_RESERVATION_SR_ROW,track=0,version={version},session=1,ssrc={ssrc},tick={nt},ntp={nn},arrival_ns=(\d+),relation=2,publication=0')
    need(hold+int(receiver[1])==na,'actual receiver insertion and version')
    one(source,rf'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc={ssrc},tick={ot},original={on},wire={on}')
    report=one(source,rf'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc={ssrc},tick={nt},original=(\d+),wire={nn}')
    need(int(report[1])-nn==12111000*(1<<32)//1000000000,'exact actual wire shift')
    for tick,ntp in ((ot,on),(nt,nn)):
        one(worker,rf'C545D_RECEIVER_SR,track=0,ssrc={ssrc},tick={tick},ntp={ntp},session=1')
    d=(nt-ot+2**31)%2**32-2**31
    need(0<abs(d)<=80000 and abs(on*1000000000//(1<<32)+d*125000-nn*1000000000//(1<<32))==residual>5000000,'independent signed RTP/SR projection contradiction')
    reject=one(worker,r'C545D_ROLLING_SR_REFUSED,track=([012]),row=(\d+),result=0,checked=(\d+),bad=2/([23]),old=(\d+)/(\d+),new=(\d+)/(\d+),at_ns=(\d+),pushed=0,publication=0')
    k,row,checked,bad,o0,o1,n0,n1,at=map(int,reject.groups())
    summary=one(worker,r'C545D_ROLLING_SR_SUMMARY,rows=\d+,changes=\d+,crossed=0,versions=(\d+)/(\d+),publication=0')
    need(row==sent[k] and checked==bad+1 and (bad==2 or k==2) and (o0,o1)==tuple(map(int,summary.groups())) and av0<=o0<n0<=32 and av1<=o1<=n1<=32 and version<=n0 and na<=at<=decision,'stable failed exact frontier lookup before candidate push')
    trace=[re.fullmatch(r'C545D_ROLLING_SR_ACCEPTED,track=([012]),row=(\d+),versions=(\d+)/(\d+),check_ns=(\d+),return_ns=(\d+),stable=1,publication=0',x) for x in worker if x.startswith('C545D_ROLLING_SR_ACCEPTED,')]
    need(len(trace)==total and all(trace),'all actual post-FIFO enqueue brackets')
    cursor=[2,2,2+extra]
    last=hold+final_us*1000
    for i,m in enumerate(trace):
        track,r,v0,v1,begin,end=map(int,m.groups())
        need(r==cursor[track] and last<=begin<=end<=na and v0<version,'no accepted row overlaps or follows contradictory insertion')
        prefix=f'C545D_AUDIO_ID_ADMITTED,generation=2,row={r},' if track==2 else f'C545D_VIDEO_ID_ADMITTED,generation=2,track={track},row={r},'
        identity=[x for x in worker if x.startswith(prefix)]
        need(len(identity)==1 and worker.index(m[0])<worker.index(identity[0])<worker.index(reject[0]),'actual accepted row before refusal')
        cursor[track]+=1;last=end
        if i+1==rows_at:
            need(cursor==[al,ar,aa] and (v0,v1)==(av0,av1) and end<=request,'actual prefix when second request published')
    need(cursor==sent and worker.index(arm[0])<worker.index(wire[0])<worker.index(reject[0]),'actual admission and refusal order')
    need(not any(x.startswith(('C545D_ROLLING_SR_CROSS_STOP,','C545D_NATIVE_RECONNECT_ATTEMPT,','C545D_AUDIO_RECOVERY_GRAPH,generation=3,','C545D_AUDIO_ID_ADMITTED_OVERFLOW,','C545D_VIDEO_ID_ADMITTED_OVERFLOW,')) for x in worker),'no crossing/reconnect/overflow')
    cut=int(one(worker,r'C545D_AUDIO_OWNERSHIP_INJECTED,generation=1,local_id=(\d+),duration_ns=40000000,publication=0')[1])
    need(cut==old_count and 2+extra<sent[2]<50,'actual finite accepted prefix, not full recovery')
    drain=one(worker,rf'C545D_NATURAL_DRAIN,expired=[01],elapsed_us=(\d+),audio_sent={sent[2]},isolated=([01]),publication=0')
    blocks=int(drain[2])
    need(hold+int(drain[1])*1000+999>=decision,'drain follows qualified decision')
    pending=int(one(worker,r'C545D_WORKER_POSTCLAIM_DRAIN,reason=2,operator_latched=0,target_reached=0,unadmitted=([1-3]),publication=0')[1])
    need(blocks<=pending,'unadmitted owned audio census')
    closure=one(worker,r'C545D_PARTIAL_CLOSURE,closed=1,eos=1,opened=1,fragments=1,null=1,publication=0')
    for stage in ('initial','recheck','final','sr_refused'):
        one(worker,rf'C545D_POST_REJECT_GUARD_CHECK,stage={stage},count=2,pass=1,hash_verified=0,publication=0')
    custody=one(worker,rf'C545D_ROLLING_SR_CUSTODY,count=2,candidate_null=1,reserved=1,sent={sent[0]}/{sent[1]}/{sent[2]},publication=0')
    one(worker,r'C545D_POST_REJECT_GUARD_DISPOSITION,deferred=2,local_closed=0,close_errors=0,publication=0')
    result=one(worker,rf'C545D_WORKER_TRANSFER_RESULT,stage=6,result=-1,retained=3,new_audio={sent[2]},legacy_fallback=0,publication=0')
    one(worker,r'C545D_WORKER_TRANSFER_TERMINAL,pass=0,input_null=1,old_output_null=1,input_restarts=0,publication=0')
    begin=one(worker,r'C545D_WORKER_FILE_GUARD_AUDIT_BEGIN,graphs_null=1,count=2,publication=0')
    finish=one(worker,r'C545D_WORKER_FILE_GUARD_AUDIT_END,pass=1,handles_retained=0,publication=0')
    terminal=one(worker,r'C545D_POST_REJECT_GUARD_SR_REFUSED_AUDIT,pass=1,recovery_pass=0,publication=0')
    order=[reject[0],drain[0],closure[0],custody[0],result[0],begin[0],finish[0],terminal[0]]
    need([worker.index(x) for x in order]==sorted(worker.index(x) for x in order),'qualified drain and terminal custody order')
    pcm=a.rolling_sr_refuse_pcm
    if blocks:
        import struct
        from c545d_audio_marker_oracle_ci import classify
        m=one(worker,r'C545D_REFUSED_PCM,blocks=1,saved=1,error=0,sha256=([0-9a-f]{64}),admitted=0,publication=0')
        data=pcm.read_bytes()
        need(len(data)==640 and hashlib.sha256(data).hexdigest()==m[1] and classify(struct.unpack_from('<160h',data,160))==cut+1+sent[2],'isolated next unadmitted audio identity and digest')
    else:
        need(not pcm.exists() and not any(x.startswith('C545D_REFUSED_PCM,') for x in worker),'no owned audio to isolate')
    old_worker,new=partition_partial_media(worker,sum(sent)+1)
    new += [f'C545D_NATIVE_LIVE_QUEUE,track={k},startup=1,cursor=1,sent={n},eos=1,level=0,bytes=0,pending=0' for k,n in enumerate(sent)]
    new_src,new_admitted,new_fragments=audio.evidence(source,new,generation=2)
    need(all(x[2]==1 for x in new_src) and [x[3] for x in new_admitted]==list(range(cut+1,cut+1+sent[2])) and len(new_fragments)==1,'exact new accepted audio prefix')
    restored=sorted((a.root/'restored').glob('*.mp4'))
    need(len(restored)==1 and restored[0].name=='segment-0000000000.mp4','one independently sealed new MP4')
    samples,_,overlaps=audio.read_parts(a.root/'restored',new_fragments,a.ffprobe,a.ffmpeg)
    need(samples and not overlaps and max(samples)-min(samples)+1==len(samples),'new audio extent')
    inspected=audio.inspect_windows(new_admitted,samples)
    need(inspected['matched']==sent[2] and not any(inspected[k] for k in ('missing_windows','unknown_windows','mismatches')),'all accepted audio independently decoded')
    expected,_,actual=video.evidence(new,exact=True,generation=2)
    need(expected==sent[:2] and video.census([video.read_video(restored[0],a.ffprobe,a.ffmpeg)],expected,actual_ids=actual)['admitted_id_coverage_pass']==1,'all accepted video independently decoded')
    mapping=audio.rows(source,re.compile(r'C545D_CONTINUOUS_SOURCE_MAP,local_id=(\d+),reference_id=(\d+)'),'C545D_CONTINUOUS_SOURCE_MAP,')
    end=cut+sent[2]+blocks
    need(end<len(mapping),'source coverage of accepted and isolated prefix')
    refs=[mapping[i][1] for i in range(cut-1,end+1)]
    need(refs==list(range(refs[0],refs[0]+len(refs))),'continuous source identities across cut and isolated tail')
    files=sorted((a.root/'old').glob('segment-*.mp4'))
    need(len(files)==2,'both old MP4')
    for j,path in enumerate(files):
        one(worker,rf'C545D_WORKER_FILE_GUARD,id={j},write_denied=1,delete_denied=1,content_read=0,publication=0')
        digest=one(worker,rf'C545D_WORKER_FILE_GUARD_HASH,id={j},sha256=([0-9a-f]{{64}}),identity_unchanged=1,publication=0')
        need(worker.index(begin[0])<worker.index(digest[0])<worker.index(finish[0]) and path.name==f'segment-{j:010d}.mp4' and hashlib.sha256(path.read_bytes()).hexdigest()==digest[1],'protected old digest')
    audit_capacity_prefix(a,old_worker,source,cut,2,True,preflight=True,wire_refusal=True,preplay_wire=True,partial_wire=True,rolling_wire=True)
    if a.rolling_sr_observe:
        timing=one(worker,r'C545D_PARTIAL_TIMING_DETAIL,hold_ns=(\d+),health_done_ns=(\d+),levels_done_ns=(\d+),guard_done_ns=(\d+),request_return_ns=(\d+),publication=0')
        h,health,levels_done,guard,request_return=map(int,timing.groups())
        reserved_us=int(one(worker,r'C545D_PRECLAIM_TIMING,step=9,name=reservation,reached=1,elapsed_us=(\d+),publication=0')[1])
        need(h==hold and hold<=health<=levels_done<=guard<=hold+reserved_us*1000+999<hold+240001000 and request_return>=guard,'actual final same-handle guard before reservation, not log emission time')
        observation=one(worker,r'C545D_ROLLING_SR_OBSERVATION,reason=([12]),healthy=1,samples=([1-9]\d*),arrival_ns=(\d+),decision_ns=(\d+),begin_ns=(\d+),end_ns=(\d+),limit_ns=(\d+),version=(\d+)/(\d+),initial=(\d+)/(\d+)/(\d+),levels=(\d+)/(\d+)/(\d+),peak=(\d+)/(\d+)/(\d+),isolated=([01]),pulled=0,pushed=0,publication=0')
        reason,polls,arrival,dec,beg,end,limit,first,last,*counts=map(int,observation.groups())
        initial,levels,peak,isolated=counts[:3],counts[3:6],counts[6:9],counts[9]
        need(arrival==na and dec==decision and first==version and isolated==blocks and first<=last<=32,'observation anchored to actual refusal')
        need(na<=decision<=beg<limit==na+240000000 and beg<=end and polls>=1,'bounded terminal observation actually entered')
        need(all(0<=x<=y<=z<=8 for x,y,z in zip(initial,levels,peak)),'bounded existing queue occupancy')
        need((reason==1 and end>=limit) or (reason==2 and (max(levels[:2])>=8 or levels[2]+isolated>=8)),'explicit terminal observation stop')
        need(worker.index(closure[0])<worker.index(custody[0])<worker.index(observation[0])<worker.index(result[0]),'no observation before closure or after terminal result')
        # Use only complete numeric receiver-ring rows, with absolute
        # insertion times. No sender scheduling time substitutes for receipt.
        reports=[]
        for v in range(first,last+1):
            m=one(worker,rf'C545D_POST_RESERVATION_SR_ROW,track=0,version={v},session=(\d+),ssrc=(\d+),tick=(\d+),ntp=(\d+),arrival_ns=(\d+),relation=2,publication=0')
            sess,ss,tick,ntp,relative=map(int,m.groups())
            when=hold+relative
            need(when<=end,'observed SR before snapshot completion')
            if sess==1 and ss==ssrc:
                one(worker,rf'C545D_RECEIVER_SR,track=0,ssrc={ssrc},tick={tick},ntp={ntp},session=1')
                one(source,rf'C545D_SOURCE_AUDIO_SR_REPORT,index=\d+,packets=\d+,ssrc={ssrc},tick={tick},original=\d+,wire={ntp}')
                reports.append((tick,ntp,when))
        need(reports and reports[0]==(nt,nn,na) and all(x[2]<=y[2] for x,y in zip(reports,reports[1:])),'exact contradictory and subsequent same-source SRs')
        from c545d_sr_pattern_ci import classify_sr_pattern
        # Only a diagnostic of the old anchor plus observed later rows;
        # not a fresh-domain proof and not a clock-truth assertion.
        within=[(t,n) for t,n,when in reports if when<=min(end,limit)]
        pattern=classify_sr_pattern([(ot,on),*within],8000)
        subsequent=[when-na for _,_,when in reports[1:] if when<=min(end,limit)]
        within100=sum(delta<=100000000 for delta in subsequent)
        measured=min(end,limit)-na
        print(f'C545D_ROLLING_SR_OBSERVATION_READBACK_PASS,covered_ns={measured},reason={reason},later_sr={len(subsequent)},within100={within100},pattern={pattern["pattern"]},audio_queue={levels[2]},recovery_pass=0,publication=0',flush=True)
    else:
        need(not any(x.startswith('C545D_ROLLING_SR_OBSERVATION,') for x in worker),'observation mode isolated')
    if a.rolling_sr_natural:
        print(f'C545D_ROLLING_SR_NATURAL_READBACK_PASS,arm_to_arrival_ns={na-request},arrival_to_decision_ns={decision-na},recovery_pass=0,publication=0',flush=True)
    print(f'C545D_ROLLING_SR_REFUSE_READBACK_PASS,old_audio={cut},new_audio={sent[2]},new_video={sent[0]}/{sent[1]},isolated={blocks},crossed=0,recovery_pass=0,publication=0',flush=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('root', type=Path)
    p.add_argument('--ffprobe', required=True)
    p.add_argument('--ffmpeg', required=True)
    p.add_argument('--natural-custody', action='store_true')
    p.add_argument('--independent-source', action='store_true')
    p.add_argument('--preplay-rejoin-control', action='store_true')
    p.add_argument('--preplay-wire-refuse-pcm', type=Path)
    p.add_argument('--postactivation-wire-refuse', action='store_true')
    p.add_argument('--four-wire', action='store_true')
    p.add_argument('--partial-wire-refuse', action='store_true')
    p.add_argument('--partial-wire-compatible', action='store_true')
    p.add_argument('--rolling-sr', action='store_true')
    p.add_argument('--rolling-sr-refuse-pcm', type=Path)
    p.add_argument('--rolling-sr-natural', action='store_true')
    p.add_argument('--rolling-sr-observe', action='store_true')
    p.add_argument('--refresh-trace', action='store_true')
    p.add_argument('--guarded-entry-control', action='store_true')
    p.add_argument('--guarded-full-entry', action='store_true')
    p.add_argument('--natural-entry', action='store_true')
    p.add_argument('--claim-abort-pcm', type=Path)
    p.add_argument('--claim-expiry', action='store_true')
    p.add_argument('--partial-expiry', action='store_true')
    p.add_argument('--final-start', action='store_true')
    p.add_argument('--bind-source', action='store_true')
    p.add_argument('--post-reject-entry', action='store_true')
    p.add_argument('--post-reject', action='store_true')
    p.add_argument('--fresh-anchor', action='store_true')
    p.add_argument('--cadence-fresh', action='store_true')
    p.add_argument('--cadence-control', action='store_true')
    p.add_argument('--sr-step', action='store_true')
    p.add_argument('--wire-cross-refuse-pcm', type=Path)
    p.add_argument('--forward-pending', action='store_true')
    p.add_argument('--forward-unarmed', action='store_true')
    p.add_argument('--forward-backlog', action='store_true')
    p.add_argument('--forward-capacity', action='store_true')
    p.add_argument('--unpaced', action='store_true')
    p.add_argument('--unpaced-refusal', action='store_true')
    p.add_argument('--capacity-reject', action='store_true')
    p.add_argument('--preflight-reject', action='store_true')
    p.add_argument('--capacity-limit', action='store_true')
    p.add_argument('--capacity-census', action='store_true')
    p.add_argument('--missed-forward', action='store_true')
    p.add_argument('--after-split', action='store_true')
    p.add_argument('--continue-split', action='store_true')
    p.add_argument('--file-guard', action='store_true')
    p.add_argument('--forward-guard', action='store_true')
    p.add_argument('--postclaim-retry', action='store_true')
    p.add_argument('--postclaim-stop', action='store_true')
    a = p.parse_args()
    need(not a.claim_expiry or a.claim_abort_pcm is not None,'expiry requires terminal readback')
    need(not a.partial_expiry or (a.claim_abort_pcm is not None and not a.claim_expiry),'partial expiry isolated')
    need(not a.natural_entry or (a.natural_custody and a.final_start and a.post_reject and (not a.claim_abort_pcm or a.claim_expiry or a.partial_expiry) and not a.post_reject_entry),'natural entry isolated')
    need(not a.post_reject_entry or (a.post_reject and a.after_split), 'entry custody requires post-reject after split')
    # Independent-source plus an actual prior split is a distinct guarded
    # fixture. Require the existing after-split census and both file guards;
    # do not waive any ownership, deadline or independent media check.
    guarded_independent_split = (a.after_split and a.independent_source and a.file_guard and a.natural_custody and a.natural_entry and not (a.claim_abort_pcm or a.refresh_trace or a.guarded_entry_control or a.guarded_full_entry))
    need(not a.preplay_rejoin_control or (guarded_independent_split and a.final_start and a.post_reject), 'preplay rejoin control isolated')
    post_guard = a.post_reject and a.file_guard and a.final_start and a.natural_custody and (not a.claim_abort_pcm or a.claim_expiry or a.partial_expiry) and not (a.post_reject_entry or a.bind_source or (a.after_split and not guarded_independent_split))
    need(not a.post_reject or not (a.fresh_anchor or a.cadence_fresh or (a.file_guard and not post_guard) or a.continue_split or a.postclaim_retry or a.postclaim_stop), 'post-rejection isolated except prior ordinary split or guarded final start')
    need(not a.postclaim_stop or (a.file_guard and not a.after_split and not a.continue_split and not a.postclaim_retry), 'postclaim stop requires guard only')
    need(not a.postclaim_retry or (a.file_guard and not a.after_split and not a.continue_split), 'postclaim retry requires guard only')
    need(not (a.after_split and a.continue_split), 'choose one split mode')
    need(not a.fresh_anchor or not (a.after_split or a.continue_split or a.file_guard or a.postclaim_retry or a.postclaim_stop), 'fresh anchor isolated')
    need(not a.forward_guard or (a.file_guard and a.cadence_fresh and a.sr_step and a.forward_pending and a.forward_unarmed and a.forward_capacity and not (a.capacity_limit or a.capacity_reject or a.unpaced or a.missed_forward or a.forward_backlog or a.cadence_control or a.postclaim_retry or a.postclaim_stop)), 'guarded forward arm isolated')
    need(not a.cadence_fresh or not (a.fresh_anchor or a.after_split or a.continue_split or (a.file_guard and not a.forward_guard) or a.postclaim_retry or a.postclaim_stop), 'cadence fresh isolated')
    need(not a.cadence_control or a.cadence_fresh, 'control requires cadence-fresh')
    need(not a.sr_step or (a.cadence_fresh and not a.cadence_control), 'wire SR trial isolated')
    need(not a.forward_pending or a.sr_step, 'forward pending requires wire SR')
    need(not a.forward_unarmed or a.forward_pending, 'unarmed requires forward pending')
    need(not a.forward_backlog or (a.forward_unarmed and not a.missed_forward), 'backlog requires autonomous positive forward fixture')
    need(not a.forward_capacity or (a.forward_unarmed and not a.forward_backlog and not a.missed_forward), 'capacity arm isolated')
    need(not a.missed_forward or a.forward_unarmed, 'missed audit requires unarmed forward')
    target_audio = 125 if a.continue_split else 50
    target_fragments = 2 if a.continue_split else 1
    worker = (a.root / 'worker.stderr').read_text(encoding='utf-8-sig').splitlines()
    source = (a.root / 'server.stdout').read_text(encoding='utf-8-sig').splitlines()
    need(not a.postactivation_wire_refuse or a.preplay_wire_refuse_pcm,'post-activation wire arm requires independent PCM audit')
    need(not a.four_wire or a.partial_wire_refuse,'four-row negative only')
    need(not a.partial_wire_refuse or (a.preplay_wire_refuse_pcm and not a.postactivation_wire_refuse),'partial wire arm isolated')
    need(not a.rolling_sr or a.partial_wire_compatible,'rolling SR fixture isolated')
    need(not a.rolling_sr_refuse_pcm or (a.rolling_sr and guarded_independent_split and not a.preplay_wire_refuse_pcm),'rolling refusal isolated')
    need(not a.rolling_sr_natural or a.rolling_sr_refuse_pcm,'natural SR refusal isolated')
    need(not a.rolling_sr_observe or a.rolling_sr_natural,'terminal observation isolated')
    need(not a.partial_wire_compatible or (guarded_independent_split and a.final_start and a.post_reject and not (a.preplay_wire_refuse_pcm or a.partial_wire_refuse or a.preplay_rejoin_control or a.sr_step)), 'compatible wire arm isolated')
    if a.preplay_wire_refuse_pcm:
        need(guarded_independent_split and a.final_start and a.post_reject and not a.preplay_rejoin_control,'late wire refusal isolated')
        audit_preplay_wire_refuse(a,worker,source)
        return
    if a.wire_cross_refuse_pcm:
        need(a.cadence_fresh and a.sr_step and not a.forward_pending and not a.post_reject and not a.claim_abort_pcm, "wire refusal isolated")
        audit_wire_cross_refusal(a,worker,source)
        return
    if a.claim_abort_pcm:
        need(a.natural_custody and a.final_start and a.post_reject,'claim abort isolated')
        audit_natural_claim_abort(a,worker,source)
        return
    need(not a.unpaced or (a.forward_unarmed and not (a.forward_backlog or a.capacity_limit or a.capacity_reject or a.missed_forward)), 'unpaced selection isolated')
    need(not a.unpaced_refusal or (a.unpaced and not a.forward_capacity), 'unpaced refusal isolated')
    if a.unpaced_refusal:
        audit_unpaced_refusal(a,worker,source)
        return
    if a.unpaced:
        cut,low,l,r,level,ready,capacity,full=unpaced_decision(worker)
        need((ready or capacity) and bool(capacity)==a.forward_capacity, 'actual selected unpaced positive arm')
    if a.forward_capacity and not a.missed_forward:
        need(not any(x.startswith('C545D_FORWARD_PRETICKET_PACING_TIMEOUT,') for x in worker),'pacing window failed')
    need(not a.capacity_census or a.capacity_limit,'census requires capacity limit refusal')
    if a.capacity_limit:
        need(a.forward_capacity and not a.capacity_reject and not a.missed_forward,'isolated limit arm')
        audit_capacity_limit(a,worker,source)
        return
    if a.preflight_reject:
        need(a.forward_capacity and not (a.capacity_limit or a.capacity_reject or a.unpaced or a.missed_forward),'isolated preflight negative')
        audit_preflight_reject(a,worker,source)
        return
    if a.capacity_reject:
        need(a.forward_capacity and not a.missed_forward,'staged negative requires isolated capacity arm')
        audit_capacity_reject(a,worker,source)
        return
    if a.missed_forward:
        audit_missed_forward(a,worker,source)
        return
    if a.postclaim_retry:
        graph3 = next(i for i,x in enumerate(worker) if x.startswith('C545D_AUDIO_RECOVERY_GRAPH,generation=3,'))
        recovered_worker = worker[graph3:]
        one(recovered_worker, r'C545D_AUDIO_RECOVERY_TERMINAL,pid=\d+,graphs=3,pass=1')
        worker = worker[:graph3]
        cut = one(worker, r'C545D_WORKER_POSTCLAIM_TRANSPORT,qualified=1,source_read=1,pressure=0,new_audio=(\d+),publication=0')
        target_audio = int(cut[1])
        need(50 <= target_audio < 125, 'qualified actual cut')
    if a.postclaim_stop:
        stop_ready = one(worker, r'C545D_WORKER_POSTCLAIM_STOP_READY,new_audio=(\d+),publication=0')
        stop_cut = one(worker, r'C545D_WORKER_POSTCLAIM_OPERATOR_CUT,new_audio=(\d+),publication=0')
        target_audio = int(stop_cut[1])
        need(50 <= int(stop_ready[1]) <= target_audio < 125, 'actual external stop before finite target')
        one(worker, r'C545D_WORKER_POSTCLAIM_DRAIN,reason=4,operator_latched=1,target_reached=0,unadmitted=[0-3],publication=0')
        need(not any(x.startswith(('C545D_NATIVE_RECONNECT_ATTEMPT,','C545D_WORKER_POSTCLAIM_FAILED,','C545D_WORKER_TRANSFER_RETRY_SEALED,','C545D_AUDIO_RECOVERY_GRAPH,generation=3,')) for x in worker), 'operator stop must not restart')
    if a.forward_capacity:
        ready = one(worker, r'C545D_FORWARD_CAPACITY_ENTRY,old_audio=(\d+),levels=([01])/([01])/([2-5]),low_us=(\d+),capacity=8,publication=0')
        old_count, l, r, entry_level, low = map(int, ready.groups())
        need(not any(x.startswith('C545D_WORKER_HOLD_READY,') for x in worker), 'separate capacity arm, not ordinary readiness')
        captured = one(worker, rf'C545D_FORWARD_CAPACITY_CAPTURE,expected={entry_level},captured={entry_level},extra=(\d+),pass=1,elapsed_us=(\d+),publication=0')
        need(int(captured[1]) == entry_level-1 and 0 < int(captured[2]) < 240000, 'exact staged backlog custody')
    else:
        ready = one(worker, r'C545D_WORKER_HOLD_READY,old_audio=(\d+),levels=[01]/[01]/[01],low_us=(\d+),publication=0')
        old_count, low = map(int, ready.groups())
        need(low >= 240000, 'precut readiness')
    close = one(worker, r'C545D_WORKER_HOLD_CLOSE,pass=1,elapsed_us=(\d+),fragments=([1-4]),output_only=1,publication=0')
    close_us, count = map(int, close.groups())
    if a.after_split:
        window = one(worker, r'C545D_WORKER_TRANSFER_SPLIT_WINDOW,opened=2,closed=1,old_audio=(\d+),close_ns=(\d+),last_audio_pts_ns=(\d+),publication=0')
        before, boundary, audio_pts = map(int, window.groups())
        need(count == 2 and before == old_count and boundary > 0 and audio_pts > boundary, 'actual split before injection')
    clock_generation = 2 if a.fresh_anchor or a.cadence_fresh or a.post_reject else 1
    if a.fresh_anchor:
        marker = 'C545D_WORKER_FRESH_ANCHOR,mask=7,old_cadence=1,old_generation=1,new_generation=2,same_domain_fixture=1,old_clock_unchanged=1,new_admissions=0,publication=0'
        need(worker.count(marker)==1 and worker.index(marker)<next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_TAKE,')), 'fresh anchor before ownership')
    else:
        need(not any(x.startswith('C545D_WORKER_FRESH_ANCHOR,') for x in worker), 'unexpected fresh anchor')
    take = int(one(worker, rf'C545D_WORKER_TRANSFER_TAKE,old=1,new=2,elapsed_us=(\d+),clock_generation={clock_generation},publication=0')[1])
    first = int(one(worker, rf'C545D_WORKER_TRANSFER_FIRST_TRIPLET,elapsed_us=(\d+),clock_generation={clock_generation},publication=0')[1])
    need(0 < close_us <= take <= first < 240000, 'hold/ownership/actual admission deadline')
    if a.cadence_fresh:
        old_refusal = one(worker, r'C545D_REJECT_OLD_CADENCE,track=2,delta_ns=(\d+),expected_ns=(\d+),nonoverlap=1,old_accept=0,publication=0')
        need(abs(int(old_refusal[1])-int(old_refusal[2])) > 5000000, 'old cadence comparator rejection')
        controls = [x for x in worker if x.startswith('C545D_WORKER_CADENCE_CONTROL,')]
        if a.cadence_control:
            control = one(worker, r'C545D_WORKER_CADENCE_CONTROL,track=2,normal_delta_ns=(\d+),shadow_delta_ns=(\d+),shift_ns=20000000,actual_clock_unchanged=1,media_unchanged=1,fixture_only=1,publication=0')
            normal, shadow = map(int, control.groups())
            need(abs(normal-int(old_refusal[2])) <= 5000000 and shadow-normal==20000000 and shadow==int(old_refusal[1]), 'paired normal/shadow comparator')
            need(worker.index(controls[0]) < next(i for i,x in enumerate(worker) if x.startswith('C545D_REJECT_OLD_CADENCE,')), 'control before rejection')
        else:
            need(not controls, 'no synthetic comparator in natural trial')
        one(worker, r'C545D_WORKER_CADENCE_CLEANUP,unadmitted_held=0,reserved=1,publication=0')
        old_source = 'C545D_WORKER_CADENCE_OLD_SOURCE,old=7,same=7,exact_key=1,clock_truth=0,publication=0'
        need(worker.count(old_source)==1, 'old admitted source association')
        marker = 'C545D_WORKER_CADENCE_PREPARED,old_cadence_mask=4,rows=6,source_same=7,inferred=0,fixture_only=1,new_admissions=0,publication=0'
        need(old_source in worker and marker in worker and worker.index(old_source)<worker.index(marker), 'old source before fresh preparation')
        need(worker.count(marker)==1 and worker.index(marker)<next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_TAKE,')), 'fresh proof before ownership')
        six = int(one(worker, r'C545D_WORKER_CADENCE_SIX_ADMITTED,rows=6,elapsed_us=(\d+),clock_generation=2,publication=0')[1])
        need(first <= six < 240000, 'six actual admissions before hold deadline')
        need(not any(x.startswith('C545D_WORKER_TRANSFER_REJECT,') for x in worker), 'no consumed authority')
    if a.post_reject_entry:
        # A favorable <=1 entry is not evidence for the new custody path.
        capture_rows = [x for x in worker if x.startswith('C545D_POST_REJECT_ENTRY_CAPTURE,')]
        need(len(capture_rows)<=1, 'single entry capture attempt')
        if capture_rows:
            cap = one(worker, r'C545D_POST_REJECT_ENTRY_CAPTURE,before=([12])/([12])/([12]),after=([01])/([01])/([01]),owned=7,pass=1,elapsed_us=(\d+),new_admissions=0,publication=0')
            levels = tuple(map(int,cap.groups()[:3]))
            need(max(levels)==2 and 0<=int(cap[7])<=close_us, 'actual backlog and capture within hold')
            entry = f'C545D_WORKER_HOLD_ENTRY,eligible=1,levels={levels[0]}/{levels[1]}/{levels[2]},publication=0'
            need(worker.count(entry)==1 and worker.index(capture_rows[0])<worker.index(entry), 'actual entry census')
        else:
            one(worker, r'C545D_WORKER_HOLD_ENTRY,eligible=1,levels=[01]/[01]/[01],publication=0')
        pre = 'C545D_PROSPECTIVE_BEFORE_EOS,pass=1,mask=7,before_eos_observed=1,fixture_only=1,new_admissions=0,publication=0'
        check = 'C545D_PROSPECTIVE_RECHECK,pass=1,fixture_only=1,new_admissions=0,publication=0'
        census = 'C545D_PROSPECTIVE_CENSUS,mask=7,pass=1,publication=0'
        need(all(worker.count(x)==1 for x in (pre,check,census)), 'same owned triplet retained and rechecked')
        need(worker.index(pre)<worker.index(close[0])<worker.index(check), 'pre-EOS capture and post-EOS recheck')
    if a.post_reject:
        rejection = 'C545D_WORKER_TRANSFER_REJECT,domain_mismatch=1,otherwise_eligible=1,consumed=1,old_owner_unchanged=1,new_output_null=1,new_admissions=0,publication=0'
        window = 'C545D_REJECT_FRESH_WINDOW,first=7,second=7,source_same=7,conflict_denied=1,rc=0,rows=6,inferred=0,reason=0,fixture_only=1,new_admissions=0,publication=0'
        candidate = 'C545D_POST_REJECT_ACTUAL_CANDIDATE,pass=1,old_source=7,first=7,second=7,receiver=1,consumed=1,spent=1,new_admissions=0,publication=0'
        if a.final_start:
            denied = 'C545D_POST_REJECT_PROVENANCE_NEGATIVE,control=1,proposed_mask=3,accepted=0,old_unchanged=1,spent=1,output_null=1,output_empty=1,new_admissions=0,publication=0'
            if a.independent_source:
                need(post_guard and a.natural_entry and not a.refresh_trace,'guarded independent source only')
                one(worker,r'C545D_RETAINED_SOURCE_CONTRACT,pass=1,changed_sender=2,conflicting_sr=2,actual_rtsp=0,publication=0')
                conflict='C545D_SECOND_SOURCE_NEGATIVE,exact_before=1,proposal_conflict=1,new_admissions=0,publication=0'
                failed_window='C545D_REJECT_FRESH_WINDOW,first=7,second=7,source_same=3,conflict_denied=1,rc=0,rows=0,inferred=0,reason=8,fixture_only=1,new_admissions=0,publication=0'
                denied='C545D_SOURCE_PROPOSAL_DENIED,verified_live=1,control=1,accepted=0,old_unchanged=1,spent=1,new_admissions=0,publication=0'
                need(worker.count(conflict)==worker.count(failed_window)==1 and worker.index(rejection)<worker.index(conflict)<worker.index(failed_window)<worker.index(window),'second audio identity conflict')
            need(worker.count(denied)==1 and not any(x.startswith(('C545D_BOUND_SOURCE,','C545D_POST_REJECT_ACTUAL_CANDIDATE,')) for x in worker), 'real terminal rejection only')
            fresh = one(worker,r'C545D_FINAL_START,spent=1,extra=([1-6]),new_packet_ns=([1-9]\d*),inferred=0,publication=0')
            if a.natural_custody:
                custody=one(worker,r'C545D_NATURAL_CUSTODY,level=([0-7]),first=([01]),second=([01]),fifo=([0-5]),remaining=([0-7]),elapsed_us=(\d+),publication=0')
                level,one_owned,two_owned,queued,left,at=map(int,custody.groups())
                need(one_owned==(level>0) and two_owned==(level>1) and queued==max(0,level-2),'natural ownership balance')
                need(close_us<=at<=take and worker.index(close[0])<worker.index(custody[0])<worker.index(rejection),'pre-refusal capture')
                need(int(fresh[1])>queued,'independent packet beyond prior custody')
                entry_covered,post_eos_level=audit_natural_entry(a,worker,close,custody,level,rejection)
            if post_guard:
                reservation=audit_reservation(worker,denied,fresh[0],at,take)
            if a.independent_source:
                one(worker,rf'C545D_RESERVATION_SR,rows={9+int(fresh[1])},versions=[1-9]\d*/[1-9]\d*,current=1,reserved=1,publication=0')
                preplay=one(worker,r'C545D_PREPLAY_SR,checked=1,result=([12]),versions=[1-9]\d*/[1-9]\d*,playing=1,sent=[1-9]\d*/[1-9]\d*/[1-9]\d*,publication=0')
                if a.preplay_rejoin_control:
                    one(worker,r'C545D_PREPLAY_REJOIN_CONTROL,forced=1,initial_current=[01],result=2,wire_change_proof=0,publication=0')
                    need(preplay[1]=='2','full preplay rejoin required')
                else:
                    need(not any(x.startswith('C545D_PREPLAY_REJOIN_CONTROL,') for x in worker),'unexpected preplay control')
                # Positive regression: the additional post-activation gate
                # must actually pass, not merely the earlier full rejoin.
                postact=one(worker,r'C545D_POST_ACTIVATION_SR,checked=1,initial_current=([01]),result=([12]),activation_return_ns=([1-9]\d*),set_rc=([123]),observed_rc=0,state=0,pending=0,zero_before_null=0,publication=0')
                need((postact[1],postact[2]) in (('1','1'),('0','2')),'actual post-activation snapshot or full rejoin')
                need(not any(x.startswith('C545D_POST_ACTIVATION_WIRE_REFUSAL,') for x in worker),'ordinary positive, not wire fault')
                audit_fifo_order(worker,int(fresh[1]))
                later=one(worker,rf'C545D_FINAL_WINDOW,pass=1,extra={fresh[1]},post_packet=1,rows=0/0/0,elapsed_us=(\d+),publication=0')
                need(worker.index(denied)<worker.index(later[0])<worker.index(reservation),'new proof before claim')
                need(0<int(fresh[2])<240000000 and int(later[1])<240000,'post-refusal packet within budget')
                need(sum(x.startswith('C545D_FINAL_WINDOW,') for x in worker)==1 and not any(x.startswith(('C545D_AUDIO_ID_ADMITTED,generation=2,','C545D_VIDEO_ID_ADMITTED,generation=2,')) for x in worker[:worker.index(fresh[0])]),'one window and no premature acceptance')
            if a.refresh_trace:
                need(a.natural_entry and post_guard,'guarded refresh only')
                audit_refresh(worker,denied,fresh,queued,reservation)
            candidate = fresh[0]
            need(worker.index(window)<worker.index(denied)<worker.index(candidate) and int(fresh[2])<240000000, 'new evidence after spent authority')
            extra = one(worker,rf'C545D_FINAL_ADMIT,extra={fresh[1]},elapsed_us=(\d+),spent=1,publication=0')
            need(first<=int(extra[1])<240000,'complete independent startup under original deadline')
            if a.partial_wire_compatible:
                audit_partial_compatible(worker,source,int(fresh[1]),int(extra[1]),bool(a.rolling_sr_refuse_pcm))
                if a.rolling_sr and not a.rolling_sr_refuse_pcm:
                    audit_rolling_sr(worker,int(fresh[1]),int(extra[1]))
        need(all(worker.count(x)==1 for x in (rejection,window,candidate)), 'actual refused proposal and retained fresh proof')
        if a.bind_source:
            bound='C545D_BOUND_SOURCE,draft_mask=3,draft_denied=1,span=4,live_attempts=1,publication=0'
            need(worker.count(bound)==1 and worker.index(window)<worker.index(bound)<worker.index(candidate),'bound source before claim')
        take_index = next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_TAKE,'))
        need(worker.index(rejection)<worker.index(window)<worker.index(candidate)<take_index, 'independent proof after refusal before claim')
        six = int(one(worker, r'C545D_POST_REJECT_SIX_ADMITTED,rows=6,elapsed_us=(\d+),clock_generation=2,publication=0')[1])
        need(first <= six < 240000, 'six actual fresh admissions within original hold')
        one(worker, r'C545D_POST_REJECT_CLEANUP,unadmitted_held=0,reserved=1,publication=0')
        need(not any(x.startswith('C545D_FAST_REJECT_FALLBACK,') for x in worker), 'no legacy fallback')
    if a.rolling_sr_refuse_pcm:
        audit_rolling_refuse(a,worker,source,old_count,int(fresh[1]),int(extra[1]))
        return
    result_code = 2 if a.postclaim_retry else 1
    one(worker, rf'C545D_WORKER_TRANSFER_RESULT,stage=6,result={result_code},retained=3,new_audio={target_audio},legacy_fallback=0,publication=0')
    terminal_prefix = 'C545D_WORKER_TRANSFER_TERMINAL,'
    if a.postclaim_retry:
        terminal_prefix = 'C545D_WORKER_TRANSFER_RETRY_SEALED,'
        one(worker, r'C545D_WORKER_TRANSFER_RETRY_SEALED,pass=1,input_null=1,old_output_null=1,generation=2,publication=0')
        one(worker, r'C545D_WORKER_POSTCLAIM_DRAIN,reason=1,operator_latched=0,target_reached=0,unadmitted=[0-3],publication=0')
    else:
        one(worker, r'C545D_WORKER_TRANSFER_TERMINAL,pass=1,input_null=1,old_output_null=1,input_restarts=0,publication=0')
        one(worker, r'C545D_AUDIO_RECOVERY_TERMINAL,pid=\d+,graphs=2,pass=1')
    if a.forward_pending:
        injected = int(one(worker,r'C545D_WORKER_FORWARD_PENDING,id=(\d+),previous=\d+,ref_ns=\d+,old_end_ns=\d+,held=1,admitted=0,discarded=0,publication=0')[1])
        need(not any(x.startswith(('C545D_AUDIO_OWNERSHIP_INJECTED,','C545D_NATIVE_STALL_INJECTED,','C545D_WORKER_FORWARD_DECLINED,')) for x in worker), 'no deliberate discard or failed transfer')
        fifo = one(worker, r'C545D_FORWARD_EXTRA_FIFO,received=(\d+),retired=(\d+),discarded=0,remaining_before_cleanup=0,extra_slots=6,total_audio_slots=8,publication=0')
        received, retired = map(int, fifo.groups())
        need(0 <= received == retired <= 6, 'all extra retained audio admitted in bounded FIFO')
        preflight=f'C545D_FORWARD_EXTRA_PREFLIGHT,rows={received},verified={received},pass=1,new_admissions=0,publication=0'
        need(worker.count(preflight)==1 and worker.index(preflight)<next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_TAKE,')), 'all owned extras prevalidated before claim')
        print(f'C545D_FORWARD_EXTRA_FIFO_READBACK,received={received},retired={retired},exercised={int(received>0)},publication=0')
        if a.forward_capacity:
            need(entry_level-1 <= received <= 6 and int(captured[2]) <= close_us, 'all staged extras retired before original deadline')
            print(f'C545D_FORWARD_CAPACITY_COVERAGE,level={entry_level},captured={entry_level},extra={received},capture_us={captured[2]},publication=0')
        if a.forward_backlog:
            release = one(worker, r'C545D_FORWARD_BACKLOG_RELEASE,level=([4-7]),elapsed_us=(\d+),old_eos_observed=([01]),publication=0')
            level, release_us, eos_seen = map(int, release.groups())
            old_eos = int(one(worker, r'C545D_FORWARD_BACKLOG_OLD_EOS,elapsed_us=(\d+),publication=0')[1])
            census = one(worker, rf'C545D_FORWARD_BACKLOG_CENSUS,cut=1,released=1,level={level},post_eos_audio_pulls=(\d+),publication=0')
            need(3 <= received <= 6 and 0 < release_us <= close_us < 240000 and 0 < old_eos <= close_us, 'measured post-ticket pressure and bounded retirement')
            need((release_us >= old_eos) if eos_seen else (release_us <= old_eos), 'actual EOS observation order')
            need(0 <= int(census[1]) <= received+1, 'post-EOS pull census')
            print(f'C545D_FORWARD_BACKLOG_COVERAGE,level={level},extra={received},release_us={release_us},old_eos_us={old_eos},post_eos_pulls={census[1]},publication=0')
    else:
        injected = int(one(worker, r'C545D_AUDIO_OWNERSHIP_INJECTED,generation=1,local_id=(\d+),duration_ns=40000000,publication=0')[1])
    if a.sr_step:
        verify_wire_step(source, worker, injected, a.forward_pending, a.forward_unarmed, capacity=a.forward_capacity, unpaced=a.unpaced)
        if a.unpaced:
            need(injected==cut, "same unpaced decision and transferred sample")
            print(f"C545D_FORWARD_UNPACED_POSITIVE,capacity={capacity},level={level},publication=0",flush=True)
    need(not any(x.startswith(('C545D_AUDIO_ID_ADMITTED_OVERFLOW,','C545D_VIDEO_ID_ADMITTED_OVERFLOW,')) for x in worker), 'admission overflow')
    for stream in ('stream1','stream6'):
        one(source, rf'C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream={stream},real_camera=0')
    one(source, r'C545D_CONTINUOUS_SOURCE_STARTED,limit=256,block_ns=40000000,publication=0')
    if not a.postclaim_retry:
        one(source, r'C545D_CONTINUOUS_DUMP_DONE,rows=256,publication=0')
    mapping = audio.rows(source, re.compile(r'C545D_CONTINUOUS_SOURCE_MAP,local_id=(\d+),reference_id=(\d+)'), 'C545D_CONTINUOUS_SOURCE_MAP,')
    generated = audio.rows(source, re.compile(r'C545D_CONTINUOUS_SOURCE_BLOCK,id=(\d+),pts_ns=(\d+),clock_ns=(\d+)'), 'C545D_CONTINUOUS_SOURCE_BLOCK,')
    if not a.postclaim_retry:
        need(len(generated) == 256 and [x[0] for x in generated] == list(range(256)), 'generated census')
        need(all(y[1]-x[1] == 40000000 and y[2]>x[2] for x,y in zip(generated,generated[1:])), 'generated timing')
    need(0 < len(mapping) <= 256 and [x[0] for x in mapping] == list(range(len(mapping))), 'one continuous source mapping')
    need(all(0 <= x[1] < 256 for x in mapping) and all(y[1]>x[1] for x,y in zip(mapping,mapping[1:])), 'mapping order')
    hashes = []
    hash_prefix = 'C545D_WORKER_FILE_GUARD_HASH' if a.file_guard else 'C545D_WORKER_TRANSFER_OLD_HASH'
    if a.file_guard:
        take_index = next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_TAKE,'))
        close_index = max(i for i,x in enumerate(worker) if x.startswith('C545D_NATIVE_FRAGMENT_TIMING,generation=2,'))
        for j in range(count):
            marker = f'C545D_WORKER_FILE_GUARD,id={j},write_denied=1,delete_denied=1,content_read=0,publication=0'
            need(worker.count(marker)==1 and worker.index(marker)<take_index, 'actual file guard before claim')
        if post_guard:
            checks = [f'C545D_POST_REJECT_GUARD_CHECK,stage={stage},count={count},pass=1,hash_verified=0,publication=0' for stage in ('initial','recheck','final','closed')]
            need(all(worker.count(x)==1 for x in checks), 'actual same-handle metadata rechecks')
            refused_index = next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_REJECT,'))
            provenance_index = worker.index(denied)
            final_index = next(i for i,x in enumerate(worker) if x.startswith('C545D_FINAL_START,'))
            need(max(worker.index(f'C545D_WORKER_FILE_GUARD,id={j},write_denied=1,delete_denied=1,content_read=0,publication=0') for j in range(count)) < worker.index(checks[0]) < refused_index < worker.index(checks[1]) < provenance_index < worker.index(checks[2]) < final_index < take_index < close_index < worker.index(checks[3]), 'guard/refusal/claim/close ordering')
            disposition = f'C545D_POST_REJECT_GUARD_DISPOSITION,deferred={count},local_closed=0,close_errors=0,publication=0'
            need(worker.count(disposition)==1 and worker.index(checks[3])<worker.index(disposition), 'guard handed to outer owner')
        need(not any(x.startswith('C545D_WORKER_TRANSFER_OLD_HASH,') for x in worker), 'guard path did full hold hash')
        result_index = next(i for i,x in enumerate(worker) if x.startswith('C545D_WORKER_TRANSFER_RESULT,'))
        begin = f'C545D_WORKER_FILE_GUARD_AUDIT_BEGIN,graphs_null=1,count={count},publication=0'
        end = 'C545D_WORKER_FILE_GUARD_AUDIT_END,pass=1,handles_retained=0,publication=0'
        need(worker.count(begin)==1 and worker.count(end)==1, 'deferred audit lifecycle')
        begin_index, end_index = worker.index(begin),worker.index(end)
        terminal_index = next(i for i,x in enumerate(worker) if x.startswith(terminal_prefix))
        need(close_index < result_index < begin_index < end_index < terminal_index, 'audit after input and output NULL before terminal success')
        need(all(begin_index<i<end_index for i,x in enumerate(worker) if x.startswith(hash_prefix+',')), 'deferred hash ordering')
    for line in worker:
        if line.startswith(hash_prefix+','):
            suffix = ',identity_unchanged=1' if a.file_guard else ''
            m = re.fullmatch(rf'{hash_prefix},id=(\d+),sha256=([0-9a-f]{{64}}){suffix},publication=0',line)
            need(m is not None,'old hash format')
            hashes.append((int(m[1]),m[2]))
    need([x[0] for x in hashes] == list(range(count)), 'old hash census')
    ids, videos = [], []
    for g, folder in ((1,'old'),(2,'restored')):
        selected = [x for x in worker if x.startswith(tuple(f'{k},generation={g},' for k in (
            'C545D_AUDIO_ID_ADMITTED','C545D_VIDEO_ID_ADMITTED','C545D_NATIVE_FRAGMENT_TIMING')))]
        q = 'C545D_NATIVE_LIVE_QUEUE,' if g == 1 else 'C545D_WORKER_NEXT_QUEUE,'
        selected += [x.replace(q,'C545D_NATIVE_LIVE_QUEUE,',1) for x in worker if x.startswith(q)]
        src, admitted, fragments = audio.evidence(source, selected, generation=g)
        need(all(x[2] == 1 for x in src), 'source truth')
        need(len(fragments) == (count if g == 1 else target_fragments), 'fragment count')
        if g == 2 and a.continue_split:
            need(fragments[1][2] > 0 and any(row[4] >= fragments[1][2] for row in admitted), 'admitted audio beyond new split')
        root = a.root / folder
        files = sorted(root.glob('segment-*.mp4'))
        need(len(files) == len(fragments), 'file count')
        if g == 1:
            for path, (_, digest) in zip(files, hashes):
                need(hashlib.sha256(path.read_bytes()).hexdigest() == digest, 'old MP4 changed')
        samples, frames, overlaps = audio.read_parts(root, fragments, a.ffprobe, a.ffmpeg)
        need(samples and overlaps == 0 and max(samples)-min(samples)+1 == len(samples),'audio sample overlap/hole')
        result = audio.inspect_windows(admitted,samples)
        need(result['matched'] == len(admitted) and not any(result[k] for k in ('missing_windows','unknown_windows','mismatches')), 'decoded audio identity')
        expected, _, actual = video.evidence(selected, exact=True, generation=g)
        decoded = [video.read_video(path,a.ffprobe,a.ffmpeg) for path in files]
        v = video.census(decoded,expected,actual_ids=actual)
        need(v['admitted_id_coverage_pass'] == 1, 'decoded video coverage')
        ids.append([r[3] for r in admitted])
        videos.append(actual)
        print(f'C545D_WORKER_TRANSFER_READBACK,generation={g},audio={len(admitted)},video0={len(actual[0])},video1={len(actual[1])},fragments={len(fragments)},publication=0')
    need(len(ids[0]) == old_count and len(ids[1]) == target_audio, 'admission scope')
    intentional = 0 if a.forward_pending else 1
    need(ids[0][-1]+1 == injected and ids[1][0] == injected+intentional,'exact old/new audio boundary')
    if a.bind_source or a.final_start:
        need(a.post_reject and ids[0]+[injected]+ids[1]==list(range(ids[0][0],ids[1][-1]+1)), 'complete boundary except injected ID')
    if a.forward_pending:
        need(ids[0]+ids[1]==list(range(ids[0][0],ids[1][-1]+1)), 'no missing or duplicate saved audio identity')
    span = list(range(ids[0][0],ids[1][-1]+1))
    need(span[-1] < len(mapping), 'mapping coverage')
    refs = [mapping[i][1] for i in span]
    need(refs == list(range(refs[0],refs[0]+len(refs))), 'no unaccounted generated source block')
    for k in range(2):
        need(videos[1][k][0] == videos[0][k][-1]+1,'video boundary identity')
    if a.final_start:
        print(f'C545D_FINAL_MP4,last={mapping[injected-1][1]},cut={mapping[injected][1]},first={mapping[injected+1][1]},additional_ms=0')
    if a.natural_custody:
        print(f'C545D_NATURAL_READBACK,level={level},extra_before={queued},extra_total={fresh[1]},elapsed_us={extra[1]},additional_ms=0,high_coverage={int(post_eos_level>=3)}')
        if a.natural_entry:
            label='GUARDED_CONTROL' if a.guarded_entry_control else 'NATURAL'
            print(f'C545D_{label}_ENTRY_READBACK,entry_coverage={int(entry_covered)},post_eos_level={post_eos_level},owned_before_refusal={level},additional_ms=0,publication=0')
    if a.bind_source:
        print(f'C545D_BOUND_MP4,last={mapping[injected-1][1]},cut={mapping[injected][1]},first={mapping[injected+1][1]},additional_ms=0')
    if a.file_guard:
        print(f'C545D_WORKER_FILE_GUARD_READBACK_PASS,guarded={count},deferred_sha256=1,prehold_sha256=0,publication=0')
        if a.forward_guard:
            need(received>0 and received==retired, 'actual guarded FIFO coverage')
            print(f'C545D_FORWARD_GUARD_READBACK_PASS,guarded={count},extras={received},additional_ms=0,prehold_sha256=0,publication=0')
    if a.postclaim_retry:
        fresh = a.root / 'postclaim-restored'
        fresh_source = (fresh / 'server.stdout').read_text(encoding='utf-8-sig').splitlines()
        for stream in ('stream1','stream6'):
            one(fresh_source, rf'C545D_FINITE_RTSP_MEDIA_CONFIGURED,stream={stream},real_camera=0')
        selected = [x for x in recovered_worker if x.startswith(tuple(f'{k},generation=3,' for k in (
            'C545D_AUDIO_ID_ADMITTED','C545D_VIDEO_ID_ADMITTED','C545D_NATIVE_FRAGMENT_TIMING')))]
        selected += [x for x in recovered_worker if x.startswith('C545D_NATIVE_LIVE_QUEUE,')]
        src, admitted, fragments = audio.evidence(fresh_source, selected, generation=3)
        need(all(x[2] == 1 for x in src) and len(fragments)==1, 'fresh source truth and fragment')
        samples, _, overlaps = audio.read_parts(fresh, fragments, a.ffprobe, a.ffmpeg)
        need(samples and not overlaps and max(samples)-min(samples)+1==len(samples), 'fresh audio holes/overlaps')
        v = audio.inspect_windows(admitted,samples)
        need(v['matched']==len(admitted), 'fresh decoded audio identity')
        expected, _, actual = video.evidence(selected, exact=True, generation=3)
        decoded = [video.read_video(path,a.ffprobe,a.ffmpeg) for path in sorted(fresh.glob('segment-*.mp4'))]
        need(video.census(decoded,expected,actual_ids=actual)['admitted_id_coverage_pass']==1, 'fresh video coverage')
        print(f'C545D_WORKER_POSTCLAIM_RECOVERY_READBACK_PASS,old_audio={old_count},retained_audio={target_audio},fresh_audio={len(admitted)},initial_handoff_mapping_gap_ms=0,transport_gap_unmeasured=1,physical_sync_proof=0,publication=0')
        return
    if a.postclaim_stop:
        print(f'C545D_WORKER_POSTCLAIM_STOP_READBACK_PASS,external_stop=1,new_audio={target_audio},additional_ms=0,input_restarts=0,publication=0')
    if a.post_reject:
        print('C545D_POST_REJECT_ACTUAL_READBACK_PASS,additional_ms=0,original_consumed=1,input_restarts=0,physical_sync_proof=0,publication=0')
        if a.after_split:
            need(count==2 and len(hashes)==2, 'both old split files protected')
            print('C545D_POST_REJECT_AFTER_SPLIT_PASS,old_fragments=2,new_fragments=1,additional_ms=0,input_restarts=0,physical_sync_proof=0,publication=0')
        if a.post_reject_entry:
            print(f'C545D_POST_REJECT_ENTRY_READBACK,actual_capture={int(bool(capture_rows))},additional_ms=0,input_restarts=0,publication=0',flush=True)
            need(bool(capture_rows), 'new backlog custody coverage not reached')
    if a.fresh_anchor:
        print('C545D_WORKER_FRESH_ANCHOR_READBACK_PASS,same_domain_fixture=1,old_cadence=1,input_restarts=0,additional_ms=0,physical_sync_proof=0,publication=0')
    if a.cadence_fresh:
        label = 'C545D_WORKER_CADENCE_CONTROL_READBACK_PASS' if a.cadence_control else 'C545D_WORKER_CADENCE_FRESH_READBACK_PASS'
        print(f'{label},old_cadence_refused=1,rows=6,input_restarts=0,additional_ms=0,physical_sync_proof=0,publication=0')
    if a.forward_pending:
        print(f'C545D_WORKER_FORWARD_PENDING_READBACK_PASS,first_new={injected},old_last={injected-1},intentional_ms=0,additional_ms=0,input_restarts=0,physical_sync_proof=0,publication=0')
    if a.rolling_sr:
        print('C545D_ROLLING_SR_READBACK_PASS,additional_ms=0,input_restarts=0,fixture_only=1,publication=0')
    if a.partial_wire_compatible:
        print('C545D_PARTIAL_WIRE_COMPATIBLE_READBACK_PASS,additional_ms=0,input_restarts=0,fixture_only=1,physical_sync_proof=0,publication=0')
    print(f'C545D_WORKER_TRANSFER_CONTENT_PASS,old_audio={old_count},new_audio={target_audio},injected_ms={intentional*40},additional_ms=0,old_fragments={count},new_fragments={target_fragments},first_triplet_us={first},input_restarts=0,physical_sync_proof=0,publication=0')


if __name__ == '__main__':
    main()
