"""Compare hosted queue histories on a common pre-input-start clock."""
import csv
import json
from pathlib import Path
import sys

ARMS = ("stock", "private", "refusal")
TOGGLE_ARMS = ("stock", "private", "private-off")
SUSTAINED_US = 250_000  # Reporting criterion only, never a recorder gate.


def load(path):
    stages, events, overruns, spans = {}, {}, {}, {}
    with path.open(newline="") as stream:
        reader = csv.reader(stream)
        tag, origin, rows, used, overflow, missing = next(reader)
        if tag != "meta" or int(overflow) or int(missing) or not 0 < int(rows) <= 6400:
            raise ValueError(f"incomplete queue observation: {path}")
        for kind, key, *cols in reader:
            if kind == "event":
                events[int(key)] = int(cols[0])
            elif kind == "overrun":
                overruns[key] = int(cols[0])
            elif kind == "span":
                spans[int(key)] = tuple(map(int, cols))
            elif kind == "sample":
                name, *values = cols
                stages.setdefault(name, []).append(tuple(map(int, values)))
                if int(key) != len(stages[name]) - 1:
                    raise ValueError(f"disordered sample index: {name}")
            else:
                raise ValueError(f"invalid pressure row: {kind}")
    if len(stages) != int(used) or any(len(s) != int(rows) for s in stages.values()):
        raise ValueError(f"incomplete stage coverage: {path}")
    if not {0, 1, 2, 3} <= events.keys() or set(overruns) != stages.keys() or int(origin) <= 0 or events[3] <= int(origin):
        raise ValueError(f"no comparable input observation window: {path}")
    return stages, events, overruns, int(origin), spans


def is_full(row):
    return any(limit > 0 and n >= limit for n, limit in zip(row[1:4], row[4:7]))


def stage_summary(rows, start, end):
    spans, first = [], None
    previous = None
    for row in rows:
        t = row[0]
        if t > end:
            break
        # A delayed sampler cannot establish uninterrupted saturation.
        if previous and (not is_full(row) or t - previous[0] > 75_000):
            if first is not None:
                spans.append((first, previous[0]))
                first = None
        if is_full(row) and first is None:
            first = t
        previous = row
    if first is not None:
        spans.append((first, previous[0]))
    aligned = [r for r in rows if r[0] <= end]
    post = next((r for r in aligned if r[0] >= start), None)
    if not aligned or post is None:
        raise ValueError("no samples in comparable observation window")
    last = aligned[-1]
    sustained = next(((a, b) for a, b in spans if b - a >= SUSTAINED_US), None)
    last_tick = [post[0], post[0]]
    for prev, row in zip(aligned, aligned[1:]):
        if row[0] < start:
            continue
        for k in range(2):
            if row[7 + k] != prev[7 + k]:
                last_tick[k] = row[0]
    return {
        "first_full_us": spans[0][0] - start if spans else None,
        "first_sustained_us": sustained[0] - start if sustained else None,
        "longest_full_us": max((b - a for a, b in spans), default=0),
        "buffers_at_end": last[1], "buffer_limit_at_end": last[4],
        "progress": [last[7 + k] - post[7 + k] for k in range(2)],
        "idle_at_end_us": [last[0] - t for t in last_tick],
        "sample_max_gap_us": max((b[0] - a[0] for a, b in zip(aligned, aligned[1:])), default=0),
    }


