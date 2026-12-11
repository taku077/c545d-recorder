"""CI-only numeric census of the existing GStreamer log tracer.

Raw debug lines (including addresses) are never printed or retained.
Calls are paired per thread, named pad and hook, not by buffer count.
Unreturned calls are observations at log cutoff, not proof of deadlock.
"""
import collections
import json
import re
import sys
from pathlib import Path

PADS = frozenset(
    [f'ingress{k}:src' for k in range(3)] +
    [f'{e}{k}:{p}' for e in ('vd', 'vp', 'vc') for k in range(2) for p in ('src', 'sink')] +
    [f'{e}:sink' for e in ('v0', 'v1', 'a')]
)
HOOKS = frozenset(('push_buffer', 'push_buffer_list', 'chain_buffer',
                   'chain_buffer_list', 'push_event', 'send_event'))
ROW = re.compile(
    r'^\s*\d+:\d{2}:\d{2}\.\d+\s+\d+\s+(\S+)\s+TRACE\s+'
    r'GST_(?:BUFFER(?:_LIST)?|EVENT)\s+.*?:0:do_([a-z_]+)_(pre|post):'
    r'<([a-z0-9_]+:(?:src|sink))>\s+(\d+):(\d{2}):(\d{2})\.(\d{9}),')
MARK = re.compile(r':0:do_([a-z_]+)_(pre|post):<([a-z0-9_]+:(?:src|sink))>')
MAX_BYTES = 128 * 1024 * 1024
MAX_THREADS = 256
MAX_DEPTH = 16
MAX_INTERVALS = 32


def audit(source, dest):
    if not source.is_file() or not 0 < source.stat().st_size <= MAX_BYTES:
        return False
    stats = collections.defaultdict(lambda: [0, 0, 0, 0, 0, 0])
    pending = {}
    threads = {}
    intervals = []
    interval_count = 0
    last = 0
    matched = malformed = orphan = order = 0

    def remember_interval(thread, pad, hook, start, end, returned):
        # Only local ordinal and hook-clock timestamps; never raw thread tokens.
        nonlocal interval_count
        interval_count += 1
        intervals.append(dict(thread_ordinal=threads[thread], pad=pad, hook=hook,
                              start_ns=start, end_or_last_seen_ns=end,
                              duration_or_lower_bound_ns=end-start, returned=int(returned)))
        intervals.sort(key=lambda row: row['duration_or_lower_bound_ns'], reverse=True)
        del intervals[MAX_INTERVALS:]
    with source.open(encoding='utf-8', errors='replace') as f:
        for line in f:
            marker = MARK.search(line)
            if not marker or marker[1] not in HOOKS or marker[3] not in PADS:
                continue
            m = ROW.match(line)
            if not m or (m[2], m[3], m[4]) != marker.groups():
                malformed += 1
                continue
            thread, hook, edge, pad = m.group(1, 2, 3, 4)
            h, minute, second, ns = map(int, m.group(5, 6, 7, 8))
            ts = ((h * 60 + minute) * 60 + second) * 10**9 + ns
            last = max(last, ts)
            if thread not in threads:
                if len(threads) >= MAX_THREADS:
                    return False
                threads[thread] = len(threads) + 1
            key = (thread, pad, hook)
            v = stats[pad, hook]  # pre, post, paired, max ns, >=1s, unmatched
            if edge == 'pre':
                stack = pending.setdefault(key, [])
                if len(stack) >= MAX_DEPTH:
                    return False
                stack.append(ts)
                v[0] += 1
            else:
                v[1] += 1
                stack = pending.get(key)
                if not stack:
                    orphan += 1
                    continue
                start = stack.pop()
                if not stack:
                    del pending[key]
                if ts < start:
                    order += 1
                    continue
                dt = ts - start
                v[2] += 1
                v[3] = max(v[3], dt)
                v[4] += int(dt >= 10**9)
                if dt >= 10**9:
                    remember_interval(thread, pad, hook, start, ts, True)
                matched += 1
    oldest = collections.defaultdict(int)
    for (thread, pad, hook), stack in pending.items():
        stats[pad, hook][5] += len(stack)
        oldest[pad, hook] = max(oldest[pad, hook], last - min(stack))
        for start in stack:
            remember_interval(thread, pad, hook, start, last, False)
    rows = [dict(pad=pad, hook=hook, pre=v[0], post=v[1], paired=v[2],
                 max_completed_ns=v[3], completed_ge_1s=v[4], unreturned=v[5],
                 unreturned_age_lower_bound_ns=oldest[pad, hook])
            for (pad, hook), v in sorted(stats.items())]
    required = [f'ingress{k}:src' for k in range(2)] + [
        f'{e}{k}:src' for e in ('vd', 'vp', 'vc') for k in range(2)]
    covered = all(any(row['pad'] == pad and row['hook'] in
                      ('push_buffer', 'push_buffer_list') and row['paired'] > 0
                      for row in rows) for pad in required)
    valid = bool(covered and matched and not (malformed or orphan or order))
    data = dict(coverage_pass=int(valid), paired=matched, malformed=malformed,
                orphan_post=orphan, time_reverse=order, rows=rows,
                slow_or_pending_count=interval_count,
                slow_or_pending_omitted=interval_count-len(intervals),
                hook_clock_only=1, slow_or_pending_intervals=intervals,
                root_cause_proof=0, publication=0)
    dest.write_text(json.dumps(data, sort_keys=True) + '\n', encoding='utf-8')
    print('C545D_MUX_CALL_TRACE,' + json.dumps(data, sort_keys=True), flush=True)
    return valid


if __name__ == '__main__':
    # No exception traceback may expose raw data or host paths.
    try:
        ok = len(sys.argv) == 3 and audit(Path(sys.argv[1]), Path(sys.argv[2]))
    except Exception:
        ok = False
    sys.exit(0 if ok else 1)
