"""Join bounded RTP traces without treating missing observations as wire loss."""
import csv
import json
from pathlib import Path
import sys

MAX_ROWS = 16384


def load(path):
    with path.open(newline="") as stream:
        reader = csv.reader(stream)
        tag, overflow, invalid, failed, *taps = next(reader)
        if tag != "meta" or len(taps) != 4 or any(map(int, (overflow, invalid, failed))):
            raise ValueError("incomplete RTP capture")
        stages = [[] for _ in range(4)]
        for i, (stage, ssrc, tick, seq) in enumerate(reader):
            if i >= MAX_ROWS or not 0 <= int(stage) < 4:
                raise ValueError("invalid RTP capture bounds")
            stages[int(stage)].append((int(ssrc), int(tick), int(seq)))
        return stages, list(map(int, taps))


def compare(stages, start, end):
    ssrc, _, seq = start
    width = (end[2] - seq) & 65535
    if end[0] != ssrc or not 0 < width < 32768:
        raise ValueError("ambiguous RTP window")
    rows = [[k for k in stage if k[0] == ssrc and ((k[2] - seq) & 65535) <= width]
            for stage in stages]
    sets = [set(r) for r in rows]
    return {
        "ssrc": ssrc, "seq_first": seq, "seq_last": end[2], "positions": width + 1,
        "rows": list(map(len, rows)), "unique": list(map(len, sets)),
        "endpoints_at_each_stage": [int({start, end} <= stage) for stage in sets],
        "not_seen_next": [len(a - b) for a, b in zip(sets, sets[1:])],
        "only_seen_next": [len(b - a) for a, b in zip(sets, sets[1:])],
    }


def main(root):
    source, _ = load(root / "rtp-source.csv")
    receiver, taps = load(root / "rtp-receiver.csv")
    stages = [source[0], *receiver[1:]]
    if any(not stage for stage in stages) or any(not n for n in taps[1:]):
        raise ValueError("RTP tap not exercised")
    markers = {}
    for line in (root / "worker.stderr").read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("C545D_GAP_RTP,"):
            row = dict(item.split("=", 1) for item in line.split(",")[1:])
            if row["marker"] == "1":
                markers.setdefault((row["track"], row["side"]), set()).add(
                    tuple(int(row[k]) for k in ("ssrc", "tick", "seq")))
    for ssrc in sorted({k[0] for k in stages[0]} & {k[0] for k in stages[3]}):
        rows = list(dict.fromkeys(k for k in stages[3] if k[0] == ssrc))
        if len(rows) < 2:
            continue
        first, last = rows[0], rows[-1]
        scope = "depay_extent"
        for track in ("0", "1"):
            a, b = markers.get((track, "0"), set()), markers.get((track, "1"), set())
            if len(a) == len(b) == 1:
                start, end = next(iter(a)), next(iter(b))
                if start[0] == end[0] == ssrc:
                    first, last, scope = start, end, "gap_markers"
                    break
        print("C545D_RTP_PATH," + json.dumps(dict(scope=scope, **compare(stages, first, last)),
                                             separators=(",", ":")))


if __name__ == "__main__":
    if sys.argv[1] == "--selftest":
        a, b, c, d = [(1, 10 + i, (65534 + i) & 65535) for i in range(4)]
        report = compare([[a, b, c, d], [a, b, d], [a, d], [a, d]], a, d)
        assert report["not_seen_next"] == [1, 1, 0] and report["positions"] == 4
        assert report["endpoints_at_each_stage"] == [1, 1, 1, 1]
        print("C545D_RTP_PATH_SELFTEST_PASS")
    else:
        main(Path(sys.argv[1]))