def compare(root, arms=ARMS):
    inputs = {arm: load(root / f"{arm}.csv") for arm in arms}
    if any(inputs[arm][0].keys() != inputs["stock"][0].keys() for arm in arms):
        raise ValueError("different pad/queue coverage between arms")
    def available(stages, events, origin):
        return min(min(rows[-1][0] for rows in stages.values()), events[3],
                   events[0] or events[3]) - origin

    horizon = min(available(stages, events, origin) for stages, events, _, origin, _ in inputs.values())
    if horizon <= 0:
        raise ValueError("no shared interval after pre-input observation began")
    summaries = {}
    for arm, (stages, events, overruns, start, spans) in inputs.items():
        end = start + available(stages, events, start)
        metrics = {name: stage_summary(rows, start, end) for name, rows in stages.items()}
        common = {name: stage_summary(rows, start, start + horizon) for name, rows in stages.items()}
        for name, metric in metrics.items():
            event = overruns[name]
            metric["queue_overrun_us"] = event - start if event and event <= end else None
        order = sorted((m["first_sustained_us"], name, m["longest_full_us"])
                       for name, m in metrics.items() if m["first_sustained_us"] is not None)
        active_metrics = {}
        if events[2]:
            cutoff = min(min(rows[-1][0] for rows in stages.values()), events[3])
            if cutoff > events[2]:
                for name, rows in stages.items():
                    if any(events[2] <= row[0] <= cutoff for row in rows):
                        active_metrics[name] = stage_summary(
                            [row for row in rows if row[0] >= events[2]], events[2], cutoff)
        summary = {
            "first_drop_us": events[0] - start if events[0] else None,
            "output_play_us": events[2] - start if events[2] else None,
            "refusal_observed_us": events[1] - start if events[1] else None,
            "cutoff_us": events[3] - start if events[3] else None,
            "analysis_end_us": end - start, "sustained_order": order, "stages": metrics,
            "active_until_cutoff": active_metrics,
            "common_end_us": horizon, "common_progress": {name: m["progress"] for name, m in common.items()},
        }
        names = {4: "input_play_enter", 5: "input_play_return", 6: "qualified",
                 7: "video_identity_start", 8: "audio_identity_start", 9: "identity_end",
                 10: "output_play_return", 11: "startup_probes_removed"}
        summary["startup_events_us"] = {name: events[k] - start for k, name in names.items()
                                        if events.get(k)}
        call_names = ("pull_l", "pull_r", "pull_a", "start_activate", "normalize_raw")
        summary["slowest_startup_calls_us"] = {
            call_names[k]: [a - start, b - start, b - a]
            for k, (a, b) in spans.items() if a and 0 <= k < 5}
        live_names = ("pull_l", "pull_r", "pull_a", "startup_drain", "admit_l", "admit_r", "admit_a", "owner_loop")
        summary["slowest_live_calls_us"] = {
            live_names[k - 5]: [a - start, b - start, b - a]
            for k, (a, b) in spans.items() if a and 5 <= k < 13}
        summaries[arm] = summary
        print("C545D_MUX_PRESSURE," + json.dumps(dict(arm=arm, **summary), separators=(",", ":")))
    (root / "summary.json").write_text(json.dumps(summaries, indent=2), encoding="utf-8")


def selftest():
    def row(t, full, n):
        return (t, int(full) * 8, 0, 0, 8, 0, 0, n, n)
    a = [row(i * 25_000, 2 <= i <= 14, min(i, 4)) for i in range(19)]
    result = stage_summary(a, 25_000, 350_000)
    assert result["first_sustained_us"] == 25_000 and result["longest_full_us"] == 300_000
    assert result["progress"] == [3, 3]
    assert stage_summary([row(0, True, 0), row(300_000, True, 0)], 0, 300_000)["first_sustained_us"] is None
    print("C545D_MUX_PRESSURE_SELFTEST_PASS")


if __name__ == "__main__":
    if sys.argv[1] == "--selftest":
        selftest()
    else:
        root = Path(sys.argv[1])
        args = sys.argv[2:]
        if args == ["--stock-only"]:
            arms = ("stock",)
        elif args == ["--rollover-toggle"] or (not args and (root / "private-off.csv").is_file()):
            arms = TOGGLE_ARMS
        elif not args:
            arms = ARMS
        else:
            raise ValueError("unknown pressure comparison mode")
        if {p.stem for p in root.glob("*.csv")} != set(arms):
            raise ValueError("unexpected or incomplete arm census")
        compare(root, arms)
