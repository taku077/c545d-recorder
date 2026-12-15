"""Read-only SR pattern diagnostic; never authorizes media admission or clock changes.

Input is a single session/SSRC's exact received SR tuples in observed order.
The caller must establish identity, receiver order and arrival-time coverage.
The 10-second bound here is a tick horizon, not an arrival-time claim.
"""
from itertools import combinations


def classify_sr_pattern(rows, rate):
    """Return numeric pattern evidence, not clock truth or recovery eligibility."""
    rows = list(rows)
    result = {'pattern': 'insufficient', 'rows': len(rows), 'pairs': 0,
              'compatible': 0, 'contradictory': 0, 'boundary': None,
              'outlier': None, 'max_compatible_ns': None,
              'min_contradictory_ns': None, 'max_contradictory_ns': None}
    if len(rows) < 2:
        return result
    if rate not in (8000, 90000) or len(rows) > 32 or any(
            not isinstance(t, int) or not isinstance(n, int) or
            not 0 <= t < 2**32 or not 0 < n < 2**64 for t, n in rows):
        result['pattern'] = 'invalid'
        return result
    # Unwrap forward ticks across rollover; duplicate, backward and
    # out-of-horizon evidence is unclassified, never silently discarded.
    ticks = [0]
    for (a, _), (b, _) in zip(rows, rows[1:]):
        step = (b-a) % 2**32
        if not 0 < step <= 10*rate or ticks[-1]+step > 10*rate:
            result['pattern'] = 'invalid'
            return result
        ticks.append(ticks[-1]+step)
    ns = [n*10**9//2**32 for _, n in rows]
    residual = {(i, j): ns[i]+(ticks[j]-ticks[i])*10**9//rate-ns[j]
                for i, j in combinations(range(len(rows)), 2)}
    tol = 5_000_000
    good = [abs(v) for v in residual.values() if abs(v) <= tol]
    bad = [abs(v) for v in residual.values() if abs(v) > tol]
    result.update(pairs=len(residual), compatible=len(good), contradictory=len(bad),
                  max_compatible_ns=max(good, default=None),
                  min_contradictory_ns=min(bad, default=None),
                  max_contradictory_ns=max(bad, default=None))
    if not bad:
        result['pattern'] = 'consistent'
        return result
    n = len(rows)
    # Compare every pair, not just neighboring reports or sender labels.
    # Require two distinct internally compatible reports on either side.
    boundaries = []
    for cut in range(2, n-1):
        cross = [v for (i, j), v in residual.items() if i < cut <= j]
        internal = [v for (i, j), v in residual.items() if not i < cut <= j]
        if all(abs(v) <= tol for v in internal) and (
                all(v > tol for v in cross) or all(v < -tol for v in cross)):
            boundaries.append(cut)
    # A lone interior conflict must have compatible evidence before it
    # and at least two later reports. The suspect row is NOT deleted.
    outliers = [k for k in range(1, n-2) if all(
        (abs(v) > tol) == (k in (i, j)) for (i, j), v in residual.items())]
    tail = n >= 3 and all((abs(v) > tol) == (j == n-1)
                          for (i, j), v in residual.items())
    if len(boundaries) == 1 and not outliers and not tail:
        result.update(pattern='two_compatible_clusters', boundary=boundaries[0])
    elif len(outliers) == 1 and not boundaries and not tail:
        result.update(pattern='isolated_interior_conflict', outlier=outliers[0])
    elif tail and not boundaries and not outliers:
        result['pattern'] = 'single_tail_conflict'
    else:
        result['pattern'] = 'ambiguous'
    return result
